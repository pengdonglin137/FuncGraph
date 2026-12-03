# FuncGraph by use case

Start with existing recordings, then decide whether to capture again. The offline
examples need no root, uftrace, QEMU or matching `vmlinux`. Recording a new workload
requires the appropriate target, instrumented program and privileges.
中文版：[examples.cn.md](examples.cn.md). See the [user guide](guide.en.md) for fields and controls.

## Choose a starting point

| Goal | Example | Requirements |
| --- | --- | --- |
| Find where one call spent its time | [Go from elapsed time to evidence](#go-from-elapsed-time-to-evidence) | Browser only |
| Separate time before a task could run from time it spent runnable | [Read an off-CPU wait](#read-an-off-cpu-wait) | Browser only |
| Explore kernel and mixed calls without recording | [Offline replay](#offline-replay) | Python package and the sample files in this checkout |
| Check whether a change in total time came from the function itself | [Read calls and durations in Compare](#read-calls-and-durations-in-compare) | Python package and two sample traces |
| Trace the kernel without rebuilding the application | [Kernel-only case](capture.md#case-3-kernel-only-recording-without-rebuilding-an-application) | Root and idle tracefs |
| Inspect layered user calls, arguments, returns and callers | [File copy and UDP](capture.md#case-1-user-file-copying-and-udp-calls) | Instrumentation, debug information and patched uftrace |
| Observe exec → user → kernel → exit in one run | [Mixed capture](capture.md#case-2-same-run-exec--user--kernel--exit) | User requirements plus root and dedicated tracefs |
| Trace a real tool and its dependency | [pigz + zlib](pigz.md) | Git, GCC, Make and binutils; the script pins both upstream commits |
| Reuse matching kernel sources across reports | [Kernel presets](#kernel-presets) | The image and sources matching the recorded kernel |
| Defer Text loading for a large report | [Large reports and the local viewer](#large-reports-and-the-local-viewer) | The complete report directory and `fgview` |
| Analyze a trace-cmd `trace.dat` | [Raw input guide](raw-input.md) | Optional native libraries and a C compiler; not bare `trace_pipe_raw` pages |

### Which command does what?

- `fgcapture`: recommended recorder; kernel-only by default, or `--user` / `--mixed`.
- `fguftrace`: the patched uftrace interface for native export and advanced
  recording; it does not automatically apply the tracefs protection of `fgcapture --mixed`.
- `funcgraph`: generates reports from text, raw containers, JSONL or `--uftrace DIR`.
- `fgreport`: adds common report options and kernel presets; it does not record.
- `fgview`: serves an existing report directory over local read-only HTTP; it does
  not record or convert traces.

User/mixed capture prefers the bundled uftrace; its path is not a required option.
Only native Linux x86_64 / aarch64 wheels include the recorder and libmcount;
Python-only wheels and source distributions do not. See
[installation](uftrace.md#install-and-select-the-recorder) for architecture,
runtime libraries and explicit recorder overrides.

## Go from elapsed time to evidence

Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html). Ask: did this 73-microsecond `sendto` spend most of its time in the syscall's own code?

1. In **Timeline**, enter `^__x64_sys_sendto$` in **Find function** and press Enter. `1 / 1 calls` means the sample has one match.
2. Read **Where the time went** in the details. In the default measured mode, the total is about **73.43 µs**: **877 ns** in its own code, **40.49 µs** in traced callees, and **32.07 µs** in interrupts or softirqs. The whole 73.43 µs is not self time; about 44% is attributed to interrupt work.
3. To verify the evidence, click `line 276` or `line 644` under **trace lines**. **Text** shows the entry or return of the same invocation. The recorded return is `512`; a longer call is not necessarily a failure.

For your own trace, check the report's notes about missing data first. The breakdown uses recorded evidence; it is not complete CPU sampling. **Tracing overhead** is estimated within own code and callee time, not an extra term to add to the total. If you need to explain blocking and wakeups, check whether you recorded [scheduler events](guide.en.md#check-what-was-recorded).

## Read an off-CPU wait

Open the [mixed sample](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html). Did the worker wait about 240 ms because it was runnable but could not get CPU time?

1. In **Timeline**, click **Fit trace**, then open **Tools → Tasks**. Click **Show** for `kworker/7:0` (PID `9405`). This brings its track into view and zooms to that task's recorded span.
2. Click the middle of the long shaded bar below the `kworker/7:0` track label. The **Wait chain** header shows **Switch-out → wakeup** and a whole wait of **239.9 ms**. If the bar is missing, verify that **Off-CPU** is enabled in **Tools**.
3. In the first row, check **wake latency** and **run again on** (select **All columns** if needed): **14.69 µs**, **CPU 7**. The waker column shows `demo_mixed` in **softirq** context, not proof that its application code directly woke the worker. Almost all the 239.9 ms was *before* the worker became runnable; only the 14.69 µs was spent runnable before it ran again.

To check the arithmetic, use **Export chain CSV**. For the selected row, `wait_end_ns − ready_time_ns` is `347566289 − 347551604 = 14685 ns`. Do not subtract `wake_time_ns` instead: here it marks the earlier `sched_waking` request, not the `sched_wakeup` runnable boundary. If the boundary or the resume is missing in your trace, **not recorded** means unknown, not zero. See [Wait chain](guide.en.md#75-wait-chain-click-an-off-cpu-segment) for coverage and limits.

## Offline replay

Install the package, obtain this repository and run from its root. Installing a
wheel does not put `samples/` in the current directory. Opening the existing
`sample.html` / `sample_mixed.html` needs no Python at all.

```bash
mkdir -p build/examples
funcgraph --no-config samples/sample_io.txt --timeline --enable-fold --filter \
    --output build/examples/kernel.html
funcgraph --no-config samples/sample_mixed.jsonl --timeline --enable-fold --filter \
    --user-src samples --output build/examples/mixed.html
```

Open both HTML files directly in a browser. `--no-config` avoids unrelated kernel
paths in personal configuration. These commands do not recreate the kernel
source/BTF enrichment in the published HTML; without a matching image they do not
guess kernel source positions. The mixed JSONL already contains argument and
caller metadata, so reading it requires no local uftrace executable.

| Report | Suggested action | Check |
| --- | --- | --- |
| `kernel.html` | Find `__x64_sys_recvfrom` and inspect its return | Empty nonblocking receive returns `-EAGAIN`; this does not fail the whole run |
| `mixed.html` | Select `dispatch_datagram` | Five named argument values and Call site `send_frame+offset/size` |
| `mixed.html` | Select each `receive_frame` call | Different caller lines, `demo_mixed.c:47` and `:49`, not the function entry |
| `mixed.html` | Enter `__x64_sys_sendto` | Matched user/kernel boundary markers and address-space separation in the call stack |

Here `--user-src samples` is specific to the **existing public JSONL**, which stores
`demo_mixed.c`. Fresh recordings from the [build/capture case](capture.md#quick-start)
usually store `samples/demo_mixed.c`, requiring `--user-src "$PWD"` from the checkout
root. Use the recorded path; choosing a source root does not rewrite paths.

### Shorter commands and comparison with fgreport

```bash
fgreport -P samples/sample_mixed.jsonl -o build/examples/mixed-wrapper.html -- \
    --no-config --user-src "$PWD/samples"
fgreport -P -c samples/sample_io.txt samples/sample_io_slow.txt \
    -o build/examples/compare.html -- --no-config
```

`-P` disables kernel presets; options after `--` go to `funcgraph`, with
`--no-config` also disabling personal configuration. Do not put `--user-src` in
the wrapper's own option list. Compare uses `sample_io.txt` as the baseline and
`sample_io_slow.txt` as the current trace. Different kernels and recording overhead
make these an interaction demo, not evidence of a performance regression.

### Read calls and durations in Compare

1. Open `build/examples/compare.html` from the preceding example and select **Compare**. Filter function names with `^__x64_sys_read$` and press Enter. In a narrow window, expand **Filters** first.
2. Verify that **Calls** is `1` in both Base and Current. With the default measured values, **Self time** rises from `529 ns` to about `1.00 µs` (`+471 ns`), but **Total time** drops from `6.02 µs` to `5.84 µs` (`−182 ns`). In a narrow window, use the metric menu to show **Total time**.
3. The two columns answer different questions: **Self** is **Total** minus time in traced callees, not CPU execution time. For a real comparison, check the direction (`Δ = Current − Base`) and the invocation count, then repeat the same workload with the same kernel and recording configuration. These two historical samples cannot isolate a change.

## Kernel presets

First follow [mixed capture](capture.md) to produce `mixed.data/`. Set the variables
below to the kernel that was **recorded**, not the analysis host's current kernel.
The web revision must exist in the selected repository. For a custom kernel,
`KERNEL_WEB_REV` can name its upstream baseline, but document possible line-number
differences from the custom sources.

```bash
fgreport init target-kernel --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" \
    --source-rev "$KERNEL_REV" --source-browser github --source-browser-rev "$KERNEL_WEB_REV"
fgreport presets
fgreport -n -p target-kernel --uftrace mixed.data -o mixed-source.html -- \
    --user-src "$PWD"
fgreport -p target-kernel --uftrace mixed.data -o mixed-source.html -- \
    --user-src "$PWD"
```

`VMLINUX` is the matching image with debugging information and the BTF you need;
`KERNEL_SRC` is its source tree. `KERNEL_REV` pins embedded kernel source and
`KERNEL_WEB_REV` pins GitHub links. Inspect the command with `-n` before executing
without it. This explicitly selects a preset without changing the default preset.
Pass `--user-src` separately; never reuse the kernel source root or kernel web
links for user code. Use the earlier no-preset workflow when only structure is
needed instead of supplying an unrelated `vmlinux`.

## Large reports and the local viewer

Practice directory output with the small sample before substituting a large trace:

```bash
funcgraph --no-config samples/sample_mixed.jsonl --timeline --enable-fold --filter \
    --user-src samples --report-mode sidecar --output build/examples/mixed.report
fgview build/examples/mixed.report --open
```

Use the printed local HTTP address; Ctrl+C stops the server. Pass the **directory**
to `fgview`, not `index.html`. Timeline normally opens first; a saved preference
or a line anchor can open Text instead. Text loads on first use. In **Full Text**,
all rows are mounted; with **Windowed Text**, only a window of rows is mounted
while the complete index is available for filtering. Neither mode guarantees an
overall memory limit. See [when to switch Text modes](viewer.md#windowed-text-or-full-text).

To switch only above an explicit complete-HTML byte threshold, use auto mode. The
64 MiB below is an example, not a default:

```bash
fgreport -P --report-mode auto --sidecar-threshold 67108864 \
    samples/sample_io.txt -o build/examples/kernel-auto.report -- --no-config
```

At or below the threshold, the dedicated directory contains a single-file
`index.html`. Do not mix report output with input traces or source files. See the
[viewer guide](viewer.md) for loading, cancellation, retry and Timeline-only options.

### Share and reopen a sidecar

After reviewing the report for sensitive data, package the entire dedicated
directory from the checkout root. Use a fresh report directory if you have
regenerated a different report at the same path; old resources may remain.

```bash
tar -czf mixed.report.tar.gz -C build/examples mixed.report
```

On the receiving machine with FuncGraph installed, extract the trusted archive
in a fresh working directory and open it:

```bash
tar -xzf mixed.report.tar.gz
fgview mixed.report --open
```

The recipient does not need the original trace or source tree. Use the new
URL printed on their machine, rather than forwarding your local viewer URL.

## What to retain after recording

The [unified capture guide](capture.md) collects compilation, execution, validation
and restoration steps; there is no need to assemble native options from different
pages. The pigz case also checks that decompression reproduces the input.

| Stage | Retain and verify |
| --- | --- |
| Before running | Instrumentation/build flags, application/library commits, recorded kernel version, matching image and source revisions |
| After recording | Complete `*.data/` and adjacent `*.data.fgcapture/`; check restoration, exit status and lost records |
| Before offline analysis | Export with `fguftrace dump --fgraph --srcline -d mixed.data > mixed.jsonl`; preserve source-root mapping |
| Sharing | Share a single HTML directly, or the entire sidecar directory; reports do not replace original data for re-export |

Regenerating a report cannot recover arguments, callers, lost events or source
mappings absent from an old recording. `complete:true` means export ended, not
that no events were lost. An exec-to-exit time span does not imply every function
was recorded. Consult [troubleshooting](capture.md#preserve-share-and-troubleshoot)
before changing tracefs; do not clear somebody else's recording session.

# Binary raw input

FuncGraph accepts **trace-cmd `trace.dat` containers**, detected by their magic bytes, not their filename. The container carries the event layouts, endianness, word size, clock and symbol metadata needed to decode a capture. A bare `trace_pipe_raw` page stream is **not** supported: renaming it to `.dat` does not supply this metadata. `trace-cmd report -R` field text, perf.data and Perfetto protobufs are not function_graph inputs either.

中文：[raw-input.cn.md](raw-input.cn.md).

## Quick start

On the capture machine, install `trace-cmd` (tested with 3.4) and record a short system-wide scheduling trace. Exercise the workload during the capture:

```bash
sudo "$(command -v fgcapture)" --raw -d 2 -o sched.dat
fgreport --open sched.dat
```

`fgcapture --raw` creates its own tracefs instance, stops it, then uses `trace-cmd extract` to write a standard container. It does not configure the top-level buffer. Capture history is limited by the per-CPU ring buffers: use a shorter capture, choose fewer events, or increase `-b KB` if events are lost. See [all raw options](cli.md#binary-kernel-capture) and the [optional KernelShark menu](../integrations/kernelshark/README.md).

On a local desktop with [KernelShark already built](../integrations/kernelshark/README.md), run `./fgcapture --raw --open-kernelshark -d 2 -o sched.dat` to capture and open the file in one step. Do not prefix it with `sudo`: the launcher checks the build before requesting elevation, and only capture is elevated, including any workload passed after `--`. On a remote capture host without a graphical session, save the trace there and open it on your desktop instead.

Add `--function-graph -g vfs_read` only on kernels with per-instance graph roots and depth controls. Otherwise `fgcapture` refuses to capture the graph and does not fall back to the top-level buffer. To capture a raw function graph on a dedicated, otherwise idle test host whose kernel only exposes graph filters at the top level, you can use `trace-cmd` directly as root:

```bash
trace-cmd record -p function_graph -C mono -g vfs_read \
  -e sched:sched_switch -e sched:sched_waking -o trace.dat -- cat /etc/hostname
```

That direct `trace-cmd record` example does change the top-level tracefs state. Do not run it over another tracing session. Analyzing an existing file does not require root and does not touch tracefs.

On the analysis machine, install the optional native dependencies described below, then:

```bash
funcgraph trace.dat --timeline --enable-fold --output trace.html
funcgraph trace.dat --timeline --pid 1234 --export analysis.json --output trace.html
funcgraph trace.dat --timeline --compare baseline.dat --output compare.html
funcgraph trace.dat.gz --timeline --output trace.html
cat trace.dat | funcgraph - --timeline --output trace.html
```

Raw inputs also support directory reports:

```bash
funcgraph trace.dat --timeline --report-mode sidecar --output trace-report
fgview trace-report
```

Serve the directory with `fgview` instead of opening its `index.html` through `file://`. For explicit size-based selection, use `--report-mode auto --sidecar-threshold BYTES`; the threshold is the complete generated HTML size, not the raw file size or a count of binary newline bytes. Sidecar defers browser delivery of Text and source bodies, but does not make raw decoding streaming or bounded-memory. See the [viewer guide](viewer.md).

`--input-format auto` is the default; `raw` requires a valid trace-cmd container, and `text` rejects one rather than decoding binary bytes as replacement characters. The comparison file is auto-detected independently, so raw and text can be compared. `--raw-instance NAME` selects one named buffer; it also applies to raw comparison inputs. Normally the reader selects the top-level buffer. If it is empty and the only named buffer matches the `fgcapture --raw` instance naming scheme, FuncGraph selects that instance. Buffers are never combined implicitly, and an unsupported buffer lists available instance names.

Normal compressed inputs (`.gz`, `.xz`, `.lzma`, `.bz2`) and binary stdin work. Compressed containers/stdin are spooled into a private temporary file because libtracecmd needs seekable input. Multiple inputs use the existing chronological merge with nanosecond timestamp keys. `fgreport trace.dat -- --raw-instance NAME` passes decoder options through; its line-count shortcut deliberately does not count binary newline bytes. For large raw reports use pre-filtering or `--no-text-view` explicitly.

## Android scheduling without function_graph

If an Android device exposes `sched:sched_blocked_reason` but not
`function_graph`, use `trace-cmd` to record scheduling events alone. Run as root
on a dedicated test device with `trace-cmd` installed and no other active tracing
session. Exercise the workload during the short capture:

```bash
trace-cmd record -p nop -C mono -o /data/local/tmp/fg-sched.dat \
  -e sched:sched_switch -e sched:sched_waking -e sched:sched_wakeup \
  -e sched:sched_blocked_reason -- sleep 2
```

Pull the file with `adb pull /data/local/tmp/fg-sched.dat`. Install the raw input
dependencies below on the analysis host, then run
`funcgraph fg-sched.dat --timeline --output fg-sched.html`. Click an off-CPU
interval in Timeline to open **Wait chain**. Keep `sched_switch`: a blocked
reason alone does not establish a wait interval. The report shows scheduling
and waits, not kernel function calls or stacks.

When `sched_wakeup` is present, the wait bar separates the time before the task
became runnable from the time it spent waiting for a CPU. Hover over either part
to see its duration and the whole wait; click it to inspect that phase. If no
resume was recorded, `≥` marks the observed duration through the trace end, not a
completed wakeup-to-resume measurement. `sched_waking` identifies the wake request
and its source; it does not mark the start of runnable time. If either event is
missing, the report leaves that part of the analysis unknown rather than assuming
a source or substituting the request timestamp for the wakeup.

Click a wait-chain row or activate its task button to bring that wait into view.
The jump leaves the chain open and outlines the located wait even after the
pointer moves away. If the Off-CPU overlay or CPU display filter hides the wait,
the report explains how to show it without moving the Timeline. On narrow
screens, choose **All columns** to see fields such as wake latency and resume CPU.
Scroll the wait table horizontally; changing pages keeps the same columns in view.

## Host KVM events

Host KVM event-only containers are supported too: the existing Timeline displays
vCPU boundary windows and original evidence without fabricating function calls.
See [Host KVM](kvm.md). A buffer with graph, scheduling or KVM events can be selected
with `--raw-instance`; unsupported buffers still fail explicitly.

## Optional dependencies

Text-only use needs none of these additions. For raw input, the analysis host needs:

- A native C compiler (`CC`, default `cc`) and `pkg-config`.
- Development headers and shared libraries for libtracecmd **>= 1.5.0**, libtraceevent and libtracefs.
- Runtime library discovery through the system loader or `LD_LIBRARY_PATH`.

Check discovery with:

```bash
pkg-config --modversion libtracecmd libtraceevent libtracefs
```

On the first raw input in a process, FuncGraph compiles its small `fglib/native/raw.c` bridge into a private temporary directory. A comparison reuses that process's bridge; exit removes it. Compilation never downloads dependencies or writes a persistent executable cache. The Python wheel/sdist includes this C source, not architecture-specific binaries or the upstream libraries. Use a **host** compiler, even when `CROSS_COMPILE` selects an ARM address resolver for a trace captured elsewhere.

Missing headers/compiler, unsupported data, decoder failure or a truncated container produce an actionable error before HTML publication; decoder output is not returned on failure. Existing HTML stays intact. Decoding occurs in a child process, but this is not a security sandbox: use trusted captures and maintained libraries. Trace-cmd/libtraceevent plugins are disabled when opening the file.

### Building pinned submodules

The repository pins unmodified official upstream sources:

| Submodule | Version | Commit |
|---|---|---|
| `third_party/libtraceevent` | 1.9.0 | `13701b5532e0c3295bf5670361692b0d0044228d` |
| `third_party/libtracefs` | 1.8.3 | `6fad6a14ba0d4c4b437d9e4eed7098d4bb07b4fc` |
| `third_party/trace-cmd` | trace-cmd 3.4 / libtracecmd 1.5.5 | `3ce20923b3efa60d417da7acc8a327615fbd1419` |

The private build applies a [read-failure cleanup patch](../patches/trace-cmd/0001-initialize-file-cpu-cleanup-state.patch) to a temporary copy of trace-cmd; the submodule stays unchanged.

Each retains its own upstream licensing in `LICENSES`, `COPYING` or `COPYING.LIB`. The Python distributions do not vendor these libraries. Their submodules are a reproducible build option, not a requirement to initialize the repository for text reports. Download a Git checkout to use this option; a Python sdist does not contain the submodule sources.

All four native dependency commits, including uftrace, are recorded in
[`third_party/versions.json`](../third_party/versions.json) and must match the Git
submodule gitlinks. The build script rejects a mismatched HEAD or modified tracked
sources before compiling. Normal initialization does not follow upstream updates;
do not use `git submodule update --remote`. See [dependency pins](../third_party/README.md)
for validation and the intentional upgrade procedure.

Example prerequisites on Ubuntu 24.04:

```bash
sudo apt-get install build-essential pkg-config flex bison linux-libc-dev libzstd-dev zlib1g-dev
git submodule update --init --recursive
python3 third_party/check_pins.py
bash third_party/build.sh "$HOME/.local/funcgraph-raw"
export PKG_CONFIG_PATH="$HOME/.local/funcgraph-raw/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LD_LIBRARY_PATH="$HOME/.local/funcgraph-raw/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
```

The build script installs libraries/headers under that absolute prefix, does not use sudo, and suppresses upstream system `ldconfig` edits. libtraceevent 1.9 needs recent **exported** Linux UAPI headers containing `struct btf_enum64`. On older systems, install newer development headers or provide `EXTRA_CFLAGS=-I/path/to/exported/headers/include` when building. An unsanitized kernel `include/uapi` directory is not a complete userspace header set. zstd/zlib support in the built libraries controls which internally compressed containers are accepted.

Only the capture host needs the `trace-cmd` executable. Use your system's package or add `--with-trace-cmd` after the prefix in the build command to also install the pinned executable under `PREFIX/bin/trace-cmd`. Use `fgcapture --raw --trace-cmd-bin PATH` to select it explicitly, and ensure the loader can find its matching libraries when running as root.

The bridge reads event fields through libtraceevent, not guessed ctypes layouts. Clock validation uses libtracecmd's exported `tracecmd_get_trace_clock` accessor, which is not declared in the installed public header in the pinned version; its declaration is kept in the bridge. Updating the pinned reader requires rechecking this interface and all native tests.

## Recorded data and limits

- `funcgraph_entry`, `fgraph_retaddr_entry` and `funcgraph_exit` become ordinary entry/exit lines for the existing Text, Timeline, filtering, comparison and export pipeline. Source links still use the matching `--vmlinux`/module files. Available symbol/module ownership is preserved; missing symbols are visibly named `unresolved_0xADDRESS` rather than silently dropping calls.
- Record timestamps retain **nanoseconds**. Existing six-digit microsecond text remains unchanged. Call durations use the recorded `rettime - calltime`; this need not equal wall time when the capture excludes sleeping time. Native event layouts support both 32/64-bit words and both byte orders.
- Arguments are recorded register values, labeled `arg0=0x...`, not BTF pretty-printed C values or dereferenced strings. Both trailing and data-location arrays are decoded. Returns remain untyped hexadecimal bit patterns; absent fields do not create an args/retval capability. Use matching BTF/vmlinux when interpreting errors, pointers, signed types or void returns.
- `retaddr` is the recorded **return PC**. The caller offset uses that PC; symbol sizes come from the next kallsyms boundary, not a new measurement of code length. No architecture-specific call-instruction adjustment is invented.
- Scheduling switch/wakeup events retain task/CPU identity, state and timestamps. Switch-in context rows place resume boundaries at the actual switch timestamp, rather than at the next function event. Lost-event counts are retained; unknown counts stay unknown (`?`/JSON null). Graph overruns are shown as explicit comments.
- Common latency fields are formatted directly, preserving all eight ordinary/lazy/preempt reschedule combinations, IRQ/BH states, nested IRQ/NMI contexts and hexadecimal preempt/migration depths; the pinned libtraceevent latency formatter is not used. Saved uname selects the upstream pre-/post-6.13 meaning of bit `0x02`. If that bit is set without a recognized recorded kernel release, decoding fails rather than guessing. See [latency-flags.md](latency-flags.md) for the mapping and coverage limits, including vendor backports.
- Supported clocks are nanosecond clocks: local, global, mono, mono_raw, boot, tai, uptime and perf; legacy files without a saved clock use the reader's local-clock convention. Counter/cycle clocks (including x86-tsc) are rejected for now; capture with `-C mono`. Local clocks still have their original cross-CPU synchronization limitations.
- Other events remain readable comments, not promises of specialized analysis. This is a complete-file decoding/normalization path, **not** live `trace_pipe_raw` reading, constant-memory processing or Text virtualization. Single-file and sidecar output use the same decoded model. Normalized Text line numbers refer to generated event rows, not binary file offsets.

The CLI's `inputs.read_lines()` path keeps the native decoder's normalized rows directly; it does not join them into a full trace string and split it again. With one trace-cmd container and only a `--pid` export filter, it discards other tasks' rows during reading rather than storing the entire normalized trace in memory. This includes KernelShark's **Open with selected wait phase**: the export keeps the exact switch and wakeup references, including a selected task's wakeup issued by another task. The decoder still checks the complete buffer and reports failures even outside the selected PID. Text inputs, multiple inputs, and combined filters use the regular pre-filter path. This is still offline analysis, not live or constant-memory processing. The public `inputs.read_text()` API returns a newline-terminated string when explicitly requested.

## Validation

The build helper fixes both `libdir_relative=lib` and the absolute `libdir` for all three upstream builds and installs. Setting only `libdir` leaves libtraceevent/libtracefs pkg-config files pointing at `lib64` on 64-bit hosts, although the libraries were installed in `lib`; a clean host can then fail to link the next library. Installation also regenerates metadata with Make's `-W` template dependency, so retrying an existing checkout repairs stale paths without deleting generated files or recompiling everything. Do not work around this by installing system copies, adding a `lib64` symlink or weakening the CI checks. CI verifies that each installed package's `pkg-config --variable=libdir` equals its private prefix's `lib` directory before running the decoder tests.

`PYTHONPATH=tests FG_RAW_REQUIRED=1 python3 -m unittest test_raw -v` requires the native dependencies rather than skipping them. Synthetic offline containers cover both byte orders/word sizes, sub-microsecond durations, arguments, returns, retaddr, module ownership, scheduling, event loss, invalid clocks/fields and truncated files. CLI checks exercise comparison/export; installed-package smoke tests accept `--with-raw`. CI builds the pinned libraries on Ubuntu 24.04 and checks both wheel and sdist before packaging/release proceeds.

# User / kernel tracing with uftrace

中文：[uftrace.cn.md](uftrace.cn.md)。

## Open a recording you already have

Neither route needs root, the original workload executable, or a matching `vmlinux` to show the recorded calls and timings. If you have not recorded anything yet, start with the [capture guide](capture.md#quick-start).

**I have a recording directory (`capture.data`).** Keep the entire directory, not just its `task.txt` or one task's `.dat` file. Install a [patched uftrace exporter](#install-and-select-the-recorder) on the analysis machine, then run:

```bash
funcgraph --no-config --timeline --filter --output capture.html --uftrace "capture.data"
```

**I have a FuncGraph JSONL export (`capture.jsonl`).** Pass it as a file, without `--uftrace`. No uftrace executable is required on the analysis machine. You can try this with the [included export](../samples/sample_mixed.jsonl) by replacing `capture.jsonl` with its path:

```bash
funcgraph --no-config --timeline --filter --input-format uftrace --output capture.html "capture.jsonl"
```

If `capture.html` already exists, choose a new output name. After the command succeeds, open the new report, select **Timeline**, and click a call to inspect its duration and any recorded arguments or return value. A user-only recording has no kernel call tree. Both commands ignore local configuration. Once the input opens, see how to [add source code](#generate-a-report).

### If import fails

If collection was interrupted or you only found `<output>.fgcapture/`, first [check whether the recording directory was saved](capture.md#recover-what-remains-after-a-uftrace-interruption).

- **`uftrace is unavailable`:** Install the wheel for the analysis machine's architecture or add `--uftrace-bin /path/to/uftrace` to the directory command. The universal wheel does not bundle the exporter.
- **The directory export fails or uftrace rejects `--fgraph`:** Check that you passed the full recording directory and are using FuncGraph's patched build. The usual upstream dump output is not the FuncGraph JSONL format. If the analysis machine cannot run the exporter, [export and transfer the JSONL](#move-a-recording-to-a-machine-without-uftrace) instead.
- **`expected a funcgraph.uftrace.v1 stream header` or `missing complete uftrace export footer`:** A `.jsonl` extension alone does not make an input compatible. For a wrong format, use the FuncGraph exporter; for an incomplete file, re-export from the original directory or copy the complete file again.

## Move a recording to a machine without uftrace

**1. Export on a machine that has FuncGraph's patched uftrace.** Run this from the directory containing `capture.data`. If the output filenames already exist, replace `capture.jsonl` with a fresh name throughout both steps:

```bash
fguftrace dump --fgraph --srcline -d capture.data > capture.jsonl.part &&
    mv -- capture.jsonl.part capture.jsonl &&
    sha256sum -- capture.jsonl > capture.jsonl.sha256
```

Only transfer files if the command succeeds. Keep the original `capture.data` so you can export again; do not copy the `.part` file.

**2. Verify and import on the analysis machine.** Copy **both** `capture.jsonl` and `capture.jsonl.sha256` into a fresh directory, keeping their names. The universal FuncGraph wheel is enough; no uftrace is needed. Run this in Bash from that directory:

```bash
(
  set -o pipefail
  if ! sha256sum -- capture.jsonl | cmp -s -- - capture.jsonl.sha256; then
    printf '%s\n' 'Checksum does not match capture.jsonl' >&2
    exit 1
  fi
  printf '%s\n' 'capture.jsonl: OK'
  fgreport -P -o capture.html capture.jsonl -- --no-config --input-format uftrace
)
```

- **Checksum fails:** Check that you kept the original filenames, then recopy both files from the same successful export. Do not regenerate the checksum on the analysis machine to make the check pass.
- **Checksum passes, but import reports `missing complete uftrace export footer`:** The bytes match, but the JSONL stream is incomplete. Re-export from `capture.data` and transfer the new pair.
- **Import succeeds:** Open the new `capture.html` and confirm an expected task and call in **Timeline**. A matching checksum does not tell you whether the recording captured the events you need.

JSONL may include recorded arguments, return values, addresses and paths. Review it before sharing. It carries available file and line positions, not the source files themselves. For source excerpts, bring the matching source tree and [choose the user-source root](#choose-the-user-source-root).

## Compare two uftrace recording directories

Suppose `before.data` is the **Base** and `after.data` is the **Current** recording. `-c` accepts one baseline **file**; passing `before.data` can report `--compare file 'before.data' does not exist` even when the directory exists. From the parent of both recording directories, export the baseline on a machine with patched uftrace. Use fresh output filenames if these already exist:

```bash
fguftrace dump --fgraph --srcline -d before.data > before.jsonl.part &&
    mv -- before.jsonl.part before.jsonl
```

After the export succeeds, you can read the Current directory directly if you're analyzing on that machine:

```bash
fgreport -P -c before.jsonl --uftrace after.data -o compare-local.html -- --no-config
```

If the analysis machine doesn't have uftrace, export `after.data` to `after.jsonl` the same way, then [verify and transfer both JSONL files](#move-a-recording-to-a-machine-without-uftrace). On the analysis machine with just the universal wheel, pass the Current file as a positional argument, not with `--uftrace`:

```bash
fgreport -P -c before.jsonl after.jsonl -o compare-offline.html -- --no-config
```

In **Compare**, confirm the **Base → Current** order, then search for a function you expect in both runs and check **Calls**. Compare summarizes the entire recording by function; search only filters table rows. When either input is an uftrace directory or JSONL, generation-time filters such as `--pid`, `--graph`, and `--time-range` can't narrow Compare's scope. To compare just one operation, capture that same operation separately in each run instead of treating a filtered table as a recalculation.

## Choose the user-source root

In **Timeline**, select the call and read its **Call stack**. Use the caller's `file:line` to look for source around the call site; the callee's location may show only its entry. If the stack already shows a file and line but no excerpt, use the path **as recorded**, without the `:line` suffix, to choose `--user-src`:

| Path in the report | Where FuncGraph looks |
| --- | --- |
| `demo_mixed.c` | `<user-src>/demo_mixed.c`. For the shipped JSONL, use `--user-src samples` from the checkout root. |
| `samples/demo_mixed.c` | `<user-src>/samples/demo_mixed.c`. If your checkout contains `samples/`, point `--user-src` at the checkout root, not at `samples/`. |
| `/build/work/samples/demo_mixed.c` | At that absolute path. The file must exist there and resolve inside `--user-src`. Pointing `--user-src` at a relocated tree won't replace `/build/work`. `--path-prefix` does not remap recorded user paths, and symlinks to files outside the source root are not followed for excerpts. |

Use the source revision from the capture. `--user-src` finds a file; it does not verify its revision. If the absolute path isn't available on the analysis machine, generate the report with source on a machine that has the matching tree at that path, then [transfer the report](viewer.md#share-a-report). If you only need recorded timings, omit `--user-src`. If there's no source position at all, changing directories won't help; [check what was recorded](guide.en.md#check-source-and-types) first.

### Verify the user source version

**A correct line number doesn't prove the excerpt came from the recorded build.** `--user-src` reads the supplied file at the recorded position even if that file has since changed. Try this from the checkout root with the shipped JSONL. It edits line 49 only in a temporary copy. You don't need uftrace, a rebuild, or a new recording.

```bash
(
  set -eu
  work=$(mktemp -d "${TMPDIR:-/tmp}/fg-user-source-version.XXXXXX")
  mkdir -- "$work/recorded" "$work/edited"
  cp -- samples/demo_mixed.c "$work/recorded/"
  sed '49s/MSG_DONTWAIT/0/' "$work/recorded/demo_mixed.c" > "$work/edited/demo_mixed.c"
  (cd "$work/recorded" && sha256sum -- demo_mixed.c) > "$work/source.sha256"
  (cd "$work/recorded" && sha256sum -c "$work/source.sha256")
  if (cd "$work/edited" && sha256sum -c "$work/source.sha256"); then
    printf 'Expected the edited source to fail verification\n' >&2
    exit 1
  fi
  for version in recorded edited; do
    fgreport -P -o "$work/$version.html" samples/sample_mixed.jsonl -- \
      --no-config --user-src "$work/$version"
  done
  printf 'Reports: %s\n' "$work"
)
```

The original sample reports `OK`; the edited copy reports `FAILED` and is used only for the comparison.

1. Open `recorded.html` and `edited.html` from the directory printed after `Reports:`.
2. In both reports, enter `^receive_frame$` in **Timeline → Find function** and press Enter twice to reach `2 / 2 calls`. Both show `demo_mixed.c:49`.
3. Scroll within the call details panel to **User call site source** and expand it if collapsed. The highlighted line uses `MSG_DONTWAIT` in the original and `0` in the edited copy.

Swapping the source changes the excerpt, not the recorded calls, arguments, or durations.

For real analysis, ask for the **source snapshot and checksum list from the build**. Keep the recorded relative paths and verify the snapshot before using `--user-src`. A checksum proves the copy matches the list; hashing your current checkout after the fact doesn't link it to the recorded executable. If you can't verify the source version, omit `--user-src` and analyze the recorded calls rather than using mismatched code to explain arguments or branches.

### Make source paths portable before recording

If the source tree will move, record paths relative to its root. This is a build-time choice, not a way to rewrite an existing JSONL export. The following x86_64 Linux example uses GCC and the installed patched `fguftrace`. Run it from the checkout root; it builds outside the source tree and prints the path to the completed export:

```bash
(
    set -eu
    source_root=$(pwd -P)
    capture_dir=$(mktemp -d)
    recorder=$(command -v fguftrace)
    cd "$capture_dir"
    gcc -pg -g -O0 -fno-omit-frame-pointer \
        "-fdebug-prefix-map=$source_root=." \
        -o demo_mixed "$source_root/samples/demo_mixed.c"
    printf 'FuncGraph demo\n' > demo-input.txt
    : > demo-output.txt
    fgcapture --user --uftrace-bin "$recorder" -o capture.data -- \
        ./demo_mixed demo-input.txt demo-output.txt
    cmp demo-input.txt demo-output.txt
    "$recorder" dump --fgraph --srcline -d capture.data > capture.jsonl.part
    mv -- capture.jsonl.part capture.jsonl
    printf 'Export: %s/capture.jsonl\n' "$capture_dir"
)
```

On the analysis machine, put `capture.jsonl` and the matching `samples/demo_mixed.c` under a new directory, keeping `samples/` in the path. From that directory, generate the report without uftrace or a compiler:

```bash
fgreport -P -o capture.html capture.jsonl -- --no-config --user-src "$PWD"
```

In **Timeline**, search for `^receive_frame$` and press Enter twice. The second call should show a caller position ending in `samples/demo_mixed.c:49`, with `MSG_DONTWAIT` in **User call site source**. A leading `./` is fine. If your export still contains an absolute path, use the [absolute-path rule above](#choose-the-user-source-root); changing `--user-src` alone does not remap it. The compiler option does not redact trace payloads or verify that the source revision matches.

## Implementation status (2026-11-12)

The optional native capture/export foundation is implemented and validated on
x86_64 QEMU Linux **7.4.0-rc2** and Raspberry Pi 4 Linux
**6.18.56-v8-MY_CUSTOM_KERNEL+**. FuncGraph imports **user-only, kernel-only and
mixed** recordings without a required `vmlinux` or native Python dependency.
Existing ftrace text and trace-cmd inputs still work. The unified
[`fgcapture --user` / `--mixed` wrapper](capture.md) now configures common
options and protects/restores idle tracefs for mixed recording.

For a real application and an instrumented third-party library, see the
[pigz + zlib compression case](pigz.md).

## Mixed sample: follow `sendto` into the kernel

Open [sample_mixed.html](../sample_mixed.html) in your browser, or use the
[GitHub Pages sample](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html).
Switch to **Timeline** with default **Context** colors. Follow
`main → run_round → exchange_loopback → send_frame → dispatch_datagram → sendto → __x64_sys_sendto → … → loopback_xmit`.
Select `dispatch_datagram` to see its recorded function address, the five
arguments (including the 512-byte length), and return value `512`. Click
`demo_mixed.c:33` on the `send_frame` stack row for the recorded call site;
`dispatch_datagram` retains its separate function entry at line 25. The two `receive_frame` calls return
`512` and `-1`; the latter uses `MSG_DONTWAIT` on an empty queue. Its user return
is not the raw kernel return value.

Select `__x64_sys_sendto` to see the boundary at the same point in the call
stack and as a thin line over the recorded kernel interval. Text shows an
underlined `K` on that entry, arguments and addresses on user entry rows, and
returns on user exit rows. Use `space:user` or `space:kernel` to inspect one space.

The [checked-in JSONL](../samples/sample_mixed.jsonl) is a scoped extract from
the x86_64 QEMU Linux `7.4.0-rc2` capture of [`demo_mixed.c`](../samples/demo_mixed.c)
on November 11, 2026, with `--auto-args --srcline -T '.@callsite'`. It contains 25 user calls,
689 kernel calls, 25 recorded user call-site events and five linked transitions.
The extract keeps the original call records and call-site events (including
addresses, parameters and raw return values), but not scheduler/perf events.
Nineteen user calls have decoded, named arguments and nineteen have decoded returns,
covering `main`, `run_round`, file transfer and the multi-layer UDP path.
The original capture has been re-exported with the updated native exporter:
`open` shows `pathname="/tmp/…/input.bin", flags=0` (and the output path with
`flags=1`), rather than an undecoded hexadecimal payload. These two names come
from uftrace's built-in prototype, not kernel BTF. Application parameter names
are recovered from the original ELF with build ID
`cd90ee161534e786e7bdd7dc67f8d400bfce81df`; its symbol offsets, source lines and
argument/return specifications match the saved debug metadata. All 25 user
call sites now have captured symbol bounds and display `function+offset/size`,
including `main+0x73/0x196` for the first `open`. Original timestamps, addresses,
payloads, decoded scalars, source positions and all 714 calls remain unchanged.
The published report uses the matching kernel debug image: 306 unique kernel
functions retain entry locations in the call stack, and 465 unique captured
kernel call sites resolve to source, including 282 inline chains. Links are pinned
to Linux `v7.4-rc2`. Select `__x64_sys_sendto` for its `net/socket.c:2286` stack
entry and **Call site source** in `do_syscall_x64`, `arch/x86/entry/syscall_64.c:61`.
The recorded PC `0xffffffff82129117` is retained separately from
`do_syscall_64+0xb7/0x580`. Expanding its Text row shows the same call-site chain.
The matching BTF also verifies the nonblocking receive error path and supplies
safe argument-name prefixes for 283 kernel functions and typed values for 295 functions. Select `__sys_sendto` for
`fd`, `buff`, `len`, `flags`, `addr` and `addr_len`; expand **Raw argument slots**
to inspect the unchanged recorded values. Select each `receive_frame` call to see
its distinct caller line, `demo_mixed.c:47` or `demo_mixed.c:49`, rather than its
shared entry at line 36. The caller return PC is retained separately from the
recorded callee address, alongside the explicit **call site address** (`PC - 1`).
For `__x64_sys_sendto`, **args (BTF)** shows its single `pt_regs` pointer, not six
invented arguments; the unchanged register slots remain expandable.
Missing libc source stays unavailable, not kernel-linked.
The complete native export was independently checked against 112,287 saved kernel
records, and all 75 snapshotted tracefs settings were restored exactly. Viewing the
HTML needs neither the kernel tree nor uftrace. To rebuild it from the repository
root, provide the matching debug-enabled image and source repository:

```bash
python3 funcgraph.py --no-config --timeline --enable-fold --filter \
    --user-src samples --report-mode single --func-links --fast --highlight-code \
    --vmlinux /vol_1t/Qemu/linux/x86_64/vmlinux --kernel-src /vol_1t/Qemu/linux \
    --source-rev 7475ea8b58616b33c04afb976cf0fbaad9dd63fb \
    --source-browser github --source-browser-rev v7.4-rc2 \
    --output sample_mixed.html samples/sample_mixed.jsonl
FG_CONFIG=/dev/null python3 samples/make_shots.py --mixed-only  # needs Playwright + Chromium
```

Adjust the local paths to your matching build. Without that image, the following
still rebuilds the same recorded calls, timings, boundaries and user source,
but cannot resolve kernel source or perform the image's BTF checks:

```bash
python3 funcgraph.py --no-config --timeline --enable-fold --filter \
    --user-src samples --report-mode single --highlight-code \
    --output mixed-no-kernel-source.html samples/sample_mixed.jsonl
```

## Install and select the recorder

The release's Linux x86_64 / aarch64 wheels include the patched recorder and
its five libmcount recording libraries. Install the wheel matching your machine;
`py3-none-any` and the Python source distribution do not contain native binaries.
The platform wheels are built on Ubuntu 22.04, not tagged as manylinux. On Ubuntu,
install the system libraries, [create and activate a virtual environment](../README.md#install), and then install the wheel from the download directory:

```bash
sudo apt-get install libtraceevent1 libelf1 libdw1 liblzma5 libstdc++6
python3 -m pip install './funcgraph-<version>-py3-none-linux_x86_64.whl[all]'
fguftrace --version
```

Use `linux_aarch64` on ARM64. `fguftrace record ...` and `fguftrace dump ...`
run the installed recorder with a relocated libmcount path automatically.
`funcgraph --uftrace DIR` and `fgreport --uftrace DIR` choose an explicit
`--uftrace-bin PATH` first, then the bundled recorder, then patched `uftrace`
on `PATH`. An invalid override or incomplete bundle is an error, not a silent
fallback. Upstream uftrace without the maintained patches cannot export `--fgraph`.
Reading saved JSONL needs none of these native runtime libraries or executables.
`fgcapture` defaults to the kernel-only text recorder; `--user` and `--mixed`
select its simplified uftrace backend. `fgcapture.sh` also delegates these modes.

Spaces in workload executable/shared-library paths, recording directories and
user source paths are supported; quote their shell arguments. Captured mapping
names retain internal tabs and trailing spaces too. Export uses saved symbols
and source metadata even after the original executable/library is moved away.
Older recordings whose mapping paths were already truncated must be recorded
again; neither re-export nor HTML generation can recover missing capture data.

**ARM64 argument recording:** Raspberry Pi GCC 14.2.0 with `-pg` overwrites `x0`
before `_mcount`; that mode's `arg1` is not the original first argument. Do not
guess missing values from old recordings. Rebuild every traced object and library
with `-fpatchable-function-entry=2` instead of `-pg`, and record with `-P .`.
Both NOPs must be at the function entry; do not use a nonzero second compiler
argument. The maintained patch enables these entries without Capstone and refuses
to rewrite ordinary instructions: it does not enable arbitrary uninstrumented
dynamic tracing. All 24 native export regressions pass on the Pi, including the
first argument, eight integer arguments, PIE/non-PIE, `-O0`/`-O2`, recursion and
shared-library paths.

```bash
cc -fpatchable-function-entry=2 -g -O0 -fno-omit-frame-pointer \
    -o demo_mixed samples/demo_mixed.c
fguftrace record -P . --auto-args --no-sched --srcline -T '.@callsite' -d user.data \
    ./demo_mixed demo-input.txt demo-output.txt
```

Prepare the input/output files as in the README. Rebuild shared libraries with
the same instrumentation and add `-P '.@libexample.so'` for each selected library;
`-P .` alone does not select every library. Retain `-P .` for mixed recording and
select kernel functions for the actual architecture. The QEMU examples below
target x86_64: do not copy their `__x64_sys_*` filters to ARM64.

## Record task switches

There are two independent sources of scheduling observations:

- Upstream uftrace records perf scheduling events by default, subject to kernel
  support and permissions. `--no-sched` disables this source. FuncGraph preserves
  these events in Text, but does not infer CPU runs from their opaque perf stream
  numbers: the native export has `cpu=null` for this source.
- The **bundled, patched** recorder's `--kernel-full-info`, used with kernel
  recording (`-K`), also enables the available `sched:sched_switch`,
  `sched:sched_waking` and `sched:sched_wakeup` tracepoints. FuncGraph uses these
  CPU-tagged records for scheduling and wakeup analysis. **`--no-sched` does not
  disable these kernel tracepoints.** It avoids retaining a second perf source
  in the mixed examples; removing it does not turn off kernel scheduling.

For routine mixed captures, prefer `fgcapture --mixed -o CAPTURE -- ./app`,
which handles defaults, scheduling, lifecycle events and tracefs restoration.
The expert raw interface uses the full command in
[capture safety and current limits](#capture-safety-and-current-limits), keeping
`-K 30 --clock=mono --kernel-full-info`. Keep its architecture-specific kernel
filters and argument/return specifications. There is no need to add a uftrace
`--sched` flag: `fgcapture.sh --sched` is a separate kernel-only capture command,
not the raw uftrace option. Kernel recording requires appropriate
tracefs access and an idle, state-protected experimental environment.

After [exporting `capture.jsonl`](#move-a-recording-to-a-machine-without-uftrace), verify actual saved events, not only an `enable=1` readback:

```bash
rg -c '"name"\s*:\s*"sched:sched_(switch|waking|wakeup)"' capture.jsonl
```

No match means the export contains none of these records; it does not prove
that the task never switched. Retain the scheduling records when extracting
or filtering a capture. `samples/sample_mixed.jsonl` and its HTML retain all
14 switches, 28 waking events and seven wakeups from the original capture, plus
25 user call-site events. All original timestamps, addresses, arguments and
714 calls are preserved. Scheduling extends the report to about 705 ms around
6.19 ms of calls, so the initial view focuses on calls while the overview always
covers all recorded context. Use **Fit trace** / `0` / `Home` for the full extent
and **Tools → Navigate → Fit calls** to return to the calls, without changing
filters or analysis. A recorded switch-in can precede `main`; it is not a
replacement for the function's entry timestamp. See [CPU coverage](cpu-coverage.md).

## Generate a report

Use the [two import commands](#open-a-recording-you-already-have) for the recorded calls alone. Add `--user-src` to resolve user source against the matching checkout, for example:

```bash
fgreport -P -o capture.html --uftrace capture.data -- --no-config --user-src "$PWD"
```

The example assumes the recorded path is `samples/demo_mixed.c` and you're in the checkout root. For other layouts, [choose `--user-src` from the recorded path](#choose-the-user-source-root).

The directory reader runs the selected patched executable with
`dump --fgraph --srcline`. For a development build, optionally add
`--uftrace-bin build/uftrace-x86_64/bin/uftrace`. JSONL is detected from the stream
header; `--input-format uftrace` selects it explicitly, including for stdin
and compressed input. Use one recording or JSONL per report. `--compare BASE`
accepts JSONL or a legacy trace file; Compare and `--export` group user and
kernel names separately, even when their symbols have identical spelling. See the
[worked comparison and export](examples.md#distinguish-same-named-user-and-kernel-functions).

- **Lifecycle milestones:** when `sched_process_exec` / `sched_process_exit` records exist,
  Timeline's **Exec / exit** panel lists every recorded event in pages of at most 100 rows.
  **Previous page** / **Next page** replace the rows rather than accumulating DOM nodes.
  Click a **Trace time** to center its recorded position at the current zoom, within report
  bounds, without requiring Text, changing filters or inventing a function selection.
  The list is unfiltered; a hidden kernel track stays hidden when locating its event.
  **Export CSV** includes all pages, task identities, trace lines, relative nanoseconds and
  recording-clock status. Absolute `timestamp_ns` adds a safe integer offset to the string
  origin without floating-point conversion; an unsafe offset leaves this field empty.
  Exec means the new image is installed; exit means a task is exiting, not its final reap.
  Missing milestones are not inferred. Unverified user/kernel clocks remain separate and
  CSV explicitly records `clock_aligned=false`. Track markers visit only the visible range
  and coalesce identical pixels per track without removing any original event.
  Pagination bounds panel DOM, not total report or CSV-export memory; all events and their
  index remain in memory. See the [lifecycle performance record](performance-lifecycle.md)
  for the reproducible synthetic benchmark and its measurement limits.
- **Events without calls:** timestamped scheduling observations or uftrace exec /
  exit milestones can produce a Timeline with zero function records, including
  single / sidecar / auto delivery and `--no-text-view`. For example,
  `funcgraph events.jsonl --timeline --no-text-view --output events.html` needs no
  vmlinux or source tree for these events. A visible notice identifies the lack of
  recorded function calls; Tasks, wait chains and event CSV remain available.
  A single milestone is only an observed point, not an invented call, CPU duration
  or process lifetime. Search has no calls to match, **Hide unmatched** is disabled,
  and shared filters affect Text lines only, leaving event context unfiltered.
  Empty, loss-only, unknown-event-only and untimed input do not invent a Timeline.
  Kernel scheduler events still count as kernel observations when no kernel calls
  exist, so unverified user/kernel clocks keep task identities separate.
- **Mixed:** Timeline's default Context colors distinguish user code from
  kernel execution. The thin line along a linked kernel root's top edge spans
  exactly that recorded interval, at the depth where it occurred. Text uses
  `U` / `K` and underlines the boundary tag; the call stack separates the two
  spaces at the same transition. Single-space reports omit the divider.
- **Kernel context:** joining the call stacks keeps the recorded kernel flags
  on kernel frames only. Timeline details use the entry's IRQ/BH, hardirq,
  softirq, NMI, reschedule, preemption and migration state. Text filters each
  record independently, e.g. `space:kernel AND irqs:d`. Missing context is
  not inferred. The meaning of bit `0x02` depends on the saved kernel release.
- **Matching:** pair native entry/exit by thread, address space, depth and
  address, then link a complete kernel root only inside a recorded user call
  of the same thread with a verified shared clock. This establishes temporal
  containment, not the exact user instruction. It uses record timestamps, not
  graph-internal counters. Unmatched calls remain visible; conflicting roots
  use an unjoined lane. Missing or incompatible clock readbacks leave the
  spaces separate with a warning; do not compare their times.
- **Sources:** recorded user file:line positions are shown independently of
  kernel source resolution. `--user-src DIR` embeds excerpts only for paths
  that resolve within that root; click the source position in the stack or
  expand its Text row. Missing and out-of-root files remain plain locations.
  User frames never use the kernel `--base-url`, even for identical names. Use
  `--no-text-view --keep-source` to keep excerpts without mounting Text.
  For kernel functions, add `--vmlinux`, `--kernel-src` and `--func-links` to resolve
  entry locations and embed source excerpts in Text and Timeline. The selected
  `--source-rev` / `--source-url` provider also supplies these excerpts. Source
  links use the kernel browser and revision. A resolved captured call site takes
  precedence over the function-entry excerpt; the latter remains a labeled
  fallback. Missing debug positions or files leave the source unavailable rather
  than borrowing a user location.
- **Kernel call sites:** updated native exports add optional `retaddr_symbol`
  metadata from the recording's saved `kallsyms`, never the analysis host's live
  table or a guessed KASLR slide. Text and Timeline display
  `function+0xOFFSET/0xRANGE [module]`; the original return PC remains in JSONL and
  report metadata and is shown separately in Timeline. The range ends at the next
  distinct saved symbol, not a measured ELF function size. Lookup uses `PC - 1`
  to choose the preceding function at an exact boundary, but keeps the original
  return offset; the existing source resolver subtracts one exactly once.
  Module callers retain their module identity and require the matching module
  image. Unknown, redacted, non-code or unbounded symbols stay raw. Older raw-only
  JSONL is still supported; re-export its original capture with the updated patched
  executable to obtain symbol metadata. Supplying only an arbitrary vmlinux does
  not authorize guessing raw addresses.
- **User call sites:** `recorded address` identifies the callee, not the instruction
  that called it. Add `-T '.@callsite' --srcline` when recording, for example:

  ```bash
  fguftrace record --srcline -T '.@callsite' -d capture.data ./app
  funcgraph --uftrace capture.data --user-src "$PWD" --timeline --enable-fold --output report.html
  ```

  The updated patched exporter preserves the event bytes and return PC, resolving
  `PC - 1` with the recorded session's module maps and matching debug images.
  Text and details show one **caller site**, formatted as `function+0xoffset/0xsize`
  like kernel callers. Its offset uses `PC - 1` and the correct session's
  executable/library mapping, including PIE and dlopen relocation. The original
  return PC remains in export/report metadata, not a separate detail row;
  **recorded address** still identifies the callee entry. These addresses are
  never substituted for one another; `PC - 1`
  identifies a position inside the call, not necessarily its instruction start.
  An event is paired only with the next user record of the same thread when that
  record is an entry exactly one ns later. Loss or mismatches never invent a site.
  Text and details prefer **User call site source**. A stack's parent row uses
  the child's site only when the captured caller symbol matches that parent.
  Older JSONL without symbol bounds shows `offset unavailable`, never a guessed
  offset; re-export its original capture with the updated bundled uftrace to
  obtain symbol bounds. Without a symbol, show the call PC as an unresolved site.
  Otherwise the explicitly labeled function-entry fallback and original addresses
  remain. Re-record old captures without call-site events: regenerating HTML cannot
  recover a caller PC that was never recorded.
- **Kernel argument counts and widths:** matching `--vmlinux` or `--btf` trims
  **args (BTF)** and Text to a trusted prototype, displaying `name=typed_value`.
  Integers are masked to their declared BTF bit width, then interpreted with the
  correct signedness: an `int` slot of `0xdeadbeefffffffea` becomes `-22`, while
  an `unsigned char` becomes `0xea`. Pointers retain exact hexadecimal values
  at the known target word size, without dereferencing or JavaScript floating-point
  conversion. Zero-parameter functions hide spare slots; missing captured slots
  use `…`, never invented values. **return (BTF)** applies the same width/sign
  correction, boolean returns use bit 0 as `true/false`, and `void` has no value.
  Expand the initially collapsed **Raw argument slots** or **Original return bits**
  for unmodified register values; there is no duplicate visible **raw return** row.
  The JSONL and model retain their original data.
  Only an ABI-safe integer/pointer prefix is interpreted. Aggregates, floats,
  variadic tails, conflicting prototypes and unknown pointer
  word sizes never force a count/slot mapping. Remaining slots use `slotN`.
  Full compiler-suffixed names are matched first: an exact BTF prototype for
  `fn.isra.0` or `fn.constprop.0` is not discarded just because it is a clone.
  If only `fn` has BTF, removing the suffix alone is not sufficient: optimizations
  may remove or reorder parameters. For a matching ELF with DWARF, the optional
  `fast` dependency (`pyelftools`) verifies the complete argument names, scalar
  widths and entry-register layout before reusing that BTF prototype. This
  conservative fallback currently supports x86-64 and AArch64; missing symbols,
  debug aranges or entry locations, ambiguous prototypes and changed layouts
  keep **raw args**. Return-type equivalence is not inferred from argument
  locations. Raw BTF alone still supports exact suffixed prototypes, but cannot
  prove an alias's ABI. BTF is indexed once by function name; ELF/DWARF checks
  are batched per source/compilation unit and cached per report, not per call.
  Ordinary and exact-suffix matches require no DWARF lookup. Without matching BTF, **raw args** and
  **raw return** remain; byte-for-byte equivalence with every kernel version's
  `cat trace` formatter is not claimed.
- **BTF reader dependencies:** the report-side `fglib/btf.py` uses only the Python
  standard library for BTF parsing; neither libbpf nor bpftool is required.
  The optional compiler-clone ABI check uses the existing `fast` extra, not libbpf.
  It reads matching raw
  BTF, ELF `.BTF` sections and module split BTF with its base, extracting the
  prototypes and scalar types needed here. It is not a complete libbpf replacement
  and does not load eBPF programs. Native recorder build dependencies are separate;
  see the reproducible build section below.
- **User arguments:** compile with debug information and record with `--auto-args`,
  or specify `-A` / `-R` explicitly. For example,
  `fguftrace record --auto-args --srcline -T '.@callsite' -d capture.data ./app`.
  Automatic scalar values follow uftrace replay's number formatting. Saved
  length-prefixed C/C++ strings are displayed as quoted literals; quotes,
  backslashes and nonprintable/non-ASCII bytes are escaped. Enum arguments retain
  their numeric values. A recorded string `"NULL"` remains a string: the native
  payload cannot distinguish it from uftrace's null-string marker. Original
  bytes remain expandable. Floats, aggregates and other unsupported layouts
  retain the complete raw payload, never a partially decoded argument list.
  For PLT calls, names from uftrace's built-in prototypes are used only when the
  saved index, ABI location, format, width and enum identity match. The provenance
  explicitly distinguishes these from recorded user DWARF, which takes priority;
  mismatches remain `slotN`. Variadic arguments such as `open`'s optional mode
  are not invented when the capture contains only pathname and flags.
  Absent specifications are not guessed. Kernel BTF never trims or names user parameters. Old captures
  without argument payloads must be recorded again.
- **Filtering:** with `--filter`, use `space:user` or `space:kernel` in Text
  or Timeline's shared Filter. Sidecar reports can apply this filter before
  Text loads. CLI tree pre-filters are not supported on uftrace streams yet.
  `ret:all` or `ret:="-22"` uses Timeline's known kernel errno classification,
  requiring matching BTF; user negatives, untyped raw bits and unsigned returns
  are not guessed to be kernel errors. Text fold summaries retain recorded scalar
  returns, including `0` and `false`, with BTF width correction for kernel values.
  Void returns and raw-byte-only payloads do not invent scalars. If return records
  were saved, regenerating older HTML is sufficient; rebuilding cannot recover
  returns that were never recorded.
- **User API failure hints:** conservative symbol-rule matches flag `-1` from
  explicit APIs such as `open/read/write`, or NULL from `fopen/opendir`, without
  guessing errno. `pthread_create/join/detach` and `posix_memalign` return positive
  error numbers directly; recorded values stay intact and known names are appended.
  Details, hover, Text and **Errors → User API failure hints** share these results.
  Use `space:user AND result:failure`. Unknown APIs, comparisons and allocator NULLs
  stay unclassified; user hints never join kernel errno chains. Symbols are not
  verified library identities; a custom same-named function may differ. See
  [rules and limitations](user-api-failures.md), including missing returns and why
  a user `-1` is not EPERM.
- **Uncertainty:** missing entries/exits and losses are marked, not filled in
  as measured calls. CPU for user calls remains unknown. User values appear
  when uftrace recorded supported scalar argument/return specifications;
  otherwise recorded bytes are labeled as raw bytes, not guessed. The
  recorded address is not a resolved source address. Kernel returns use matching
  BTF types when available while retaining raw bits, with errno analysis
  only for known BTF types. Kernel scheduler tracepoints drive scheduling
  analysis; perf events do not produce duplicate intervals. The JSONL retains
  native fields not projected into the report.

## Reproducible native build

The upstream base is locked to `842ed731248a9daded38774d8fb26c7b09474461`
(v0.20). [`third_party/versions.json`](../third_party/versions.json) locks this and
the three raw-decoder repositories to their current full commit SHAs. The build
checks every gitlink against this lock and requires a clean uftrace checkout at
the selected commit before applying patches. Do not use `git submodule update --remote`.
See [dependency pins](../third_party/README.md) before intentionally upgrading.

Building or updating the native payload requires a Git checkout, not an installed
Python wheel/sdist. Installing a native release wheel does not require a compiler.

```bash
git submodule update --init third_party/uftrace
scripts/uftrace.sh check
JOBS=4 scripts/uftrace.sh build
build/uftrace-x86_64/bin/uftrace --version

CROSS_COMPILE=aarch64-linux-gnu- scripts/uftrace.sh build --arch arm64
```

Build prerequisites: compiler/make/pkg-config and libtraceevent development
headers/libraries for kernel decoding; libelf/libdw development packages enable
user DWARF source lines. Optional upstream features depend on installed libraries.
Cross builds need matching **target** libraries and pkg-config settings, not just
a cross compiler. `arm64` maps to upstream's `aarch64`; output paths use the latter.

The script verifies the indexed submodule pin, archives pristine source, applies
each patch in order, and builds into `build/uftrace-src-ARCH` and
`build/uftrace-ARCH`. It refuses to overwrite either directory. Move/remove them
explicitly before rebuilding. It isolates Git discovery so the outer FuncGraph
repository cannot supply uftrace's version. The install prefix contains the pin
and SHA-256 patch manifest. No system installation or ldconfig changes are made.

To change patches:

```bash
git -C third_party/uftrace worktree add --detach "$PWD/build/uftrace-dev" HEAD
# Apply the existing series with git am in this worktree before editing.
# Commit each logical change, then regenerate and verify the entire series:
scripts/uftrace.sh refresh
scripts/uftrace.sh check
```

`refresh` requires a clean, linear worktree descended from the pin. It validates
the new series against an independent pristine archive before replacing the old
series. Upstream submission/removal conditions are in `patches/uftrace/README.md`.

To build a release payload, set `FG_UFTRACE_RELEASE=1` when running the build
script; this disables optional Python/Lua, curses, unwind and Capstone features,
but retains ARM64 two-NOP entry recording, reported as `patchable` rather than
general `dynamic` support in the version string.
Set `FG_UFTRACE_PREFIX="$PWD/build/uftrace-x86_64"` when building a platform wheel
(use `aarch64` on ARM64). The wheel carries the executable, all five recording
libraries, GPL-2.0 `COPYING`, the fixed base/patch hashes and a deterministic,
fully patched `source.tar.gz`. It does not bundle the OS shared libraries.
The release also attaches that corresponding source archive separately.
This does not select a project-wide license. Full commands and relocation tests
are in the [release checklist](releasing.md).

## Native export contract

User CALLSITE events may contain `user_callsite.symbol` with a runtime hexadecimal
`address`, integer `offset` and positive `size`. Bounds are valid only when
`address + offset == retaddr - 1` and `0 <= offset < size`; the importer rejects
contradictions. The event's `name` identifies that caller symbol. This optional
extension keeps old v1 streams readable and never replaces the original return PC.

[Export the recording with `fguftrace`](#move-a-recording-to-a-machine-without-uftrace). In a source checkout, use the path to your built `uftrace` (for example `build/uftrace-x86_64/bin/uftrace` from the checkout root) in place of `fguftrace`.

This exports JSONL, **not ftrace text**. The first record identifies
`schema=funcgraph.uftrace.v1`, integer nanosecond timestamps,
`order=streams`, and `depth_basis=address-space`. Each user task and kernel CPU
retains its recorded ordering/native depth. The importer merges by
integer timestamp, preserving tie order, and join kernel depth below the active
user frame of the same task. It must leave kernel activity outside recorded user
frames as roots. There is no implicit clock adjustment or synthetic completion.

- Function records: `type=entry|exit`, `space=user|kernel`, `time_ns`, `tid`,
  `cpu`, `depth`, hexadecimal `address`, `name`; user records also carry recorded
  `pid`/`comm` and available `source={file,line}`. Unknown user CPU is `null`.
- Kernel context: `common_flags`, `common_preempt_count`; optional hexadecimal
  `retaddr`, `retval`, `args` array, integer `calltime_ns`, `rettime_ns`, `overrun`.
  Missing fields are omitted; empty arrays are distinct from missing arrays.
  Flexible/fixed/dynamic/relative arrays use recorded format bounds and byte order.
  Malformed arrays fail the export rather than silently becoming absent.
  Graph-internal call/return counters need not share the record timestamp's clock
  origin; do not use them to sort or align mixed records. `time_ns` is the record
  timestamp; the two native counters remain separate evidence.
- `retval` is **untyped raw bits**, not a proved errno, signed integer or pointer.
  Field presence does not prove that its tracing option was enabled: consult
  `kernel_settings` readbacks. No BTF type/provenance is invented.
- Kernel tracepoint `event` records retain the original **common PID**, name,
  formatted payload and flags, including scheduling events from other tasks.
  User event/argument payloads, when present, retain their `payload_hex` bytes.
  Supported automatic, signed/unsigned integer and hex/pointer specifications (8, 16, 32,
  or 64 bits) add optional `user_args` (entry list of strings) or `user_retval`
  (exit string). Strings avoid losing 64-bit precision in browsers. An unsupported
  or incomplete specification leaves the whole payload raw; older exports still work.
- New captures made with the patched recording libraries also save available user
  DWARF parameter names in the capture's `.dbg` files. Build the application and
  relevant libraries with `-g`; `--auto-args` or explicit `-A` specifications can
  retain names. Export adds an optional `user_arg_names` list aligned with
  `user_args`, using `null` for an unmatched location. Lookup uses the recorded
  session, mapped module, function address and integer/floating/register/stack
  binding, not a global function-name match or kernel BTF. Explicit capture
  specifications still determine which values and widths are recorded; names
  never add, remove or reinterpret their values.
  Text and Timeline show `count=3` when a name is known and `slotN=value` for
  unmatched entries in a partly named list. Timeline keeps the original payload
  under **Original argument bytes**. Old recordings without the saved names keep
  their value-only display; updating only the exporter cannot recover missing
  capture metadata, so record again with the updated executable **and** recording
  libraries. Stripped DWARF, conflicting metadata, signature-specialized compiler
  clones, or unmatched custom locations
  remain unnamed. Complex/unsupported formats still retain raw bytes rather than
  inventing values or parameter names. The checked-in mixed sample predates this
  metadata and is not rewritten with guessed names.
- Perf `event` records have `origin=perf`, `space=null`, unknown `cpu=null`, an
  opaque stream index and the available scheduling/task/comm fields. Do not count
  perf scheduling and equivalent kernel tracepoints twice in an importer.
- `lost` records preserve the loss count. Kernel page loss belongs to a CPU,
  with `tid=null`; it is not falsely attributed to the next task on that CPU.
- `clock` comes from `funcgraph-clock`, written by new captures. Old captures
  lacking it export `null`. `kernel_settings` comes only from saved
  `kernel-funcgraph.info`, never from the machine doing the export. Its
  `trace_clock` lists the actual selected kernel clock in brackets.
- The last record is `{"type":"end","complete":true}` for a completed export.
  Missing/false completion must not be accepted as a complete capture. Kernel
  decode errors exit unsuccessfully. Capture loss is still loss even when all
saved bytes were successfully exported.

## Capture safety and current limits

`uftrace record --kernel-full-info` enables available graph options and
`sched_switch`, `sched_waking`, `sched_wakeup`; absent capabilities are reported
as unavailable, not simulated. The current upstream reset code restores defaults,
**not the prior tracefs configuration**. Use [`fgcapture --mixed`](capture.md)
for automatic snapshot/restoration, or provide an explicit equivalent guard
around raw `fguftrace record`. Run kernel recording only in an idle, dedicated
experimental environment. Do not use it against an
active tracing session. Trace buffer contents cannot be restored by restoring
settings.

Use a `-pg -g -O0 -fno-omit-frame-pointer` dynamic build of `samples/demo_io.c`,
private input/output files, a shared `--clock=mono`, a suitable kernel buffer
and architecture-specific syscall graph roots. Wide/deep unfiltered captures
may overflow. Source files for Pi experiments were copied from this repository;
the old `/vol_1t/raspi/linux` path does not exist on the currently reachable Pi.

For the mixed demo, build `samples/demo_mixed.c` with the same flags. In the
idle tracefs validation environment, pass separate exact syscall roots and
explicit `-A`/`-R` specifications, for example:

```bash
uftrace record -K 30 --clock=mono --kernel-full-info --no-sched --auto-args --srcline -T '.@callsite' -d CAPTURE \
    -F '__x64_sys_read@kernel;__x64_sys_write@kernel;__x64_sys_sendto@kernel;__x64_sys_recvfrom@kernel' \
    -A 'dispatch_datagram@arg1/i32,arg2/x64,arg3/u64,arg4/x64,arg5/u32' \
    -A 'receive_frame@arg1/i32,arg2/x64,arg3/u64,arg4/i32' \
    -R '^(read_block|write_block|send_frame|dispatch_datagram|receive_frame)$@retval/i64' \
    -R '^(transfer_file|exchange_loopback|run_round)$@retval/i32' \
    ./demo_mixed INPUT OUTPUT
```

QEMU 7.4 exposes args and retaddr together. This must not be extrapolated to
older kernels: the Pi 6.18 record layout/capabilities are validated separately.
Native depth and CPU are preserved; no bounded-memory/global-sorting claim is
made for the exporter or importer.

## Validation

```bash
FG_UFTRACE_REQUIRED=1 PYTHONPATH=tests python3 -m unittest \
    test_uftrace_build test_uftrace_export -v
python3 tests/verify_uftrace_records.py CAPTURE capture.jsonl
```

The hermetic tests need no root or tracefs. They record an instrumented local
user workload and inject independently generated kernel pages for both byte
orders, 32/64-bit words, entry/retaddr formats, fixed/flexible/dynamic/relative
arguments, absent return values, sparse CPUs, common PID, malformed arrays,
unknown events and explicit losses. CI builds the pinned patched release and
requires these tests; the Python-only suite can skip the optional executable.

The offline verifier independently decodes the saved ring pages and compares
every exported kernel record's timestamps, CPU/PID, type, native depth, full
addresses, flags, preempt count and optional raw fields. It does **not** compare
against `cat trace` after uftrace drained the live buffer; that would not be a
same-run reference. Experimental snapshots verify every saved setting after
completed captures, separately from byte-decoder verification. The unified
wrapper additionally tests failure/cancellation cleanup and restoration; this
does not change the raw recorder's reset semantics.

### Local native package acceptance (2026-11-11)

- The complete x86_64 native/browser suite runs 673 tests: 670 pass and three
  optional cases skip.
- Both x86_64 and Raspberry Pi ARM64 pass all 24 native export regressions.
  ARM64 is built cleanly from the corresponding source and also passes two
  two-NOP safety cases and two mapping-path unit tests, without relaxing argument assertions.
- Both platform wheels pass Twine and base/`[all]` installation checks outside
  the checkout, with the original native build prefix moved away for each run.
  The extras run passes 12 of 13 tests, skipping only the unrequested raw-install
  integration. The Pi has no `gawk`; source snippets and tail-call assertions pass.
- The wheels carry byte-identical nine-patch native source archives. All four
  upstream gitlinks and locks remain unchanged; 36 independent dependency,
  build and runtime tests pass on each architecture.
- After isolating listed-source test fixtures from host `gawk` availability,
  92 affected source/browser regressions and 18 additional Pi source regressions
  pass. The real no-`gawk` installation check does not use that fixture.
- The installed ARM64 recorder completes the user-only pigz/zlib workload with
  1,108 calls: `deflate` retains its nonzero original pointer and `4` arguments,
  returns `1`, and gzip round-tripping matches byte-for-byte. An offline browser
  verifies the details and clickable `deflate.c:981` source without extra requests
  or JavaScript errors.

These are local build/installation results, not evidence of a push, successful
GitHub Actions run or published Release. This ARM64 pigz recording is user-only;
it does not replace the real kernel capture/byte comparisons below.

### Real capture evidence (2026-11-11)

| Environment | Kernel records independently matched | Context | Restored settings |
| --- | ---: | --- | ---: |
| QEMU, x86_64, 7.4.0-rc2 | 79,118: 39,539 entries + 39,539 exits + 40 events | args + retaddr + retval | 74 / 74 |
| Pi 4, aarch64, 6.18.56-v8-MY_CUSTOM_KERNEL+ | 317,693: 158,761 entries + 158,695 exits + 237 events | retaddr + retval; args absent from the actual records | 68 / 68 |

Both captures use `mono`, contain 15 user entries/exits each, and resolve `main`
to `demo_io.c:22`. The ten syscall root entry/exit records inside `main` lie
inside their matching user `read`, `write`, `sendto`, and `recvfrom` wrappers
without clock correction. Scheduling/perf events are also preserved. No explicit
page-loss or nonzero graph-overrun record was observed in these two scoped runs;
this is not a guarantee about wide/unfiltered captures.

The Pi raw stream contains 66 more kernel entries than exits, and a naive
single-stack check also encounters interrupt-context discontinuities. Byte-level
agreement is **not proof of a complete call tree**: the importer must retain
incompleteness/interrupt distinctions instead of synthesizing measured returns.
The old kernel reports args enabled even though retaddr-format records contain
no arguments. Actual records, not requested/read-back options alone, determine
which data can be shown.

Validation also caught an upstream kallsyms bug: lower-address module groups
arriving after core symbols produced underflowed function ranges, falsely naming
`__arm64_sys_read` as `vc4_cec_irq_handler_rx_bare`. Patch 0004 recomputes ranges
after sorting. A regression fails on the pre-fix build and passes after the fix.
Raw addresses remain unchanged and authoritative.

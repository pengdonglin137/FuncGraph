# Unified recording with fgcapture

[简体中文](capture.cn.md) · [Install](../README.md#install) · [Command-line reference](cli.md#fgcapture)

`fgcapture` is the installed entry point for kernel text, raw, user-only and mixed
recording. To record kernel text on a machine without FuncGraph, use the
[standalone `fgcapture.sh` example](../README.md#no-funcgraph-on-the-target-fgcapturesh).
The Bash script uses standard Linux tools such as `flock`; it does not need Python
in kernel-text mode. Its `--user` and `--mixed` options delegate to the Python recorder.

Already have a trace? [Open it without recording again](../README.md#already-have-a-trace-generate-a-report-directly).
No trace yet? [Replay the included samples without capture privileges](examples.md#offline-replay).

[Record a kernel function graph](#case-3-kernel-only-recording-without-rebuilding-an-application) · [Record a scheduling `.dat`](raw-input.md#capture-a-new-recording) · [Try user/mixed capture](#quick-start) · [Trace kernel calls in a running process](#trace-threads-in-a-running-process) ·
[Add events alongside calls](#record-functions-and-extra-events-together) · [Recover after a capture error](#check-what-was-saved-after-a-capture-error)

## Decide what to record

Start with the question the report must answer. A different viewer or preset can reveal recorded data, but cannot add events, arguments or calls that the recorder missed.

| Question | What to record | What to check in a short pilot |
| --- | --- | --- |
| When did a task stop running, wake, or get CPU time again? | [Scheduling-only raw capture](raw-input.md#capture-a-new-recording) with `fgcapture --raw`. No function graph is needed. | Find the task in Timeline. Check `sched_switch` for switch-out and resume; `sched_waking` identifies a wake request and `sched_wakeup` marks readiness when a matching event is available. |
| What was the kernel doing around that wait? | Use [`fgcapture --kernel --sched`](#case-3-kernel-only-recording-without-rebuilding-an-application) for function-graph text plus scheduler events. For a container that opens directly in KernelShark, switch to `fgcapture --raw --function-graph` after checking the [per-instance graph requirements](raw-input.md#capture-a-new-recording). | Look for a function call and scheduler events from the same interval. A successful scheduling-only recording has no function slices. |
| Which application function called into the kernel in this run? | Choose [mixed capture](#mixed-capture). Use [user-only capture](#user-only-capture) instead if kernel calls are not needed. Record the application and libraries built with instrumentation and debug info. | Look for a known application function and, for mixed capture, its connected kernel calls. The default syscall roots and depth do not record every kernel function. |
| What argument or return value did a specific call carry? | Choose the mode that records the call, and keep the argument/return capture options enabled where supported. Preserve the matching kernel and application debug artifacts to resolve types and source later. | Verify the actual field on a known call. Kernel trace options and uftrace's automatic specifications are requests, not guarantees that the field is recorded. |

Before a longer recording, reproduce the operation once in a short window. Open the report and confirm the expected task, call, and event type; check **Text** for the original rows and for lost-event warnings in the relevant interval. If evidence is missing, [check the recording](guide.en.md#check-what-was-recorded) before collecting more data. In **Wait chain**, `not recorded` means unknown, not zero.

## Choose a package and capture mode

**Recording kernel data only?** If you already have `fgcapture`, you don't need to install or check uftrace. Use the [kernel text example](#case-3-kernel-only-recording-without-rebuilding-an-application) or the [raw recording instructions](raw-input.md#capture-a-new-recording) for a binary `.dat`. The platform wheel setup below is for user/mixed recording or uftrace directory import.

Download the wheel for the **machine that will run uftrace** from GitHub Releases:
the capture host for recording, or the analysis host for importing an uftrace directory.
Install the local file; this release workflow does not publish to PyPI. [Create and activate a virtual environment](../README.md#install) first, then run the following from the download directory. Replace
`<version>` and `<arch>` with the version and architecture (`x86_64` or
`aarch64`) in the downloaded filename:

```bash
uname -sm
python3 -m pip install './funcgraph-<version>-py3-none-linux_<arch>.whl'
fgcapture --help
fguftrace --version
```

| Package / use | Selection and requirements |
| --- | --- |
| x86_64 Linux recorder | `linux_x86_64.whl`, including patched uftrace and five libmcount libraries |
| ARM64 Linux recorder | `linux_aarch64.whl`, also including the recorder and libraries |
| Python-only wheel / sdist | No compiled uftrace; user/mixed recording requires a separate patched build |
| Reading saved JSONL | No uftrace needed; call visualization alone needs no vmlinux. See [export and transfer](uftrace.md#move-a-recording-to-a-machine-without-uftrace). |

Native wheels are not fully static. Ubuntu needs `libtraceevent1`, `libelf1`,
`libdw1`, `liblzma5`, `libstdc++6` and compatible glibc; see
[installation and architecture notes](uftrace.md#install-and-select-the-recorder).
The `[all]` Python extra isn't required for recording and does not install system shared libraries.
If `pip install` succeeds but `fguftrace --version` reports a missing `.so`, check the system library named in the error; reinstalling with `[all]` won't fix it.

| What to observe | Entry point | Recording requirements | Output |
| --- | --- | --- | --- |
| An existing program's kernel calls, without rebuilding it | `sudo "$(command -v fgcapture)" --kernel ... -- CMD` | Linux, root, Bash, tracefs; no uftrace | Text file |
| System-wide scheduling, or kernel calls you want to open in KernelShark | [`fgcapture --raw`](raw-input.md#capture-a-new-recording) | Linux, root, `trace-cmd`, and tracefs instances; recording a function graph also needs per-instance graph controls | Original trace-cmd `.dat` |
| Application and instrumented library functions | `fgcapture --user ... -- CMD` | Patched uftrace, instrumentation and debugging information; no root / tracefs | uftrace directory |
| Same-run user/kernel calls and lifecycle | `sudo "$(command -v fgcapture)" --mixed ... -- CMD` | User requirements plus root and idle dedicated tracefs | uftrace directory and adjacent restoration evidence |

`fgcapture`, `fguftrace` and `funcgraph --uftrace DIR` prefer the bundled recorder
and matching libraries. `--uftrace-bin PATH` is only an override. Run the user/mixed demos
from a FuncGraph checkout; installing a wheel does not create
`samples/demo_mixed.c` in the working directory.

## Quick start

This walkthrough is for user/mixed capture. First [install the recorder](#choose-a-package-and-capture-mode), then build
the demo from the checkout root. Choose [user-only capture](#user-only-capture)
to inspect application functions. Choose [mixed capture](#mixed-capture) only
if you need kernel calls from the same run. You don't need to do both.

### Build the demo and prepare input

```bash
case "$(uname -m)" in
    x86_64) instrumentation=-pg ;;
    aarch64|arm64) instrumentation=-fpatchable-function-entry=2 ;;
    *) printf 'This example covers x86_64 and ARM64 only\n' >&2; exit 1 ;;
esac
cc "$instrumentation" -g -O0 -fno-omit-frame-pointer -o demo_mixed samples/demo_mixed.c
printf 'FuncGraph demo\n' > demo-input.txt
```

The demo does not create its output file. Both routes run `: > demo-output.txt`
to create or truncate it so an earlier run can't leave trailing bytes. Use a
fresh `-o` directory name each time: neither the capture directory nor its
adjacent `.fgcapture` directory may already exist.
If the recording and source will move to another machine, see [how to record portable source paths](uftrace.md#make-source-paths-portable-before-recording).

### User-only capture

[Build the demo and prepare input](#build-the-demo-and-prepare-input) first.
Run as a regular user; this does not access tracefs. Run the commands in order
and stop if one fails:

```bash
: > demo-output.txt
fgcapture --user -o user.data -- ./demo_mixed demo-input.txt demo-output.txt
cmp demo-input.txt demo-output.txt
funcgraph --no-config --uftrace user.data --timeline --enable-fold --filter \
    --user-src "$PWD" --output user.html
```

If `cmp` prints nothing and exits with status 0, the file copy succeeded.
Open `user.html` in a browser and search **Timeline** for `dispatch_datagram`
to confirm a call was recorded. You can stop here without running mixed capture.

### Mixed capture

[Build the demo and prepare input](#build-the-demo-and-prepare-input) first.
Use only a dedicated test host with root access and idle tracefs, not a shared
or production host. Only the recording command needs `sudo`; check the output
and generate the report as a regular user:

```bash
: > demo-output.txt
sudo "$(command -v fgcapture)" --mixed -o mixed.data -- ./demo_mixed demo-input.txt demo-output.txt
cmp demo-input.txt demo-output.txt
funcgraph --no-config --uftrace mixed.data --timeline --enable-fold --filter \
    --user-src "$PWD" --output mixed.html
```

After a successful run, open `mixed.html`; the basic report does not need
`vmlinux`. If recording fails, read the terminal error and preserve any
`mixed.data` and `mixed.data.fgcapture/` left behind. Then [check the tracefs restoration result](#check-restoration-after-mixed-capture). If tracefs is busy,
do not clear another session's settings; see the [safety boundary](#safety-boundary).

Choose the source root from the **exported paths**, not automatically the source
file's parent. This case records `samples/demo_mixed.c`, so use `--user-src "$PWD"`
from the checkout root; `samples` would look for `samples/samples/demo_mixed.c`.
Even an absolute compiler input can be saved as a relative path by uftrace.
The existing `sample_mixed.jsonl` instead records `demo_mixed.c`, so its rebuild
still uses `--user-src samples`. Absolute recorded paths must lie within the
allowed source root; copying a tree does not rewrite them. Check the exported
`source.file` / call-site source paths.

## Case 1: user file copying and UDP calls

The demo combines file copying with a loopback UDP exchange:

```text
main → run_round → transfer_file → read_block / write_block
                 → exchange_loopback → send_frame → dispatch_datagram → sendto
                                     → receive_frame → recvfrom
```

If you completed [user-only capture](#user-only-capture), `user.html` is ready
to open. To save a portable text export:

```bash
fguftrace dump --fgraph --srcline -d user.data > user.jsonl
```

In Timeline, find `dispatch_datagram`. Its details should show the five named
parameters `fd`, `buffer`, `length`, `peer`, `peer_size`, with a
`send_frame+0x…/0x…` call site rather than the callee's entry. User names come
from available DWARF / recorded specifications, not kernel BTF. The two
`receive_frame` calls have distinct caller lines. The second nonblocking receive
is expected to return `-1` with `EAGAIN`; it is not failure of the whole demo.
Void, parameterless and unsupported ABI cases do not receive fabricated values.
Open source in Text or details and verify that user paths do not link to a kernel
repository.

## Case 2: same-run exec → user → kernel → exit

Compile and prepare input as above. On an idle dedicated VM, start with a small
kernel scope:

```bash
case "$(uname -m)" in
    x86_64) syscall_prefix=__x64_sys ;;
    aarch64|arm64) syscall_prefix=__arm64_sys ;;
    *) printf 'This example covers x86_64 / ARM64 only\n' >&2; exit 1 ;;
esac
: > demo-output.txt
sudo "$(command -v fgcapture)" --mixed --kernel-depth 4 \
    -g "${syscall_prefix}_sendto,${syscall_prefix}_recvfrom,do_execveat_common,do_exit" \
    -o mixed-example.data -- ./demo_mixed demo-input.txt demo-output.txt
cmp demo-input.txt demo-output.txt
```

This deliberately scopes kernel functions to network / exec / exit paths. File
copying still runs, but unselected kernel I/O calls are not invented. Check roots
against the target kernel's `available_filter_functions`; names can vary between
kernels. Omitting `-g` selects the architecture's syscall roots and depth 8, not
every kernel function.

Inspect structure without requiring a matching kernel image:

```bash
funcgraph --no-config --uftrace mixed-example.data --timeline --enable-fold --filter \
    --user-src "$PWD" --output mixed-example.html
fguftrace dump --fgraph --srcline -d mixed-example.data > mixed-example.jsonl
```

Check **Fit trace**, then **Tools → Exec / exit** for actual lifecycle events.
Without a capture environment, [try the same checks on an offline sample](examples.md#distinguish-lifecycle-events-from-function-duration).
Space boundaries appear on matched syscalls; **Call site** uses symbol + offset.
Scheduler events, wakeups and incomplete calls reflect the actual recording.
Do not expect the task's CPU start time to equal `main`, or missing endpoints
to be filled in.

For kernel parameter names / widths, return types and clickable source, configure
the two source trees separately. These are values for the verified QEMU image;
replace all three with the image, source and commit for the **kernel running
during recording**, not the report host's current kernel:

```bash
KERNEL_SRC=/vol_1t/Qemu/linux
VMLINUX="$KERNEL_SRC/x86_64/vmlinux"
KERNEL_REV=7475ea8b58616b33c04afb976cf0fbaad9dd63fb
funcgraph --no-config --uftrace mixed-example.data --timeline --enable-fold --filter --fast \
    --user-src "$PWD" --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" \
    --source-rev "$KERNEL_REV" --source-browser github --source-browser-rev "$KERNEL_REV" \
    --func-links --highlight-code --output mixed-source.html
```

User source still uses `--user-src`; kernel web links do not use `master` or
`latest`. `--fast` uses pyelftools from `[all]`, avoiding repeated shell address
resolution for large call-site lists. Matching BTF corrects kernel types for recorded parameters, not missing
bytes. See [real capture acceptance](capture-validation.md) for observed results
and restoration checks, and [pigz + zlib](pigz.md) for a business/dependency case.

## Case 3: kernel-only recording without rebuilding an application

Activate the virtual environment where FuncGraph is installed and run this in Bash from a writable local directory. You don't need a checkout, uftrace, or `vmlinux`. Use a dedicated Linux test machine with idle top-level tracefs. The capture and the `dd` workload after `--` run as root; report generation does not.

```bash
(
  set -e
  capture=$(command -v fgcapture)
  work=$(mktemp -d "$PWD/funcgraph-kernel.XXXXXX")
  printf 'Capture directory: %s\n' "$work"
  printf 'FuncGraph demo\n' > "$work/input.txt"
  sudo "$capture" --kernel --sched -g vfs_read -o "$work/kernel.txt" \
      -- dd if="$work/input.txt" of=/dev/null bs=4096 count=1
  funcgraph --no-config --timeline --enable-fold --filter --report-mode single \
      --output "$work/kernel.html" "$work/kernel.txt"
  printf 'Report: %s\n' "$work/kernel.html"
)
```

1. Check for `fgcapture: command exited with 0` and look for empty-trace or lost-event warnings. An HTML file alone does not prove that the workload succeeded or that the trace is complete.
2. Open `kernel.html` from the last `Report:` line. In **Timeline → Find function**, search for `^vfs_read$` and select a match to check that the task is `dd`. In **Text**, look for the matching `vfs_read(` record. This does not capture `dd` user calls, and scheduler events are not necessarily limited to `dd`.
3. If capture is refused, `vfs_read` is not traceable, or there is no match, keep the files under `Capture directory:` and [check the terminal output and raw recording](#check-what-was-saved-after-a-capture-error). If you can't record on this machine, [replay a sample offline](examples.md#offline-replay).

Keep `kernel.txt` to regenerate the report on another machine. It is ftrace text, not a KernelShark `.dat` or an uftrace directory for `--uftrace`.

To resolve types and source, use the matching image and source tree; see the [source and type options](guide.en.md#check-source-and-types).

## Trace threads in a running process

On the capture host, set `PID` to the process ID and list its threads. If the
program runs in a container, use the PID visible on the capture host, not the
PID inside the container:

```bash
ps -L -p "$PID" -o pid,tid,comm
```

In `fgcapture --kernel` text mode, `-p` takes values from the **TID column**.
Passing just the process PID normally selects only its main thread. For a worker
with TID `23456`, use `-p 23456`. Or run this Bash recipe for a short capture of all
currently listed threads. It stops if the lookup fails or returns no threads,
rather than starting an unfiltered capture.

```bash
(
    set -o pipefail
    : "${PID:?Set PID to the process ID on the capture host}"
    if ! TIDS=$(
        ps -L -p "$PID" -o tid= | awk 'NF { printf "%s%s", sep, $1; sep="," }'
    ) || [ -z "$TIDS" ]; then
        printf 'Cannot list threads for PID %s\n' "$PID" >&2
        exit 1
    fi
    sudo "$(command -v fgcapture)" --kernel -p "$TIDS" -d 0.3 -o workers.txt
)
```

This is a pre-capture snapshot, not a way to include threads created later.
`-p` filters function calls, not scheduler events or events added with `-e`.
Omitting `--sched` leaves the default scheduling event set off. Convert the result:

```bash
funcgraph --no-config workers.txt --timeline --output workers.html
```

In **Timeline → Tools → Tasks → Find**, enter the TID and check the matching PID
and call count. If the thread is missing, check that it ran a traceable kernel
function during the capture window, then check for event loss.

## Record functions and extra events together

Repeat `-e / --event SYSTEM:EVENT` to add kernel tracepoints. A system name or
quoted `* / ?` wildcard selects multiple events. For example, record all traceable
kernel functions of selected vCPU threads together with scheduling and KVM events:

```bash
sudo "$(command -v fgcapture)" --kernel --sched -p "${VCPU_TIDS:?Set VCPU_TIDS to the host vCPU TIDs}" \
    -e 'kvm:*' -d 0.3 -b 32768 -o host-kvm.txt &&
funcgraph --no-config host-kvm.txt --timeline --enable-fold --filter --output host-kvm.html
```

Use the [thread list](#trace-threads-in-a-running-process) to identify the Host
vCPU workers and set `VCPU_TIDS` to their comma-separated TIDs. Omitting `-g / -n`
does not filter by function name, but cannot record untraceable/inlined functions
or QEMU user functions. Check kernel depth limits and loss counts. `-p` only
limits function tracing: **scheduler and extra events are not automatically PID
filtered**. Start with a short window because Host-wide events can be numerous.
Events and functions use the same tracefs buffer clock; the report header records
the actual clock.

Use `-e kvm:kvm_entry -e kvm:kvm_exit` for individual events. Overlapping selectors
are deduplicated. Invalid or unmatched selectors fail before capture rather than
silently dropping evidence. Selected events' old filters are temporarily cleared;
their enable/filter settings are restored on success, failure or interruption.
Kernel `--keep` still deliberately retains configuration.

Mixed mode also accepts `-e`, for example `--mixed -e kvm:kvm_entry`. This does not
change its default syscall roots or eight-level kernel depth; explicitly choose
`-g '.*'` and an appropriate `--kernel-depth` when needed. `--no-sched` disables the
default scheduler bundle, not explicit `-e sched:sched_switch` requests. User-only
mode rejects kernel events. Extra events remain in Text; Timeline interprets only
supported event types, never fabricating calls from arbitrary tracepoints.

The Text toolbar's **Events: shown / hidden** button is presentation-only: it keeps
calls, loss warnings and original line numbers, without changing the filter,
Timeline or exported evidence. The preference persists. Explicit navigation from
Timeline to a hidden event restores event visibility so the original evidence
remains reachable. Single-file, sidecar and experimental Windowed Text agree.
The button supports Enter and Space. In full Text, switching events updates only
event rows; unrelated open source panels and pending source work stay untouched.

## Defaults and controls

- Kernel-only mode forwards the existing duration/PID/graph/calibration options
  to `fgcapture.sh`. Enable `funcgraph-args` by default whenever the kernel
  provides it, just like retval and retaddr. There is no argument-formatting
  speed probe, automatic disabling of other options or mandatory function/PID
  scope. Unsupported options are reported and skipped. `--args` remains an
  explicit enable; `--no-args` disables only arguments. Actual output fields
  still depend on the kernel. Previous tracefs settings are restored on exit.
- User recording selects automatic arguments/returns, DWARF source positions,
  call-site events and the `mono` clock. ARM64 adds `-P .` automatically; build
  the program and relevant libraries with instrumentation and debugging data.
- Mixed mode includes kernel activity outside user frames, available graph
  args/retval/retaddr, scheduler tracepoints, and real process exec/exit events.
  The default scope is architecture syscall roots, **8 kernel levels** and
  16 MiB per CPU, not every kernel function. This covers the recorded process
  timeline without claiming an unlimited call tree. Exec means image installation;
  exit is an exiting thread, not its final reclamation.
- Duplicate perf scheduling is off by default. User mode `--sched` enables that
  perf source. Mixed mode `--no-sched` omits the three scheduler tracepoints but
  keeps exec/exit, unlike the raw upstream option with the same spelling.

| Option | User/mixed behavior |
| --- | --- |
| `-o DIR` | New recording directory; existing output is never replaced |
| `--no-args` | Disable automatic user arguments/returns and mixed kernel args; retain kernel retval/retaddr |
| `-A SPEC`, `-R SPEC` | Additional native argument/return specifications for unsupported automatic ABI cases |
| `-g FUNC[,FUNC]` | Replace default kernel graph roots; `-g '.*'` deliberately selects all functions |
| `-n FUNC[,FUNC]` | Exclude kernel graphs |
| `--kernel-depth N` | Kernel depth limit, default 8; increase deliberately |
| `-b KB` | Per-CPU kernel buffer, default 16384 KiB |
| `-e SYSTEM:EVENT` | Repeatable extra kernel events; system names/quoted wildcards supported in kernel/mixed mode |
| `--uftrace-bin PATH` | Optional recorder override |

## Safety boundary

Mixed mode requires root and idle tracefs with no enabled events or PID/function
filters. It refuses active sessions, holds the same lock as the kernel-only
script, and snapshots tracer, clock, options, filters, events, depth, CPU mask
and per-CPU buffer sizes. Completion, recording failures and SIGINT/SIGTERM stop
the owned process group before restoring and checking every saved setting.
Restore failures return nonzero and retain diagnostics.

`mixed.data.fgcapture/` retains `command.json`, `tracefs-before.json`,
`tracefs-after.json`, and `tracefs-restore.json`; partial captures are preserved.
SIGKILL, power loss, kernel crashes, external tracers bypassing the lock, and
already consumed trace-buffer contents cannot be recovered by this wrapper.
Large/deep captures can still lose records. Check report loss/incompleteness
warnings; exporter `complete:true` is not proof of a lossless capture.

The expert `fguftrace record ...` interface remains unchanged and does not
automatically acquire this wrapper's state protection. See the
[uftrace guide](uftrace.md) for the complete export/visualization contract.

## Preserve, share and troubleshoot

### Record with a capture log

This version of the [README quick start](../README.md#quick-start) saves the recorder's output as well as the trace. Run it in Bash on an idle Linux test machine after activating your virtual environment. The workload after `--` runs as root.

```bash
(
  set -eo pipefail
  if ! recorder=$(command -v fgcapture) || ! command -v fgreport >/dev/null; then
    printf '%s\n' 'fgcapture or fgreport not found. Install FuncGraph and activate its virtual environment.' >&2
    exit 127
  fi
  work=$(mktemp -d "$PWD/funcgraph-capture.XXXXXX")
  printf 'Capture directory: %s\n' "$work"
  sudo "$recorder" -o "$work/kernel.txt" -- cat /etc/hostname 2>&1 | tee "$work/capture.log"
  FG_CONFIG=/dev/null fgreport -P --report-mode single -o "$work/kernel.html" "$work/kernel.txt" -- --no-config
  printf 'Report: %s\n' "$work/kernel.html"
)
```

Even if a report was generated, check `capture.log` for a nonzero workload exit or lost-event warnings. If only conversion failed, keep `kernel.txt` and retry that step.

The `.data` suffix is only a naming convention: both `capture` and `mixed.data`
are valid. Select input handling by recording mode, not just the extension.

| Artifact | What to keep / how to open |
| --- | --- |
| Binary `.dat` from `--raw` | Keep the complete container, checksum, and intended buffer name if known. See [verify a binary recording and find its buffer](examples.md#verify-a-binary-recording-and-find-its-buffer). |
| `*.data/` | Keep the entire directory, not just a `*.dat`: symbols, maps, kernel formats and clock / argument metadata matter |
| `*.data.fgcapture/` | Keep beside the recording for the actual command and tracefs restoration readback |
| `*.jsonl` | Standalone import without uftrace; embedding source still needs matching source trees |
| Kernel BTF (optional) | To interpret recorded arguments or returns from built-in functions, [send BTF with the recording](examples.md#transfer-kernel-types-without-a-debug-image) instead of a debug image |
| Single `*.html` | Offline and directly shareable; embedded snippets need no original source tree |
| Sidecar directory | Copy the whole directory and use `fgview DIR --open` over HTTP, not just `index.html` |

For a large report, replace its output option with
`--report-mode sidecar --output report-dir`. To omit Text but retain source, add
`--no-text-view --keep-source`. Neither restricts analysis to visible rows;
sidecar is not a complete Text DOM memory bound. See the [viewer guide](viewer.md).

- Missing user functions: rebuild the application and relevant libraries with
  instrumentation and `-g`. Instrumenting an application does not instrument the
  system libc. Use expert `fguftrace` for additional library selection; the
  simplified wrapper does not forward arbitrary native `-P/-F/-T` flags.
- Missing parameter names / call sites: inspect the original JSONL for recorded
  data and specifications. User DWARF and kernel BTF are separate; a viewer update
  cannot recreate previously lost addresses, arguments or mapping paths.
- Recorder not found: check that the installed wheel is native and matches the
  architecture, not `py3-none-any`. An invalid override or incomplete bundle is an
  error, not a silent fallback to a different version.
- Captures retain actual addresses, arguments and paths. Check suitability before
  publishing JSONL/HTML; the tool does not automatically redact them. Diagnostic
  instrumentation and recording change timings; these cases are not benchmarks.

### Check what was saved after a capture error

Keep the terminal log and original output path. **Check the workload status, the capture command's exit status, and the output separately.** An exit status or the existence of a file alone does not tell you what this run recorded.

| Terminal message or situation | What to keep and do next |
| --- | --- |
| `--kernel`: `command exited with N`, followed by `… lines -> …` | `N` is the workload status. Text capture can return `0` after writing the trace even when `N` is nonzero. Keep the text and log and generate a report as a regular user; don't take the capture status as proof that the workload succeeded. |
| `--kernel`: `cannot write …` | The output is not confirmed complete. Text capture writes directly to the `-o` path: it may have truncated an older file or written only part of the new one. Check the path, permissions, and free space, then retry with a fresh path. |
| `--raw`: `workload exited with status …; trace saved` | The `.dat` was saved. The workload failed, but you can still [check the saved recording](#check-or-retry-a-raw-capture). Even with `--open-kernelshark`, a nonzero exit skips automatic launch. |
| `--raw`: `interrupted; raw output was not published`, an extract error, or `refusing to overwrite an existing capture` | No new `.dat` was published at the requested path. Raw capture does not overwrite existing output. Keep the old recording; check the first error and use a fresh path if you need to retry. |
| `--open-kernelshark`: `KernelShark is not ready; capture did not start` | The check failed before recording. [Fix the launcher](../integrations/kernelshark/README.md#bundled-kernelshark-is-unavailable) or omit `--open-kernelshark` to record without opening a window. If the error instead says `recording retained at`, use the saved file and troubleshoot the viewer separately. |
| `--user` or `--mixed` fails or prints `interrupted; partial recording retained` | [Check whether there is a recoverable recording](#recover-what-remains-after-a-uftrace-interruption). Keep the recording and `<output>.fgcapture/` diagnostics if present. In mixed mode, also [check tracefs restoration](#check-restoration-after-mixed-capture) before considering a retry. |

#### Recover what remains after a uftrace interruption

`partial recording retained` does not verify that a recording directory was created or that it can be read. Check the directory you passed to `-o` (default: `user.data` or `mixed.data`) **separately** from `<output>.fgcapture/`. If only the latter exists, keep it and the terminal log: `command.json` records the intended command, not the trace, and there is nothing at the requested output path to import.

If the recording directory exists, try opening it without touching tracefs or running the workload again. Use a regular user with read access and [FuncGraph's patched uftrace](uftrace.md#install-and-select-the-recorder). Run this from the capture directory's parent or replace `mixed.data` with the actual path (not the `.fgcapture` directory):

```bash
(
  set -eu
  recording="mixed.data"
  if [ ! -d "$recording" ]; then
    printf 'Recording directory not found: %s\n' "$recording" >&2
    exit 1
  fi
  work=$(mktemp -d "${TMPDIR:-/tmp}/fg-uftrace-recovery.XXXXXX")
  funcgraph --no-config --timeline --text-view --uftrace "$recording" --output "$work/recovered.html"
  printf 'Recovered report: %s\n' "$work/recovered.html"
)
```

- **A report opens:** Check that the task and operation you need are present in **Timeline** and **Text**. A readable report does not mean the recording is complete. If capture printed `did not save kernel data`, don't use it as evidence of a complete mixed capture, even if the user calls are readable.
- **Import fails:** Keep the original directory intact and [check the export error](uftrace.md#if-import-fails). If the supplied exporter works on a known-good recording but rejects this one, keep the diagnostic files and error output. Don't try to make the capture import by moving in files from another run.

#### Check or retry a raw capture

If the log says `trace saved` or `recording retained at`, **open that `.dat` first**. As a regular user, open it in KernelShark or [generate an unfiltered diagnostic report](raw-input.md#check-what-a-converted-buffer-contains). Look for actual event rows for the task and time range you need, not just a successful open. A scheduling-only trace can show `sched_switch` rows and no function slices.

If no recording was saved, fix the first error before retrying. On the recording machine, use a fresh directory for both the trace and the log. This short scheduling check needs `trace-cmd` and tracefs access, but no GUI or decoder. For a real retry, replace `sleep 2` with the original workload and keep any capture options you need before `--`. Only capture (including that workload) runs under `sudo`.

```bash
(
  set -e
  work=$(mktemp -d "${TMPDIR:-/tmp}/fg-raw-retry.XXXXXX")
  trace="$work/retry.dat"
  if sudo "$(command -v fgcapture)" --raw -o "$trace" -- sleep 2 >"$work/capture.log" 2>&1; then
    status=0
  else
    status=$?
  fi
  printf 'Capture exit status: %s\nLog: %s\n' "$status" "$work/capture.log"
  cat -- "$work/capture.log"
  if [ -f "$trace" ]; then
    printf 'Saved recording: %s\n' "$trace"
  else
    printf 'No recording published at: %s\n' "$trace"
  fi
  exit "$status"
)
```

The snippet preserves the capture exit status. If it prints `Saved recording:` even with a nonzero status, inspect that file. If it prints `No recording published at:`, keep `capture.log`; don't substitute an older recording or pass the missing path to the viewer.

#### Text capture returns 0 even though the workload failed

On a test machine where you're allowed to use tracefs, try a workload that immediately exits `7`. Each run uses a new directory so it can't overwrite an earlier trace. There is no pipeline, so the status shown is from the capture command:

```bash
(
  set -e
  work=$(mktemp -d "${TMPDIR:-/tmp}/fg-capture-status.XXXXXX")
  if sudo "$(command -v fgcapture)" --kernel --no-args -o "$work/kernel.txt" -- sh -c 'exit 7' \
      >"$work/capture.log" 2>&1; then
    status=0
  else
    status=$?
  fi
  printf 'Capture exit status: %s\nOutput directory: %s\n' "$status" "$work"
  cat -- "$work/capture.log"
)
```

If the text is written successfully, the script prints `Capture exit status: 0`, but `command exited with 7` in the log shows that the workload failed. This exercise doesn't guarantee that the calls you need were captured. For `the trace is empty`, check the workload and capture scope. For `events were lost`, keep the recording and [check the log and trace separately](#capture-warns-about-loss-but-the-report-does-not). Either warning can occur with exit status `0`.

### Capture warns about loss but the report does not

For `fgcapture --kernel` **text** recordings, the capture warning and the report's **Notes** use different evidence. On the analysis machine, replace the example paths with the saved log (including stderr) and original text from the **same run**. Run the two read-only checks separately; no root or live tracefs is needed:

```bash
grep -nF -- 'fgcapture: WARNING: events were lost' 'capture.log'
grep -nE -- '^[[:space:]]*CPU:[0-9]+ \[LOST ([0-9]+|\?) EVENTS\]' 'trace.txt'
```

| Result | What to do |
| --- | --- |
| The log says `LOST markers: 0, ring buffer overruns: …` with a positive overrun count | Keep the log alongside the trace. `fgcapture` read a nonzero total from the per-CPU buffer stats, but there may be no loss row for the report to show. The total does not locate a time, task, or missing call. Don't use the absence of a Notes warning to clear this recording for an exact count or timing comparison. |
| The trace has `CPU:… [LOST … EVENTS]` rows | Use the CPU and neighboring rows to inspect the relevant interval. **Notes** counts marker rows, not lost events. A marker doesn't identify the missing records; `?` means the number is unknown. Check the actual entry, return, or scheduling endpoints you need. |
| Neither check prints a match | Exit status `1` means no match; a read error or missing file is not that result. Even when both files are readable, no warning does not prove complete coverage. If a call is incomplete, [check its recorded boundaries](examples.md#check-a-call-with-no-recorded-exit). |

If you need measurements that this capture cannot support, keep the original and make a short retry that still covers the **whole operation**. Narrow the function scope with `-g` or request fewer extra events with `-e`; `-p` limits function tracing, **not** scheduler or extra event volume. Increase `-b KB` (per CPU) if you need more buffer space, then check the new capture log and the target calls or events again. For a binary `.dat`, use the [raw recording loss check](raw-input.md#distinguish-file-damage-from-capture-loss) instead of running `grep` on binary data.

### Diagnose a tracefs capture refusal

Run the check on the **machine that will record**, not where you open the report. It reads tracefs controls without starting or stopping tracing. If the error reports another path, use that path; older setups may expose the files under `/sys/kernel/debug/tracing`.

```bash
tracefs=/sys/kernel/tracing
for setting in current_tracer available_tracers tracing_on; do
    printf '%s: ' "$setting"
    sudo cat -- "$tracefs/$setting"
done
```

| Symptom or result | What to check next |
| --- | --- |
| `tracefs not found`, `tracefs is unavailable`, or the reads fail | Check whether tracefs is visible and writable in the capture environment. On Linux systems with `findmnt`, `findmnt -t tracefs -o TARGET,OPTIONS` lists visible tracefs mounts and their options. A readable mount can still be read-only. In a restricted container, use the authorized Linux host instead of assuming `sudo` inside the container exposes tracefs. |
| `function_graph tracer not available` or `function_graph` is absent from `available_tracers` | The current kernel environment does not expose function-graph tracing there. Use a kernel that exposes the tracer for call trees. For scheduling events alone, try [raw capture without `--function-graph`](raw-input.md#capture-a-new-recording) if instances and the required scheduling events are available. |
| `tracing is active` or `another fgcapture session owns tracefs` | `tracing_on: 1` means recording to the buffer is enabled; it does not identify a session owner. `current_tracer: nop` does not prove that no events are enabled. Ask the owner to finish, or use an idle test host. Do not write to `tracing_on` or remove the lock file to bypass the check. |
| Mixed capture still refuses with `tracing_on: 0` | [Check events, filters, and clocks](#mixed-capture-refuses-after-tracing-is-off). |
| `function graph requires per-instance …` in `--raw` | The check above shows the top-level controls, not the instance's. A top-level `function_graph` entry is not enough: raw function-graph capture requires `set_graph_function` and `max_graph_depth` in its own instance. See the [raw recording alternatives](raw-input.md#capture-a-new-recording); the wrapper does not switch to the top-level buffer. |

#### Mixed capture refuses after tracing is off

Even with `tracing_on` set to `0`, the top-level buffer can retain another session's settings. Run these read-only checks on the capture machine, using the same tracefs path:

```bash
tracefs=/sys/kernel/tracing
for setting in set_event events/enable set_ftrace_pid set_event_pid \
    set_graph_function set_graph_notrace set_ftrace_filter set_ftrace_notrace trace_clock; do
    printf '\n[%s]\n' "$setting"
    sudo cat -- "$tracefs/$setting" || continue
done
```

| `fgcapture --mixed` error | How to read the result |
| --- | --- |
| `tracing/events are active` or `trace events are enabled` | `set_event` lists enabled events, and the aggregate `events/enable` must read `0`. `X` means some events are still enabled. |
| `mixed capture requires idle tracefs with empty PID/function filters` | Look for PIDs in `set_*_pid` and functions or rules in `set_graph_*`, `set_ftrace_filter`, and `set_ftrace_notrace`. The mixed-capture check treats blank output, `no pid`, and status lines starting with `#` as empty settings, not applied filters. |
| `tracefs mono clock is unavailable` | In `trace_clock`, brackets mark the current clock. Mixed capture needs `mono` in the list of available clocks, not necessarily selected now. Use a capture environment that offers it rather than treating separately clocked data as aligned. |

A missing or unreadable file prints an error, and the loop checks the remaining files. An unreadable setting is not an empty one. These reads show a point-in-time state and do not lock tracefs. Do not clear another session's filters or delete the lock file.

### Check restoration after mixed capture

After the capture process has exited, run this from the directory that holds the recording. Replace `mixed.data` with the actual name passed to `-o`. The command only reads saved JSON, not tracefs, so it also works on the analysis machine if the file is readable there.

```bash
python3 -m json.tool "mixed.data.fgcapture/tracefs-restore.json"
```

| What you see | Next step |
| --- | --- |
| Empty `errors: []` and `differences: {}` | The saved settings passed the restoration readback check. If capture still failed, look at the terminal error from recording or validation; restored settings do not mean the capture succeeded. |
| Nonempty `errors` or `differences` | `errors` lists write or readback failures. `differences` gives `[value before capture, value read after restoration]` for each mismatch. For example, `"max_graph_depth": ["7", "3"]` means the readback was `3`, not the original `7`; a second value of `null` means no readback value, not an empty setting. Keep the evidence and terminal log, and ask the capture host's session owner or administrator to check. Don't immediately retry or switch the tracer to `nop`. |
| Missing or unreadable file | Restoration is unconfirmed. The capture may have been refused before configuration, or it may have stopped before it could finish writing the log. Start with the first relevant terminal error. |

`tracefs-before.json` captures the settings after the idle checks, before configuration. `tracefs-after.json` is the readback **after the restore attempt**, not the settings used during recording. If present, `command.json` shows the command the wrapper prepared to run, not whether it finished. None of these files proves that trace-buffer contents were recovered or that all events were captured; they do not describe the host's current state.

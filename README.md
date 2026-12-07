# FuncGraph

**Follow Linux execution from application functions into the kernel.**

Turn Linux ftrace and uftrace recordings into interactive HTML you can open offline. Follow call trees to find slow calls, inspect recorded arguments and returns, and jump to source.

[English](README.md) · [简体中文](README.cn.md) ·
[User guide](docs/guide.en.md) ·
[CLI options](docs/cli.md) ·
[Releases](https://github.com/pengdonglin137/FuncGraph/releases)

[![CI](https://github.com/pengdonglin137/FuncGraph/actions/workflows/ci.yml/badge.svg)](https://github.com/pengdonglin137/FuncGraph/actions/workflows/ci.yml)

**Choose a starting point:**

- **Record your first trace:** [Install](#install), then follow the [quick start](#quick-start) to capture, generate a report, and inspect a call.
- **Already have a file:** [Open a report or generate one from a trace](#already-have-a-trace-generate-a-report-directly).
- **Just want to see it:** [Follow one UDP send](docs/examples.md#follow-a-udp-send-from-user-to-kernel) from its arguments to the original trace, or [open the mixed report directly](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html). No installation needed.
- **Prefer a desktop viewer:** [Try the KernelShark preview](#try-the-kernelshark-desktop-preview) on Linux x86_64, with a bundled recording or your own `trace.dat`.
- **Something isn't working:** [Start with the error or symptom](#troubleshoot-by-error-or-symptom) without reading the full guide.

[![Mixed user/kernel Timeline with recorded arguments and source](sample_mixed.png)](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html)

## Install

For the command-line tools, use Python **3.8+**. Download a wheel from [GitHub Releases](https://github.com/pengdonglin137/FuncGraph/releases/latest), not PyPI. Pick one for your task:

- **Read ftrace text or exported FuncGraph JSONL, or capture kernel calls:** Use `py3-none-any.whl`. Capturing kernel calls also needs Linux tracefs and root on the target; opening a report does not.
- **Capture user or mixed calls, or open an uftrace recording directory:** Run `uname -sm` on the machine that will run uftrace. Confirm it runs Linux, then choose `linux_x86_64.whl` or `linux_aarch64.whl` for its architecture. Both bundle patched uftrace; you don't need it to read exported JSONL.
- **Convert a trace-cmd `.dat` to HTML:** No desktop is required. Use a [compatible bundled decoder](docs/raw-input.md#optional-dependencies) or the universal wheel with local trace libraries. If Ubuntu 22.04 reports `GLIBC_… not found`, follow the [local conversion steps](docs/raw-input.md#convert-to-html-on-ubuntu-2204-without-the-desktop).

**Want KernelShark?** Starting with v0.9.15, the published Linux x86_64 wheel bundles the desktop app and Qt. After installation, run `fgreport kernelshark trace.dat`. Or skip the wheel and use the [standalone desktop archive](#try-the-kernelshark-desktop-preview). The universal and ARM64 wheels do not include the desktop; [check the contents](integrations/kernelshark/README.md#check-which-wheel-you-have--核对-wheel-内容) of older or locally built wheels.

From the download directory, install from Bash into a virtual environment without `sudo`. Replace `<version>` with the version in the downloaded filename, or use the full filename of your platform wheel. If `$HOME` contains spaces, set `venv` to a writable absolute path without spaces so `fgreport` can start directly:

```bash
venv="$HOME/.venvs/funcgraph"
python3 -m venv "$venv" &&
  "$venv/bin/python" -m pip install './funcgraph-<version>-py3-none-any.whl' &&
  "$venv/bin/fgreport" --help &&
  source "$venv/bin/activate" &&
  command -v fgreport
```

If `venv` reports that `ensurepip` is missing, install `python3-venv` on Ubuntu/Debian and retry. If pip reports `externally-managed-environment`, check whether you're using the system Python; don't bypass it with `sudo pip` or `--break-system-packages`. Activate the environment again in a new terminal. If `command -v fgreport` doesn't show `$HOME/.venvs/funcgraph/bin/fgreport`, [check which command is running](docs/guide.en.md#check-which-command-is-running) before proceeding.

Add `[all]` after the wheel filename inside the quotes for fast symbol lookup and source highlighting. This installs only optional Python dependencies, not the `.dat` decoder libraries or KernelShark. See [package selection and requirements](docs/capture.md#choose-a-package-and-capture-mode) for platform libraries and recorder overrides.

No network on the analysis machine? [Verify and install the wheel offline](docs/guide.en.md#install-a-wheel-on-an-offline-analysis-machine).

**Try the installed wheel without recording anything.** Activate the virtual environment, then run this in Bash. No checkout is needed. It copies [the raw `sample_io.txt` file](https://raw.githubusercontent.com/pengdonglin137/FuncGraph/master/samples/sample_io.txt) if it is already in your current directory, or downloads it with `curl` otherwise. Each run keeps the sample and report in a new directory without replacing older files:

```bash
(
  set -e
  work=$(mktemp -d "$PWD/funcgraph-sample.XXXXXX")
  if [ -f sample_io.txt ]; then
    cp -- sample_io.txt "$work/sample_io.txt"
  else
    curl -fL -o "$work/sample_io.txt" https://raw.githubusercontent.com/pengdonglin137/FuncGraph/master/samples/sample_io.txt
  fi
  cd -- "$work"
  if ! grep -Fxq '# tracer: function_graph' sample_io.txt; then
    printf '%s\n' 'Expected the raw function_graph sample, not a web page.' >&2
    exit 1
  fi
  funcgraph --no-config --timeline --filter --report-mode single --output sample-report.html sample_io.txt
  printf 'Report: %s\n' "$work/sample-report.html"
)
```

Only after the command succeeds, open the file named on the final `Report:` line. In **Timeline → Find function**, enter `^__x64_sys_sendto$` and press Enter: you should find one matching call. No kernel image, capture permissions, or local FuncGraph configuration is needed. If the check rejects the sample, download it again from the raw link, not the GitHub file preview page.

### Try the KernelShark desktop preview

Run `uname -sm` on the machine that will **open** the trace, not where you recorded it. If it says `Linux x86_64`, [download the standalone desktop archive](https://github.com/pengdonglin137/FuncGraph/releases/latest/download/FuncGraph-Desktop-Preview-linux-x86_64.tar.gz) (`FuncGraph-Desktop-Preview-linux-x86_64.tar.gz`). The demo needs no wheel, checkout, compiler, or recording permissions. For checksums and other versions, use [GitHub Releases](https://github.com/pengdonglin137/FuncGraph/releases) and [verify the selected download](integrations/kernelshark/preview-guide.en.md#verify-the-desktop-download).

**Starting with v0.9.15, the desktop archive targets Ubuntu 22.04/24.04 x86_64 and includes Qt, KernelShark, and a trace decoder.** Opening the app still needs Python 3 and an OpenGL-capable X11/XWayland environment. Earlier archives use the same filename but have different requirements; [check whether your archive bundles Qt](integrations/kernelshark/preview-guide.en.md#check-whether-your-archive-bundles-qt). If the app cannot run on your machine, [use a browser report](#already-have-a-trace-generate-a-report-directly).

Run this in the download directory. When upgrading or retrying, set `install_dir` to a directory name that doesn't exist yet so you don't overwrite an extracted version:

```bash
install_dir=desktop-preview
mkdir -- "$install_dir" &&
  tar -xzf FuncGraph-Desktop-Preview-linux-x86_64.tar.gz -C "$install_dir" &&
  cd -- "$install_dir/FuncGraph-Desktop-Preview" &&
  ./start
```

From that same directory, run `./start --no-preset -- "/path/to/trace.dat"` to open your own trace-cmd recording. If you only want the bundled demo, `离线交互报告.html` in the archive opens in a browser without the desktop runtime. For Events, inline source, or launch errors, see the [desktop quick-start guide](integrations/kernelshark/preview-guide.en.md). To build locally, see the [build instructions](integrations/kernelshark/README.md#build-the-bundled-ui--构建仓库自带的界面).

**Seeing `Bundled KernelShark is unavailable`?** The launcher stopped before reading your recording. If you have the standalone archive, run its `./start`; no wheel reinstall is needed. An `x86_64` wheel is not necessarily a desktop wheel. [Check which launcher and package you're using](integrations/kernelshark/README.md#bundled-kernelshark-is-unavailable).

**Already built KernelShark from source?** You don't need the archive. From the FuncGraph checkout root, run `./fgreport kernelshark /path/to/trace.dat`. Keep the `./`: the `fgreport` on `PATH` does not use the current checkout automatically.

With the text reader in the current source build, you can also run `./fgreport kernelshark /path/to/ftrace.txt`. See [supported text formats and limits](integrations/kernelshark/README.md#open-ftrace-text--打开-ftrace-文本).

## Quick start

### Recommended workflow: capture, generate, analyze

**1. Capture and generate:** On a Linux target with root access and idle tracefs (`tracing_on=0`), activate your virtual environment and run this in Bash. Only capture uses `sudo`. Each run uses a fresh directory, so it won't overwrite an earlier recording. Kernel capture is the default; no `--kernel` flag is needed.

```bash
(
  set -eo pipefail
  if ! recorder=$(command -v fgcapture) || ! command -v funcgraph >/dev/null; then
    printf '%s\n' 'fgcapture or funcgraph not found. Install FuncGraph and activate its virtual environment.' >&2
    exit 127
  fi
  work=$(mktemp -d "$PWD/funcgraph-capture.XXXXXX")
  printf 'Capture directory: %s\n' "$work"
  sudo "$recorder" -o "$work/kernel.txt" -- cat /etc/hostname 2>&1 | tee "$work/capture.log"
  funcgraph --no-config --timeline --enable-fold --filter --output "$work/kernel.html" "$work/kernel.txt"
  printf 'Report: %s\n' "$work/kernel.html"
)
```

To investigate your own program, replace the command after `--` with the workload that reproduces the issue.
[Choose `--user` or `--mixed`](#capture-user-and-kernel-calls) only when you need user-space calls.
If the recorder reports active tracing, don't stop another session; use an idle test environment or [replay a sample](#replay-the-included-samples).

**2. Check and open:** The final `Report:` line is printed only if the preceding commands succeed. Open that file in a browser. On a headless target, copy `kernel.html` to a machine with a browser. You don't need `vmlinux` or a preset to view call structure; for source navigation, [use a kernel preset](#optional-save-a-kernel-preset) with the same `kernel.txt` without recording again.

If the example reports a missing command, [check the installation](#install) and activate the virtual environment before retrying. If it prints `Capture directory:` but no `Report:`, look for `capture.log` in that directory. If the recording was saved and only conversion failed, keep `kernel.txt` and retry only conversion. Even if a report was generated, check the log for `command exited with N` and loss warnings. [A successful capture command doesn't establish workload success or rule out lost events](docs/capture.md#check-what-was-saved-after-a-capture-error).

**3. Analyze:** Select a call in Timeline and follow its trace-line link into Text for context. Try the report's filters before narrowing the report or recording again. Keep the raw trace and log so you can check the result later.

You normally need just two commands: `fgcapture` records raw data; `fgreport` uses the underlying `funcgraph` converter to generate the report. Reuse an existing trace without recording again, or open an existing HTML directly in your browser.

### Already have a trace? Generate a report directly

Skip capture. First check whether you have a **report** or a **recording**:

- **A self-contained HTML report:** Open it in your browser without installing FuncGraph. If you only received one HTML file and it says **Sidecar data needs HTTP**, ask for the complete report directory. Opening the file with `fgview` cannot supply the missing data.
- **A report directory containing `index.html`:** Keep the entire directory and run `fgview capture.report --open`. Replace `capture.report` with the actual directory, not `index.html`. If you're unsure whether it works offline, [check the HTML entry point](docs/viewer.md#identify-the-format-without-the-generation-log).
- **A sidecar archive from a colleague:** [Verify and extract the trusted archive](docs/examples.md#share-and-reopen-a-sidecar), then pass the directory that directly contains `index.html` to `fgview`, not the archive itself.

For a **recording**, identify the tool that produced it. If you don't know, [check the file header](#identify-an-unfamiliar-recording) rather than guessing from `.dat` or `.jsonl`. With FuncGraph installed, run the matching command on the analysis machine as a regular user:

| Recording you have | Generate `trace.html` | Additional requirement |
| --- | --- | --- |
| ftrace `function_graph` text | `funcgraph --no-config --timeline --filter --output trace.html "trace.txt"` | None for viewing calls. You can also use [compressed files and pipes](docs/guide.en.md#compressed-files-and-pipes) or [merge split files from one recording](docs/examples.md#merge-files-from-one-recording). |
| Binary container from `trace-cmd record` or `fgcapture --raw` | `funcgraph --no-config --timeline --filter --input-format raw --output trace.html "trace.dat"`, or [convert with the desktop archive](integrations/kernelshark/preview-guide.en.md#generate-html-without-starting-the-desktop) | A [wheel with the static decoder](docs/raw-input.md#optional-dependencies) needs no separate decoding libraries; other wheels need native decoder dependencies. If there are no supported events, [check the recording buffer](docs/raw-input.md#select-a-recording-buffer). |
| Full uftrace recording directory | `funcgraph --no-config --timeline --filter --output trace.html --uftrace "capture.data"` | FuncGraph's patched uftrace, selected automatically when bundled. See [import an existing recording](docs/uftrace.md#open-a-recording-you-already-have). |
| FuncGraph uftrace JSONL export | `funcgraph --no-config --timeline --filter --input-format uftrace --output trace.html "capture.jsonl"` | No local uftrace needed. If the header or footer is rejected, [check the export](docs/uftrace.md#if-import-fails). To move a recording between machines, [export and verify the JSONL](docs/uftrace.md#move-a-recording-to-a-machine-without-uftrace). |

Replace the input path and choose a new output name if `trace.html` already exists. When `funcgraph` exits successfully and prints `Generated interactive visualization: trace.html`, open that file from the directory where you ran the command, then select **Timeline**. `Timeline: … slices` alone [doesn't mean the file was written](docs/viewer.md#confirm-conversion-wrote-a-report). If the analysis machine is headless, copy this HTML file to a machine with a browser.

These commands skip the local config. Once the input opens, use `fgreport` when you want [your usual preset](#optional-save-a-kernel-preset). You can also [open a trace-cmd container directly in KernelShark](#try-the-kernelshark-desktop-preview).

### Identify an unfamiliar recording

If you don't know whether the file is compressed, try `file -- "recording.dat"` with your actual filename. If it identifies a compression format, [check the decompressed header without saving a copy](docs/raw-input.md#check-a-compressed-recordings-header). If you have a gzip-compressed trace-cmd container whose name lacks `.gz`, [generate HTML without renaming it](docs/raw-input.md#convert-a-file-with-the-wrong-suffix-without-renaming-it). For an uncompressed file, use these clues to choose an input from the table:

- **Trace-cmd container:** read the first ten bytes without printing binary to the terminal. If `file` only says `data`, this more specific check can still identify it:

  ```bash
  od -An -tx1 -N 10 -- "recording.dat"
  ```

  Replace `recording.dat` with your filename. `17 08 44 74 72 61 63 69 6e 67` identifies a trace-cmd header; it does not prove that the recording is complete or that it contains the events you need.
- **ftrace text:** if you already know it's text, look for `# tracer: function_graph` when the original header is present. `trace-cmd report -R` field dumps are not this format.
- **FuncGraph uftrace JSONL:** in a text editor, look for `"type":"metadata"` and schema `funcgraph.uftrace.v1` in the first record (spacing may vary). If you have a directory with `task.txt` and per-task `.dat` files instead, keep the whole directory and use the uftrace directory workflow, not an individual `.dat` file.

**Not recording inputs:** bare `trace_pipe_raw` pages, `perf.data`, Perfetto protobufs, and FuncGraph analysis exports (`--export` JSON/CSV). Renaming them does not convert them. If you have no supported input, [replay an included sample](#replay-the-included-samples).

If a handoff requires the original binary trace-cmd container, [make the conversion command reject other formats](docs/raw-input.md#require-a-binary-recording) so a text export with the same filename cannot be mistaken for the original.

### Optional: save a kernel preset

If you often analyze traces from the same kernel, use `fgreport init` to save the `vmlinux` and source paths **matching the kernel that ran during capture**. `target` is a name you choose; replace the example paths with your own:

```bash
fgreport init target --vmlinux /path/to/matching/vmlinux --kernel-src /path/to/linux
fgreport -p target --open kernel.txt
```

`init` only saves settings; it doesn't record a trace or generate a report. List presets with `fgreport presets`. Add `--default` to `init` to omit `-p target` on later runs when `FG_PRESET` is unset. For a one-off report, pass options directly instead.

To give each project its own INI without changing your user defaults, see [pin a configuration to a project directory](docs/guide.en.md#pin-a-configuration-to-a-project-directory).

### Pass options without a preset

To use an image and source tree for just one report, pass them to `fgreport` directly without running `init`:

```bash
fgreport -P --open trace.txt -- --vmlinux ./vmlinux --kernel-src ./linux
```

- **`--` separates the options**: `fgreport` options come first, followed by [funcgraph options](docs/cli.md#funcgraph). Explicit values override the configuration file.
- **`-P` skips preset selection**, but `[default]` can still apply. Omit it if neither a default preset nor `FG_PRESET` is set.
- **`--no-config` is optional**: pass it after `--` to have the converter ignore config files. Use it when local settings should not affect the result, as in the examples.

### Replay the included samples

Get a checkout of this repository (the wheel doesn't contain `samples/`), then run from its root. These commands skip local settings and don't need root, a recorder, or a matching kernel image:

```bash
mkdir -p build/examples
fgreport -P -o build/examples/kernel.html samples/sample_io.txt -- --no-config
fgreport -P -o build/examples/mixed.html samples/sample_mixed.jsonl -- --no-config --user-src samples
```

Open `build/examples/kernel.html` and select CPU 6 in **Text → Filter → cpu** to see calls
from `demo_io` (PID 613). Once you've checked the scope, save a second report focused on
that task's `read` call trees. The first command's `-n` previews the invocation; the second writes the file:

```bash
fgreport -P -n -o build/examples/task.html samples/sample_io.txt -- --no-config --pid 613 --graph '^__x64_sys_read$'
fgreport -P -o build/examples/task.html samples/sample_io.txt -- --no-config --pid 613 --graph '^__x64_sys_read$'
```

## Read the report

| What do you want to check? | Next step |
| --- | --- |
| Missing a tab, or seeing `Text omitted`? | [Check which views were generated](docs/guide.en.md#a-report-tab-is-missing) before capturing again. |
| Seeing `Timeline: 0 slices` after converting scheduling data? | [Look for task waits and switch events](docs/guide.en.md#read-a-timeline-with-zero-function-slices), not function calls. |
| Which call should I look at first? | [Find a slow call in a time range](docs/examples.md#find-a-slow-call-in-a-time-range), even if you don't know its name. |
| Where did the time go? | Follow the [`sendto` timing walkthrough](docs/examples.md#go-from-elapsed-time-to-evidence) to break down elapsed time in **Timeline** and verify the original record in **Text**. |
| Did an error return make the operation fail? | Follow the [`recvfrom` error walkthrough](docs/examples.md#trace-a-return-to-its-caller) to check the kernel return, the user call site, and what the caller did next. |
| Just one CPU or event type? | Pick CPUs in **Text → Filter → cpu** or pick events from **Event type** (under **More** on phones). The report needs the corresponding records; regenerate older reports to get the controls. |
| Only interested in one function or task? | [Compare Find, Filter and trimming](docs/examples.md#choose-between-find-filter-and-trimming). Start in the browser, then save a smaller report once you know what you need. |
| Did a change make a difference? | [Try the browser-only Compare walkthrough](docs/examples.md#read-calls-and-durations-in-compare) to separate call count from per-call cost. For your own data, record the same workload with the same settings and run `fgreport -c baseline.txt --open current.txt`. Don't filter different runs on a single PID. |

## Capture user and kernel calls

| What do you need to record? | Mode | Output and requirements |
| --- | --- | --- |
| Kernel calls without rebuilding the app | `fgcapture --kernel` (default) | ftrace text; Linux tracefs and root. No uftrace or `trace-cmd` needed. |
| System-wide scheduling without function calls | `fgcapture --raw` | trace-cmd `.dat`; root, tracefs instances and `trace-cmd` on the recording host. |
| User-space calls only | `fgcapture --user` | uftrace directory; instrumented application and patched uftrace. No root or tracefs needed. |
| User and kernel calls from the same run | `fgcapture --mixed` | uftrace directory; user-mode requirements plus root and idle tracefs on a dedicated test host. |

### Kernel calls and scheduling in one text report

On a Linux test host with idle tracefs, add `--sched` to kernel capture. The workload after `--` also runs as root; HTML generation does not.

```bash
work=$(mktemp -d "$PWD/funcgraph-kernel.XXXXXX") &&
sudo "$(command -v fgcapture)" --kernel --sched -o "$work/kernel.txt" -- cat /etc/hostname &&
fgreport -P -o "$work/kernel.html" "$work/kernel.txt" -- --no-config
```

Enable **Off-CPU** in Timeline and click a wait to open **Wait chain**. When the kernel exposes `sched:sched_blocked_reason`, that event can also supply the blocking function and I/O-wait flag. To narrow a kernel recording, use `-g FUNC` to select a call-tree root or `-p TID[,TID]` to [record existing threads](docs/capture.md#trace-threads-in-a-running-process). These options don't restrict the scheduler event stream to those calls or threads. Use `-e SYSTEM:EVENT` to [add tracepoints](docs/capture.md#record-functions-and-extra-events-together).

### System-wide scheduling for FuncGraph or KernelShark

Record a short window and reproduce the issue in another terminal during that window. `--raw` defaults to scheduler events, not function calls.

```bash
work=$(mktemp -d "$PWD/funcgraph-raw.XXXXXX") &&
sudo "$(command -v fgcapture)" --raw -d 2 -o "$work/sched.dat" &&
fgreport -P -o "$work/sched.html" "$work/sched.dat" -- --no-config
```

Keep the original `.dat`: you can also open it directly in [KernelShark](#try-the-kernelshark-desktop-preview). KernelShark is not required for HTML conversion, but a [raw decoder](docs/raw-input.md#optional-dependencies) is; supported x86_64 release wheels bundle it. To add function calls to the `.dat`, check the [per-instance tracefs requirements for `--function-graph`](docs/raw-input.md#capture-a-new-recording) first.

### User-space and mixed capture

Use a [native Linux wheel or a separate patched uftrace build](docs/capture.md#choose-a-package-and-capture-mode). Native wheels bundle the recorder, but still need compatible system libraries. From a FuncGraph checkout, [build the demo with instrumentation and debug info](docs/capture.md#build-the-demo-and-prepare-input): `-pg` on x86_64, `-fpatchable-function-entry=2` on ARM64. This also prepares `demo-input.txt`. Start with the user-only route as a regular user:

```bash
: > demo-output.txt &&
fgcapture --user -o user.data -- ./demo_mixed demo-input.txt demo-output.txt &&
fgreport -P --uftrace user.data -o user.html -- --no-config
```

If you need user and kernel calls in the same timeline, use mixed mode on a dedicated test host with idle tracefs:

```bash
: > demo-output.txt &&
sudo "$(command -v fgcapture)" --mixed -o mixed.data -- ./demo_mixed demo-input.txt demo-output.txt &&
fgreport -P --uftrace mixed.data -o mixed.html -- --no-config
```

Use a new `-o` path each time. In either report, search for `dispatch_datagram` to verify that user calls were recorded. Mixed capture records selected kernel call trees, not every kernel call; see [defaults and controls](docs/capture.md#defaults-and-controls).

### Check the recording before sharing it

- **Keep the original and the capture log.** For uftrace, keep the whole recording directory and its sibling `.fgcapture` directory, not just the individual `.dat` files inside. If only HTML generation failed, retry conversion without recapturing.
- **Check workload status and lost-event warnings.** A generated HTML file does not prove that the workload succeeded or that all events were recorded. If kernel records were lost, shorten the capture, select fewer events or increase the per-CPU buffer with `-b KB`. See [what to check after an error](docs/capture.md#check-what-was-saved-after-a-capture-error).
- **If tracefs is busy, don't stop someone else's session.** Use an idle test host or [replay the samples](#replay-the-included-samples). See the [capture checklist](docs/capture.md#decide-what-to-record) for what to verify in a short pilot.

## Source and type information

Keep **user and kernel sources separate**. After the [mixed capture walkthrough](docs/capture.md#mixed-capture) produces `mixed.data`, add source as shown here. Use paths and revisions for the kernel **running during capture**, not the analysis machine's kernel:

```bash
VMLINUX=/path/to/matching/vmlinux
KERNEL_SRC=/path/to/linux
KERNEL_REV=recorded-kernel-commit
KERNEL_WEB_REV=matching-upstream-tag-or-commit
fgreport -P --uftrace mixed.data -o mixed.html -- --no-config \
    --user-src "$PWD" --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" \
    --source-rev "$KERNEL_REV" --source-browser github --source-browser-rev "$KERNEL_WEB_REV"
```

- **User code:** `--user-src` allows local source embedding. Choose the root from
  recorded paths: fresh captures above use `"$PWD"`, while the saved public JSONL
  uses `samples`. User paths are never sent to a kernel source browser.
- **Kernel code:** a matching `vmlinux`, source tree and toolchain resolve call
  sites and inline frames. `--source-rev` chooses embedded kernel content;
  `--source-browser-rev` independently chooses web links. GitHub's
  `torvalds/linux` is the default browser; `--source-browser elixir` is available.
  Pin a matching tag/commit rather than relying on moving `master`/`latest` links.
- **Arguments and returns:** available kernel BTF corrects known parameter
  counts/bit widths and return interpretation. User parameter names/types come
  from available recorded DWARF/specifications, not kernel BTF. Raw evidence and
  unsupported/missing information remain distinguishable.

You can [save the kernel settings in a preset](#optional-save-a-kernel-preset) and still specify user source with `-- --user-src "$PWD"` at report time.
See the [source/configuration guide](docs/guide.en.md#4-generating-a-report) for
modules, cross-toolchains, path remapping and custom source browsers. If you see
no call site, a line number without code, or a link to the wrong version, start with
[source troubleshooting](docs/guide.en.md#check-source-and-types).

## Large traces

**Start with the default single HTML.** It opens offline, is easy to share, and
automatically uses windowed Text for large reports. If you want Text and source
resources read from disk on demand, generate a **sidecar directory**:

```bash
fgreport --report-mode sidecar -o trace.report --open trace.txt
```

Reopen it with `fgview trace.report --open`. To send it to someone else, [package the whole directory](docs/examples.md#share-and-reopen-a-sidecar), not just `index.html` or the local URL.
For the browser's own whole-document Find, switch from windowed Text to **Full Text**.
See [how to choose a report format](docs/viewer.md#choose-a-report-format) for other modes and thresholds.
If the report is slow, [check whether to change the format or narrow the analysis](docs/viewer.md#diagnose-a-slow-report) before regenerating it.

Before sharing a report, check embedded arguments, paths, and source for sensitive information. Keep the raw trace and matching debug files separately so you can regenerate the report.
To send someone to the same call and filter scope, include the [Saved views JSON](docs/examples.md#hand-off-an-analysis-view).

## Documentation

### Follow a worked example

| What you want to do | Start here |
| --- | --- |
| Explore a report without installing anything | [Read a report in your browser](docs/examples.md#explore-a-report-in-your-browser) |
| Open an existing recording or generate your first report | [Open or generate a report](docs/examples.md#open-or-generate-a-report) |
| Compare two recordings or export statistics, errors, or analysis JSON | [Compare and export](docs/examples.md#compare-and-export) |
| Send someone a report or recover a view that no longer opens | [Share and recover](docs/examples.md#share-and-recover) |
| Start a kernel, user-space, or mixed capture | [Record your own workload](docs/examples.md#record-your-own-workload) · [Full capture cases](docs/capture.md) |

### Troubleshoot by error or symptom

| What you see | First step |
| --- | --- |
| `fgreport` or `fgcapture` is missing, runs an older version, or says `bad interpreter` | [Check the installation, command resolution, and interpreter](docs/guide.en.md#check-which-command-is-running) |
| `Bundled KernelShark is unavailable` | [Match the rest of the error to the fix](integrations/kernelshark/preview-guide.en.md#read-the-installed-fgreport-error) |
| pip says `already installed with the same version` when switching to a desktop wheel | [Verify the new wheel and replace the old one](integrations/kernelshark/README.md#replace-a-wheel-with-the-same-version--替换同版本的-wheel) |
| Converting a `.dat` to HTML fails | [Use the error to check the decoder, runtime libraries, and recording buffer](docs/raw-input.md#if-conversion-fails) |
| `Error writing output file` | [Check the destination path and report mode](docs/viewer.md#when-the-output-path-is-rejected); don't open an older file left at that path. |
| Decompression or a pipeline fails but writes HTML | [Pass the complete compressed file directly, or save the piped report only on success](docs/guide.en.md#a-pipeline-failed-but-wrote-html) |
| `fgreport` stops with a `configparser` error | [Test the same recording without editing the config](docs/guide.en.md#if-the-config-file-cannot-be-parsed) |
| `fgcapture` warns `events were lost`, but no loss marker appears in the report | [Check the capture log and original text separately](docs/capture.md#capture-warns-about-loss-but-the-report-does-not) |
| A report tab is missing, or expected calls or events are absent | [Check which views were generated](docs/guide.en.md#a-report-tab-is-missing); if the tab is present, [check display, conversion, and capture](docs/guide.en.md#find-where-the-data-is-missing) |
| A line number is visible but the source is missing | [Check whether the source was embedded or failed to load](docs/viewer.md#if-you-see-a-line-number-but-no-source-code) |
| A sidecar shows `404`, fails verification, or won't apply a filter | [Decide whether to extract a complete copy or restore the original file and retry](docs/viewer.md#recover-missing-or-damaged-sidecar-resources) |

For other symptoms, see the [full troubleshooting index](docs/guide.en.md#10-faq).

### Reference and troubleshooting

| Goal | Start here |
| --- | --- |
| Look up each command's options, defaults and restrictions | [Command-line reference](docs/cli.md) |
| Learn controls, filters, colors and analysis panels | [User guide](docs/guide.en.md) |
| Report a bug or a slowdown | [What to include in an issue](docs/guide.en.md#report-a-problem) |
| Build and trace a real tool with its dependency | [pigz + zlib](docs/pigz.md) |
| Install/build uftrace; inspect recording limits | [uftrace integration](docs/uftrace.md) |
| Read trace-cmd binary inputs | [Raw input](docs/raw-input.md) |
| Inspect Host QEMU/KVM entry/exit timing | [Host KVM Timeline](docs/kvm.md) |
| Serve large reports and choose delivery modes | [Local viewer](docs/viewer.md) |
| Understand implementation or publish a release | [Design](docs/design.md) · [Release checklist and verified records](docs/releasing.md) |

## Development and validation

Activate the [virtual environment](#install), then run `python3 -m pip install '.[all]'` from the checkout root to install from source. This doesn't compile uftrace; see the [pinned native build instructions](docs/uftrace.md#reproducible-native-build) if you need to build the recorder.

```bash
tests/run.sh
```

The suite covers parsing, analysis, CLI workflows and browser interactions.
Playwright/Chromium and Node enable browser/JavaScript checks; optional native
and real-kernel cases need their documented dependencies. See
[validation setup](docs/releasing.md#2-validate-locally) before treating skipped
optional tests as coverage. Third-party sources are pinned by commit, and local
uftrace changes are maintained as a checked patch series:
[dependency pins](third_party/README.md) · [uftrace patches](patches/uftrace/README.md).

Background articles (Chinese): [introduction](https://mp.weixin.qq.com/s/xRVVgF5IDnLXGu2i-TbS5Q) ·
[follow-up](https://mp.weixin.qq.com/s/Mq8uTR3c8V1gAR2zklsFPw) ·
[implementation story](https://mp.weixin.qq.com/s/rNiWXC8YlZiAjfcjv7QtQA).

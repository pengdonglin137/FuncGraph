# Binary raw input

[简体中文](raw-input.cn.md) · [Identify other recording formats](#identify-an-unfamiliar-recording) · [Open an existing HTML report](viewer.md#usage)

FuncGraph accepts **trace-cmd `trace.dat` containers**, detected by their magic bytes, not their filename. The container carries the event layouts, endianness, word size, clock and symbol metadata needed to decode a capture. A bare `trace_pipe_raw` page stream is **not** supported: renaming it to `.dat` does not supply this metadata. `trace-cmd report -R` field text, perf.data and Perfetto protobufs are not function_graph inputs either.

[Open or convert a `.dat`](#quick-start) · [Select a recording buffer](#select-a-recording-buffer) · [Troubleshoot conversion](#if-conversion-fails)

## Quick start

Already have a `trace.dat`? Choose how to open it. None of these paths needs root or changes tracefs.

- **Open the recording directly:** In the extracted [KernelShark desktop preview](../README.md#try-the-kernelshark-desktop-preview), run `./start "/path/to/trace.dat" --no-preset`. In a built checkout, use `./fgreport kernelshark "/path/to/trace.dat" --no-preset`. If the installed command fails, see [desktop launch troubleshooting](../integrations/kernelshark/README.md#bundled-kernelshark-is-unavailable).
- **Only need HTML and don't want to install a wheel:** On a compatible Linux x86_64 machine, [run the desktop archive's bundled converter](../integrations/kernelshark/preview-guide.en.md#generate-html-without-starting-the-desktop). You do not need a graphical session. Use the archive's own instructions for older builds.
- **Generate HTML with installed command-line tools:** Install FuncGraph on the analysis machine and [check whether your wheel bundles a raw decoder](#optional-dependencies). Install native decoder dependencies only if it does not. You do not need the `trace-cmd` executable. From the directory containing the recording, run:

```bash
funcgraph --no-config --timeline --filter --input-format raw --output trace.html "trace.dat"
```

Choose a new output name if `trace.html` already exists. [Confirm the converter wrote the new file](viewer.md#confirm-conversion-wrote-a-report), then open it in a browser and select **Timeline**. `Timeline: 0 slices` by itself is not a decode failure: [read the scheduling data in a Timeline without function calls](guide.en.md#read-a-timeline-with-zero-function-slices).

This command skips the local INI file and requires a trace-cmd container. Once the recording opens, you can use [`fgreport` with your usual preset](cli.md#fgreport).

If the command fails, [match the error to the next step](#if-conversion-fails) before recording again. Failure leaves an existing `trace.html` in place; don't mistake it for the new result.

If an older desktop archive's converter reports `GLIBC_… not found` on Ubuntu 22.04, don't install Qt or replace system libraries: [use the universal wheel with a locally built decoder](#convert-to-html-on-ubuntu-2204-without-the-desktop).

Already selected a call in KernelShark? Use [HTML report… to open that same invocation in the browser](../integrations/kernelshark/preview-guide.en.md#exercise-3-open-the-same-call-in-html) instead of searching for its name again.

### Require a binary recording

If the sender should have provided the original trace-cmd container but you can't rely on the filename, add `--input-format raw`. The converter then rejects text and other non-container input instead of trying to interpret it as another format. Replace `recording.dat` with the actual filename and choose an unused output path:

```bash
fgreport -P -o recording-raw.html recording.dat -- --no-config --input-format raw
```

If you see `raw input must be a trace-cmd trace.dat container`, [identify the file format](#identify-an-unfamiliar-recording) first:

- For a field dump from `trace-cmd report -R`, ask the sender for the original container. Renaming it or dropping the check can't recover the container metadata.
- For valid ftrace `function_graph` text or FuncGraph uftrace JSONL, use the import command for [text](../README.md#already-have-a-trace-generate-a-report-directly) or [JSONL](uftrace.md#open-a-recording-you-already-have) instead.
- For a compressed file with the wrong suffix, [check the decompressed header](#check-a-compressed-recordings-header). This option does not force decompression.

The option requires a container for the primary input, not a particular set of events. It does not constrain the `--compare` baseline. If the error is `no function_graph or scheduling events or KVM events in selected buffer`, the format check passed; [find the right buffer](#select-a-recording-buffer). After conversion, [check that it contains the events you need](#check-what-a-converted-buffer-contains).

### Identify an unfamiliar recording

Run `file -- "recording.dat"` with the actual filename to check for compression. For compressed files, [check the inner header](#check-a-compressed-recordings-header). A gzip-compressed trace-cmd recording without a `.gz` suffix can be [converted without renaming it](#convert-a-file-with-the-wrong-suffix-without-renaming-it).

- **Trace-cmd container:** if `file` just says `data`, read the first ten bytes without printing binary to the terminal:

  ```bash
  od -An -tx1 -N 10 -- "recording.dat"
  ```

  `17 08 44 74 72 61 63 69 6e 67` identifies a trace-cmd header. It does not show whether the recording is complete or includes the events you need.
- **ftrace text:** if the original header is present, look for `# tracer: function_graph`. [`trace-cmd report -R` field dumps](#require-a-binary-recording) are not this format. See [text conversion](../README.md#already-have-a-trace-generate-a-report-directly).
- **FuncGraph uftrace JSONL:** the first record should contain `"type":"metadata"` and schema `funcgraph.uftrace.v1`. If you have `task.txt` and per-task `.dat` files instead, [import the full uftrace directory](uftrace.md#open-a-recording-you-already-have), not an individual `.dat`.

### Select a recording buffer

FuncGraph normally reads the top-level buffer. If it has no records and the only named instance matches `fgcapture --raw`'s naming scheme, FuncGraph selects that instance. If the top-level buffer has records, FuncGraph does not switch just because the event you want is missing. It never merges buffers implicitly.

If someone sent you a `.dat` without naming the target buffer, start with the [binary handoff checklist](examples.md#verify-a-binary-recording-and-find-its-buffer).

- **Conversion fails:** If the error says `no function_graph or scheduling events or KVM events in selected buffer`, look for `available --raw-instance …` in the same output. If it says `raw instance not found`, check the spelling; that error does not list names.
- **Conversion succeeds but an expected event is missing:** Success only means the selected buffer had data the converter could read. If `trace-cmd` is installed, the command below lists buffer metadata from the file. Look for a non-empty `[name]` under `Option BUFFER`; an empty name marks the top-level buffer. Names do not prove that a buffer contains the event you need.

```bash
trace-cmd dump --options -i trace.dat
```

Replace `workload` with the buffer name you found. Write a separate report so you can compare it with the default one:

```bash
funcgraph --no-config --timeline --filter --input-format raw --output workload.html "trace.dat" --raw-instance workload
```

In `workload.html`, check **Text → Event type** for the event. If it is still absent, [check what the converted buffer contains](#check-what-a-converted-buffer-contains). A buffer name or an event format in the file header does not prove that an event was recorded.

**Already in KernelShark?** You can check the buffer without `trace-cmd`. When multiple streams are loaded, change **All streams** in **Events** to the named stream (`Stream N · filename / buffer`) and check for the event there. To make an HTML report, open **Tools → Analyze with FuncGraph** and select that name again under **Trace buffer**. The report dialog lists non-empty buffers and analyzes one at a time; it does not inherit the Events filters. Its buffer selection, including **Main buffer**, takes precedence over `raw-instance` in the preset.

**Keep the preset, but reset just its buffer choice.** Pass an empty `--raw-instance=` through to the converter. This restores automatic selection, not necessarily the main buffer: the empty-top-level fallback described above still applies. Other preset options remain in effect.

```bash
fgreport -o auto-buffer.html trace.dat -- --raw-instance=
```

### Check what a converted buffer contains

If conversion succeeded but the report seems incomplete, generate a separate diagnostic report from the same `.dat`. Use an unused output path so you can keep your working report. This runs the converter directly: it ignores the local INI file, retains Text for checking event rows, and doesn't apply a task, function, or time filter.

```bash
funcgraph --no-config --input-format raw --timeline --filter --text-view \
    --output raw-check.html trace.dat
```

If the same container also has a named buffer, generate a separate report with its exact name. For example, use `workload` if that is the recorded name:

```bash
funcgraph --no-config --input-format raw --timeline --filter --text-view \
    --raw-instance workload --output raw-workload-check.html trace.dat
```

If both commands succeed, open each report and check **Text** before drawing conclusions from **Timeline**. For example, the default report can contain calls but no `sched_switch`, while the named-buffer report prints `Timeline: 0 slices`, shows `sched_switch` in Text and has **Off-CPU** waits. The buffers contain different records; the second conversion did not fail. Do not treat the two reports as a combined call and wait analysis.

| What the diagnostic report shows | What it means |
| --- | --- |
| `sched_switch` rows or wait intervals, but no function calls | The selected buffer can contain scheduling data without function entries and exits. You can inspect the waits; changing the Timeline or adding debug symbols can't create a call stack that isn't in the recording. |
| Wakeup rows, but no wait interval for the task | A wakeup is one event, not an interval. Check for the switch-out and switch-in of the same task in the selected buffer and time range. Don't treat a missing interval as proof of zero wait time. |
| Expected event type is missing from Text | Turn on **Events: shown** and use **Event type** when available. If the type is still absent from the clean report, [look for an event row in the recording itself](#check-for-an-event-in-the-original-recording). |

### Check for an event in the original recording

An event format describes how to read an event; it does not prove that the recording contains any rows of that type. If you have the `trace-cmd` command, run these read-only checks on the uncompressed `.dat`. Replace `sched:sched_blocked_reason` with the type you are investigating, using `system:event` in the listing and `system/event` in the filter. To try the commands with the desktop archive, replace `trace.dat` with `Demo/trace.dat`.

```bash
trace-cmd report -i trace.dat -E
trace-cmd report -i trace.dat -t -F 'sched/sched_blocked_reason'
```

- **The first command lists the type, but the second shows no matching event row:** The format alone is not capture evidence. Look for an actual row with a CPU and timestamp; a successful exit or a `cpus=` header does not count. Check that the input and event name are right, then [check capture scope and loss](guide.en.md#check-what-was-recorded).
- **`Failed to create event filter`:** The filter did not run; this is not a successful search with no matches. Use `-E` to check whether the event format is present and the name is spelled correctly. For field filters, check the field names with `--events`.
- **The second command shows a row, but HTML doesn't:** Check the buffer label when one is printed and [select the same buffer](#select-a-recording-buffer). Check Text and filters before recording again. You can also open the `.dat` in KernelShark, choose **All time** in Events, and clear the Events and native filters before selecting the event type.
- **FuncGraph reports `no function_graph or scheduling events or KVM events in selected buffer`:** The selected buffer is not necessarily empty. For example, `sched_blocked_reason` can supply context in a report, but by itself it cannot supply a call or a wait interval, and FuncGraph won't generate a raw report from that event alone. Use `trace-cmd report` or KernelShark to inspect the recorded row without regenerating or recapturing anything.

#### Check function entries, returns, and scheduler switches by PID

Run this from the extracted desktop archive without starting the GUI. `-N` disables plugins, `-R` prints raw fields so entries and returns are not combined into one line, and `-t` shows the full timestamp. Replace the filename and PID to check your own recording.

```bash
trace-cmd report -i Demo/incomplete-task.dat -N -R -t -F 'ftrace/.*graph_.*: common_pid == 7'
```

- PID `7` has `funcgraph_entry` rows but no `funcgraph_exit`. Change `7` to `42` to see two entries and two exits in the same recording. `fgraph_retaddr_entry` is also an entry; try PID `42` with `Demo/Inline/inline-demo.dat` to see it.
- Seeing both types does not guarantee a complete call. Check the function address, depth, and time for the same task and buffer; compare `calltime` and `rettime` when present.

If there are no function slices but you want to check when the task left and returned to a CPU, look for it in the `prev_pid` and `next_pid` fields of `sched_switch`, not just the PID at the start of the row:

```bash
trace-cmd report -i Demo/wake-flow.dat -N -R -t -F 'sched/sched_switch: prev_pid == 42 || next_pid == 42'
```

In the sample, PID `42` switches out on CPU 0 at `1.000200000 s` and back in on CPU 1 at `1.000250000 s`. These are scheduler records, not function entries or returns. `trace-cmd report` does not use FuncGraph's `--raw-instance`. If the file contains multiple buffers, select a stream in KernelShark **Events** to check it separately; don't pair rows across buffers.

### Compare two trace-cmd recordings

In both commands, `before.dat` is **Base** and `after.dat` is **Current**. Pass the baseline with `--compare`; passing both files as positional inputs would merge them into one timeline instead. Run `funcgraph --no-config` directly so local presets and even a broken INI cannot affect the check.

Start without a buffer override if you want the top-level buffers, or if both files came from `fgcapture --raw` and each has an empty top-level buffer and one automatically recognized instance. Selection happens independently, so the generated instance names do not have to match.

```bash
funcgraph --no-config --timeline --enable-fold --filter --input-format raw \
    --compare before.dat --output compare.html after.dat
```

To compare a specific named buffer, use the next command only if **both** containers have that name. Replace `workload` with the exact name you checked in both files:

```bash
funcgraph --no-config --timeline --enable-fold --filter --input-format raw \
    --raw-instance workload --compare before.dat --output compare-workload.html after.dat
```

If the error says `cannot read comparison input` and `raw instance not found`, `before.dat` does not contain that buffer. One `--raw-instance` applies to both containers; there is no separate baseline selector. If the intended custom names differ and automatic selection would choose the wrong data, [open each buffer separately](#select-a-recording-buffer). For a future Compare run with explicitly named buffers, use the same name when recording both.

Open **Compare** and check **Calls** for a function you expected on both sides before judging any timing delta. If both files are named `trace.dat`, [label the sides without renaming either file](examples.md#tell-two-same-named-recordings-apart). A scheduling-only trace can show **Off-CPU** in Timeline but has no function calls to compare. For matching the workload and reading the results, see [Check whether the runs are comparable](guide.en.md#check-whether-the-runs-are-comparable).

#### Require original containers on both sides

`--input-format raw` checks only the primary input (here, the current recording); `--compare` still auto-detects the baseline format. A file named `before.dat` that contains ftrace text can therefore be accepted. If both files must be trace-cmd containers, convert each as the primary input before generating Compare:

```bash
(
  set -e
  base=before.dat
  current=after.dat
  work=$(mktemp -d "$PWD/raw-compare.XXXXXX")
  raw_opts=(--no-config --timeline --enable-fold --filter --input-format raw)
  printf 'Checking Base: %s\n' "$base"
  funcgraph "${raw_opts[@]}" --output "$work/base.html" -- "$base"
  printf 'Checking Current: %s\n' "$current"
  funcgraph "${raw_opts[@]}" --output "$work/current.html" -- "$current"
  funcgraph "${raw_opts[@]}" --compare="$base" --output "$work/compare.html" -- "$current"
  printf 'Compare report: %s\n' "$work/compare.html"
)
```

Run this in Bash and replace the `base` and `current` paths. If you need a named buffer, add `--raw-instance workload` to `raw_opts` so all three conversions use it. If either check fails, no Compare report is generated; the last `Checking` line identifies the failing input. On success, use `base.html` and `current.html` in the same directory to check the task, calls and events on each side. Passing the format check does not make the recordings comparable.

## Capture a new recording

If recording is refused before a `.dat` file is created, see the [read-only tracefs checks](capture.md#diagnose-a-tracefs-capture-refusal). Decoder setup is for opening a recording, not for granting capture access.

On the capture machine, install `trace-cmd` and record a short system-wide scheduling trace. Exercise the workload during the capture. Only this step needs root:

```bash
sudo "$(command -v fgcapture)" --raw -d 2 -o sched.dat
```

`--raw` records scheduling by default, not function calls. If the capture machine has no GUI or report dependencies, [transfer the original `sched.dat` and verify the copy](examples.md#what-to-retain-after-recording). Generate an HTML report as a regular user with the [native decoder dependencies](#optional-dependencies) installed:

```bash
fgreport -P -o sched.html sched.dat -- --no-config
```

Open `sched.html`, turn on **Off-CPU** in Timeline if necessary, and check one interval in **Wait chain**. Alternatively, open the original `sched.dat` in [KernelShark](#quick-start) without converting it.

`fgcapture --raw` creates its own tracefs instance, stops it, then uses `trace-cmd extract` to write a standard container. It does not configure the top-level buffer. Capture history is limited by the per-CPU ring buffers: use a shorter capture, choose fewer events, or increase `-b KB` if events are lost. See [all raw options](cli.md#binary-kernel-capture) and the [optional KernelShark menu](../integrations/kernelshark/README.md).

On a local desktop with [KernelShark already built](../integrations/kernelshark/README.md), run `./fgcapture --raw --open-kernelshark -d 2 -o sched.dat` to capture and open the file in one step. Do not prefix it with `sudo`: the launcher checks the build before requesting elevation, and only capture is elevated, including any workload passed after `--`. On a remote capture host without a graphical session, save the trace there and open it on your desktop instead.

If the workload exits nonzero or the window doesn't open, [check the saved recording or retry with a fresh path](capture.md#check-or-retry-a-raw-capture). A nonzero workload status can leave a usable `.dat` without opening a window.

Add `--function-graph -g vfs_read` only on kernels with per-instance graph roots and depth controls. Otherwise `fgcapture` refuses to capture the graph and does not fall back to the top-level buffer. To capture a raw function graph on a dedicated, otherwise idle test host whose kernel only exposes graph filters at the top level, you can use `trace-cmd` directly as root:

```bash
trace-cmd record -p function_graph -C mono -g vfs_read \
  -e sched:sched_switch -e sched:sched_waking -o trace.dat -- cat /etc/hostname
```

That direct `trace-cmd record` example does change the top-level tracefs state. Do not run it over another tracing session.

## Other report options

After [setting up the raw decoder](#optional-dependencies), you can also call `funcgraph` directly:

```bash
funcgraph trace.dat --timeline --enable-fold --output trace.html
funcgraph trace.dat --timeline --pid 1234 --export analysis.json --output trace.html
funcgraph trace.dat.gz --timeline --output trace.html
cat trace.dat | funcgraph - --timeline --output trace.html
```

Raw inputs also support directory reports:

```bash
funcgraph trace.dat --timeline --report-mode sidecar --output trace-report
fgview trace-report
```

Serve the directory with `fgview` instead of opening its `index.html` through `file://`. For explicit size-based selection, use `--report-mode auto --sidecar-threshold BYTES`; the threshold is the complete generated HTML size, not the raw file size or a count of binary newline bytes. Sidecar defers browser delivery of Text and source bodies, but does not make raw decoding streaming or bounded-memory. See the [viewer guide](viewer.md).

`--input-format auto` is the default; `raw` requires a valid trace-cmd container, and `text` rejects one rather than decoding binary bytes as replacement characters. The [comparison file](#compare-two-trace-cmd-recordings) is auto-detected independently, so raw and text can be compared.

Pass a `trace.dat.gz` file by path, or decompress it upstream before piping it to `-`. Use `trace.dat.gz` in place of `trace.txt.gz` in the [compressed input example](guide.en.md#compressed-files-and-pipes); you still need a raw decoder. To [select a named recording buffer](#select-a-recording-buffer), add `--raw-instance NAME` at the end of either command. In both cases the uncompressed container is written to a private temporary file because libtracecmd needs seekable input.

Multiple inputs are merged chronologically using nanosecond timestamps, without clock alignment. For large raw reports use pre-filtering or `--no-text-view` explicitly: `fgreport` does not use a binary newline count to guess the report size.

### Check the clock before combining recordings

On an uncompressed `.dat`, use `trace-cmd` to read the saved clock without generating a report. Run this separately for each input you plan to combine:

```bash
trace-cmd dump --clock -i trace.dat
```

If you have the FuncGraph decoder but not the `trace-cmd` executable, make a report from **one** file. In **Text**, look for `clock=` in the raw header. Use a new output name; add `--raw-instance NAME` if you need to check a named buffer rather than the default.

```bash
funcgraph --no-config --input-format raw --timeline --text-view \
    --report-mode single --output clock-check.html trace.dat
```

| Result | What you can conclude |
| --- | --- |
| `mono` in a single capture | Use recorded timestamps across CPUs in that capture. The values are not calendar times. |
| `local`, `local (legacy default)`, or no saved clock | A report may open, but do not infer cross-CPU order or subtract timestamps across CPUs solely from the values. For example, [KVM leaves a gap for migration with an unverified clock](kvm.md#accuracy-boundaries). |
| `unsupported raw trace clock`, for example `x86-tsc` | FuncGraph cannot decode this input as its nanosecond model. This does not diagnose file damage. If you can record again with `trace-cmd`, use [`-C mono` when capturing](#capture-a-new-recording); it does not change an existing file. |

**Equal clock names on two files do not establish a shared origin.** Files split from one capture can share the original clock; separate runs or hosts need independent evidence of alignment before you put them on one time axis. Passing both as positional inputs interleaves their timestamps; it does not calibrate them. For before/after measurements, [use Compare](#compare-two-trace-cmd-recordings) instead of merging.

### Keep wait evidence when focusing on one PID

Start with a full report from an existing scheduling recording, `sched.dat`. Look up the thread under **Timeline → Tools → Tasks → Find** and note its PID. Generate a second report focused on that thread; replace `42` with the recorded PID. Keep the original recording and the full report:

```bash
funcgraph --no-config sched.dat --timeline --report-mode single --output sched-full.html
funcgraph --no-config sched.dat --timeline --report-mode single --pid 42 --output sched-task.html
```

`--pid 42` keeps switches involving that thread and `sched_waking` or `sched_wakeup` events whose payload targets `pid=42`. In **Text**, `pid:="42"` instead matches the PID column on the left and can hide wakeup rows recorded by other threads. Clear that filter when verifying those rows. The focused report may still contain other task names and PIDs; it is not a redacted report.

Open the same **Off-CPU** wait in both reports and check the switch-out CPU, resume CPU, and runnable delay in **Wait chain**. Use recorded timestamps, not Text line numbers, which may change between reports. At first, leave off `--cpu` and `--time-range`. For example, `--cpu 0` cuts the resume evidence when the thread switches out on CPU 0 and comes back on CPU 1. To open Timeline focused on CPU 0 without dropping records, use `--initial-timeline-cpu 0` instead. If only the focused report says **resume not recorded**, check the full report before concluding that the capture missed the resume.

To try this without your own recording, work from the [extracted desktop archive](../integrations/kernelshark/README.md#local-demo--本机体验版). Use `Demo/wake-flow.dat` instead of `sched.dat` and `python3 ./funcgraph.py` instead of `funcgraph`, keeping PID `42`. In both reports the thread switches out on CPU 0 and resumes on CPU 1, with a **50 µs** wait including **25 µs** of runnable delay. The `sched_waking` row shows recording PID `43` but `pid=42` in its payload.

### Check a compressed recording's header

If `file` says `gzip compressed data`, it has identified the wrapper, not whether the contents are a binary recording or text. Use the actual filename, even if it lacks `.gz`. This reads the first ten decompressed bytes without saving an extracted copy or installing the raw decoder:

```bash
python3 - "recording.dat.gz" <<'PY'
import gzip
import sys

with gzip.open(sys.argv[1], "rb") as recording:
    print(recording.read(10).hex(" "))
PY
```

`17 08 44 74 72 61 63 69 6e 67` identifies a trace-cmd header, not a complete file or a particular set of events. For `.xz` or `.lzma`, replace both uses of `gzip` with `lzma`; for `.bz2`, use `bz2`.

When generating HTML, FuncGraph decompresses by filename suffix. `--input-format raw` requires a trace-cmd container after decompression; it does not force decompression. To open the file with KernelShark, [extract a copy before launching](../integrations/kernelshark/preview-guide.en.md#open-a-gzip-compressed-recording).

### Convert a file with the wrong suffix without renaming it

If `file` identifies gzip and the header check confirms a trace-cmd container, but the file you received is named `recording.dat`, convert it through a temporary `.gz` link. The original keeps its name, so you can still verify it against a checksum list. With the [raw decoder ready](#optional-dependencies), run this in Bash from the recording's directory. Replace the filename and choose an unused HTML output path:

```bash
(
  set -eu
  input="$PWD/recording.dat"
  scratch=$(mktemp -d)
  trap 'rm -rf -- "$scratch"' EXIT
  ln -s -- "$input" "$scratch/recording.dat.gz"
  fgreport -P -o recording-checked.html "$scratch/recording.dat.gz" -- --no-config --input-format raw
)
```

Open `recording-checked.html` only after the command succeeds. The temporary link is removed on exit. Conversion still needs enough temporary space for the uncompressed container. If decompression fails, verify the download: a correct header does not prove that the file is intact.

### Convert when temporary disk space is low

If converting a `.dat.gz` fails with `No space left on device`, check both the temporary filesystem and the destination for the HTML. They can be on different disks. FuncGraph opens an uncompressed `.dat` directly, but for a compressed binary recording it writes the full decompressed container to a temporary file before decoding. The compressed download size is not the space needed for that copy.

From the recording directory, replace `/path/to/large-volume` with an **existing writable directory** on a filesystem with room for the decompressed recording. Replace the input name and choose an unused output name. In Bash:

```bash
(
  set -eu
  scratch="/path/to/large-volume"
  df -h -- "$scratch" .
  work=$(mktemp -d -- "$scratch/funcgraph-tmp.XXXXXX")
  trap 'rm -rf -- "$work"' EXIT
  TMPDIR="$work" funcgraph --no-config --input-format raw --timeline \
      --output recording-retry.html "recording.dat.gz"
)
```

`TMPDIR` applies to this run only. The temporary directory is cleaned up when the command exits normally, including on a reported conversion error. The original is unchanged, and the HTML still goes to `--output`; move that path too if the output disk is full. With the [desktop archive's converter](../integrations/kernelshark/preview-guide.en.md#generate-html-without-starting-the-desktop), replace `funcgraph` with `python3 "/path/to/FuncGraph-Desktop-Preview/funcgraph.py"`.

Pass the compressed path directly rather than piping `gzip -dc` to `-`: binary stdin is first saved separately, which can require another full copy. Choosing a sidecar report does not reduce the temporary space needed to decompress the input. If FuncGraph has to build the raw decoder locally, the temporary filesystem must also allow running executables.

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

Text input and FuncGraph JSONL do not need a raw decoder. **When converting a trace-cmd container to HTML**, first identify where the decoder comes from:

| Installation | Decoder and dependencies |
| --- | --- |
| Linux x86_64 wheel or portable desktop archive with a bundled static decoder | No local compiler, shared trace libraries, or graphical session is needed to generate HTML. The filename alone does not tell you how it was built. |
| Archive with a bundled dynamic decoder (for example, v0.9.14) | No graphical session is needed, but the decoder still needs a compatible host runtime. [Check your archive](../integrations/kernelshark/preview-guide.en.md#tell-the-desktop-viewer-and-static-decoder-apart). |
| Wheel without a bundled decoder, installation from an sdist, or checkout without a built decoder | Compiles a decoder on the analysis machine on first use. Prepare the development dependencies below or [build the pinned libraries privately](#building-pinned-submodules) if the system versions are unsuitable. |

If you installed a wheel, activate the Python environment that runs `fgreport` and check its file list. Neither the `linux_x86_64.whl` suffix nor a working `fgreport kernelshark` launch proves the wheel contains the decoder:

```bash
command -v fgreport
python3 -m pip show -f funcgraph | grep -F 'fglib/_native/kernelshark/bin/funcgraph-raw-decode'
```

Make sure `fgreport` comes from that environment. If `pip show` cannot find FuncGraph, check that you activated the right environment. A match confirms the decoder is listed, not that it runs. If the list is available but has no match and you want to keep using this installation, prepare these on the analysis host:

- A native C compiler (`CC`, default `cc`) and `pkg-config`.
- Development headers and shared libraries for libtracecmd **>= 1.5.0**, libtraceevent and libtracefs.
- Shared libraries visible to the system loader. For a private installation, set `LD_LIBRARY_PATH`.

In the **same terminal** where you plan to run `fgreport`, check that all three libraries are discoverable and libtracecmd meets the minimum version:

```bash
pkg-config --print-errors --exists 'libtracecmd >= 1.5.0' libtraceevent libtracefs &&
    pkg-config --modversion libtracecmd libtraceevent libtracefs
```

Passing this check only confirms that `pkg-config` found suitable metadata. It does not test the compiler or runtime libraries.

### Verify the decoder with a sample

To check the entire path, generate a fresh report from a known-good recording. Run this in the recording's directory, replacing `trace.dat` with its filename:

```bash
fgreport -P --report-mode single -o decoder-check.html trace.dat -- --no-config --input-format raw --text-view
```

For example, use `Demo/trace.dat` from the standalone desktop archive. On success, Timeline shows `read_value`, and Text contains its call line. If the example works but your recording does not, use [the exact error](#if-conversion-fails) to check the format, clock or buffer before reinstalling the decoder.

If no prebuilt decoder is present, FuncGraph compiles it in a private temporary directory on the first raw input in a process. Compare reuses it within that process and exit removes it. Compilation does not download dependencies or leave a persistent executable. Use a **host** compiler, even when `CROSS_COMPILE` selects an ARM address resolver for a trace captured elsewhere.

Missing headers/compiler, unsupported data, decoder failure or a truncated container produce an actionable error before HTML publication; decoder output is not returned on failure. Existing HTML stays intact. Decoding occurs in a child process, but this is not a security sandbox: use trusted captures and maintained libraries. Trace-cmd/libtraceevent plugins are disabled when opening the file.

### Convert to HTML on Ubuntu 22.04 without the desktop

The v0.9.14 desktop archive's dynamic decoder needs a newer glibc than Ubuntu 22.04 provides. Even without starting a window, the archive's `funcgraph.py` uses its bundled decoder first; setting `PKG_CONFIG_PATH` does not switch it to a local build. If you can convert on a compatible machine, just copy the HTML back. To convert on 22.04 itself:

1. [Install the universal `py3-none-any.whl`](../README.md#install) in a virtual environment. Do not use the extracted archive's `funcgraph.py`. The universal wheel contains neither the desktop nor a prebuilt decoder.
2. [Build the pinned trace libraries privately](#building-pinned-submodules) on the analysis machine and set `PKG_CONFIG_PATH` and `LD_LIBRARY_PATH` as shown there. Installing only the `trace-cmd` command does not replace this step. You only need administrator access for any missing system development packages.
3. With the virtual environment active, [verify the decoder with the sample](#verify-the-decoder-with-a-sample) in that same shell. Check Timeline and Text for `read_value` in `decoder-check.html`, then use your own `.dat` and a new output filename.

### If conversion fails

Read the cause after `cannot read trace input`, not just the prefix:

| Error contains | What to do next |
| --- | --- |
| `raw input must be a trace-cmd trace.dat container` | The input didn't pass the `--input-format raw` check. [Distinguish a container, text export, and a compressed file with the wrong suffix](#require-a-binary-recording) before reinstalling libraries. |
| `raw input requires pkg-config and the development libraries` | Run the version check above. Install `pkg-config` and the missing development packages. If your system's libtracecmd is too old, [build the pinned libraries privately](#building-pinned-submodules). Installing only the `trace-cmd` command does not fix this. |
| `raw input requires a native C compiler` or `cannot build raw decoder` | Check that `CC` selects a compiler usable on the analysis host (default: `cc`). If the compiler ran, use the rest of the error to check headers and link libraries. |
| `error while loading shared libraries` | The runtime loader could not find a library. For a private library installation, set both `PKG_CONFIG_PATH` and `LD_LIBRARY_PATH` as shown below, in the terminal running `fgreport`. |
| `GLIBC_… not found` (while running a bundled decoder) | This is a binary/host mismatch, not a damaged recording. Convert on a compatible machine or [use the universal wheel with a locally built decoder](#convert-to-html-on-ubuntu-2204-without-the-desktop). Do not replace system glibc. |
| `Compressed file ended` or `invalid or unsupported trace-cmd container` | [Check the compressed stream and the container separately](#distinguish-file-damage-from-capture-loss). A readable header does not prove the recording is intact. |
| `No space left on device` when converting a compressed recording | [Check the temporary and output disks separately](#convert-when-temporary-disk-space-is-low); use `TMPDIR` to move the decompression work. |
| `Error writing output file` | The failure is at the output stage. [Check the destination path and report mode](viewer.md#when-the-output-path-is-rejected), then retry the same recording. |
| `unsupported raw trace clock` | [Check the saved clock](#check-the-clock-before-combining-recordings). Setting the clock for a new capture will not repair an existing file. |
| `no function_graph or scheduling events or KVM events in selected buffer` | The decoder ran, but the selected buffer has no records that qualify it for a FuncGraph report. [Check the available buffers](#select-a-recording-buffer) or [look at the event rows directly](#check-for-an-event-in-the-original-recording) instead of reinstalling dependencies. |
| `Bundled KernelShark is unavailable` | This is a desktop launch error from `fgreport kernelshark`, not an HTML conversion error. See [desktop launch troubleshooting](../integrations/kernelshark/README.md#bundled-kernelshark-is-unavailable). |

If the standalone KernelShark opens the recording but `fgreport kernelshark` still reports that the desktop is unavailable, the installed command is not using the archive. Registering the archive can fix GUI launch for a wheel without KernelShark, but does not add a raw decoder to that wheel. For conversion, use the [archive's converter](../integrations/kernelshark/preview-guide.en.md#generate-html-without-starting-the-desktop) or [HTML report…](../integrations/kernelshark/preview-guide.en.md#exercise-3-open-the-same-call-in-html) from the desktop app.

#### Distinguish file damage from capture loss

If you can read the trace-cmd header inside a `.dat.gz` but cannot generate a report, verify the sender's checksum if available, then check both layers. Replace `recording.dat.gz` with the actual gzip filename and choose an unused HTML output path. Neither command modifies the recording; running the converter directly also rules out local configuration:

```bash
gzip -t -- recording.dat.gz &&
    funcgraph --no-config --input-format raw --timeline --text-view \
        --output recording-diagnostic.html recording.dat.gz
```

- **`gzip -t` fails:** Conversion does not run. Copy or download the original compressed file again. Reading only the start cannot check the end of the stream. This check reads the whole stream; use it for troubleshooting rather than before every conversion.
- **gzip passes, but the decoder reports `invalid or unsupported trace-cmd container`:** The gzip stream is intact, but that does not make the inner recording readable. A `.dat` truncated before compression can still pass `gzip -t`. Check whether the original opens on the capture machine. If it does and the copy matches its checksum, check whether the analysis machine's decoding libraries support the container. For an uncompressed `.dat`, skip `gzip -t` and put the `.dat` path in the conversion command.
- **Conversion succeeds and Text shows `CPU:N [LOST … EVENTS]`:** This is a capture-loss marker saved in the recording, not a gzip or transfer failure. `?` means the count is unknown. Copying the same file cannot recover unrecorded events. If it affects the interval you need, shorten the capture, reduce events, or [adjust the buffer and record again](#capture-a-new-recording). A `LOST` marker does not tell you that a particular call's exit was lost; see the [missing-exit example](examples.md#check-a-call-with-no-recorded-exit).

### Building pinned submodules

The repository pins unmodified official upstream sources:

| Submodule | Version | Commit |
|---|---|---|
| `third_party/libtraceevent` | 1.9.0 | `13701b5532e0c3295bf5670361692b0d0044228d` |
| `third_party/libtracefs` | 1.8.3 | `6fad6a14ba0d4c4b437d9e4eed7098d4bb07b4fc` |
| `third_party/trace-cmd` | trace-cmd 3.4 / libtracecmd 1.5.5 | `3ce20923b3efa60d417da7acc8a327615fbd1419` |

The private build applies a [read-failure cleanup patch](../patches/trace-cmd/0001-initialize-file-cpu-cleanup-state.patch) to a temporary copy of trace-cmd; the submodule stays unchanged.

See each upstream's `LICENSES`, `COPYING` or `COPYING.LIB` for its licensing. Packages with a static decoder link these libraries into the decoder; you do not need to install separate shared libraries for it. The procedure below is for installations without a bundled decoder that need local dependencies. Building the private libraries requires a Git checkout; an sdist does not contain the submodule sources. Text users do not need to initialize them.

All four native dependency commits, including uftrace, are recorded in
[`third_party/versions.json`](../third_party/versions.json) and must match the Git
submodule gitlinks. The build script rejects a mismatched HEAD or modified tracked
sources before compiling. Normal initialization does not follow upstream updates;
do not use `git submodule update --remote`. See [dependency pins](../third_party/README.md)
for validation and the intentional upgrade procedure.

On Ubuntu, install the build prerequisites:

```bash
sudo apt-get install build-essential pkg-config flex bison linux-libc-dev libzstd-dev zlib1g-dev
```

On Ubuntu 22.04, if the default UAPI headers lack `struct btf_enum64`, add the HWE headers. The build script in this checkout checks for and uses their BTF header; you do not have to change the running kernel.

```bash
sudo apt-get install linux-headers-generic-hwe-22.04
```

Build and install the private libraries from the FuncGraph Git checkout root:

```bash
git submodule update --init --recursive
python3 third_party/check_pins.py
bash third_party/build.sh "$HOME/.local/funcgraph-raw"
```

After the build, run these in **the terminal you use to generate the report**. Repeat them in a new terminal. The first setting locates the `.pc` files for compilation; the second locates the corresponding shared libraries when the decoder runs:

```bash
export PKG_CONFIG_PATH="$HOME/.local/funcgraph-raw/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LD_LIBRARY_PATH="$HOME/.local/funcgraph-raw/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
for library in libtracecmd libtraceevent libtracefs; do
    pkg-config --variable=libdir "$library"
done
```

All three lines should show `$HOME/.local/funcgraph-raw/lib`, with your home directory expanded. If you see a system path or no output, confirm that `pkg-config` is reading the newly installed `.pc` files before generating `decoder-check.html`. Running the build script alone does not set these variables in your terminal.

The build script installs libraries/headers under that absolute prefix, does not use sudo, and suppresses upstream system `ldconfig` edits. libtraceevent 1.9 needs recent **exported** Linux UAPI headers containing `struct btf_enum64`. On older systems, install newer development headers or provide `EXTRA_CFLAGS=-I/path/to/exported/headers/include` when building. An unsanitized kernel `include/uapi` directory is not a complete userspace header set. zstd/zlib support in the built libraries controls which internally compressed containers are accepted.

The capture host needs the `trace-cmd` executable for `fgcapture --raw`. On the analysis host the command is optional for inspecting metadata and events; HTML conversion uses the libraries. Use your system's package or add `--with-trace-cmd` after the prefix in the build command to also install the pinned executable under `PREFIX/bin/trace-cmd`. Use `fgcapture --raw --trace-cmd-bin PATH` to select it explicitly, and ensure the loader can find its matching libraries when running as root.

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

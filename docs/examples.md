# FuncGraph by use case

Start with a report or recording you already have. Try the browser walkthroughs without
installing anything, or generate reports locally from the included traces before capturing your own.
中文版：[examples.cn.md](examples.cn.md). See the [user guide](guide.en.md) for fields and controls.

## Choose a starting point

[Read a report in your browser](#explore-a-report-in-your-browser) · [Open or generate a report](#open-or-generate-a-report) · [Compare and export](#compare-and-export) · [Share and recover](#share-and-recover) · [Record your own workload](#record-your-own-workload)

### Explore a report in your browser

Each walkthrough links to a ready-made report. No installation or new recording is needed to follow the browser steps.

| Question | Start here |
| --- | --- |
| What should I inspect in my first report? | [Follow a UDP send from user to kernel](#follow-a-udp-send-from-user-to-kernel) |
| Which call should I look at first? | [Find a slow call in a time range](#find-a-slow-call-in-a-time-range) · [Why calls can be zero](#why-can-calls-be-zero) |
| Where did one call spend its time? | [Go from elapsed time to evidence](#go-from-elapsed-time-to-evidence) · [Jump to a recorded timestamp](#jump-to-a-recorded-timestamp) |
| What changes when I subtract tracing overhead? | [Compare measured and corrected durations](#compare-measured-and-corrected-durations) |
| Does exporting the slow bucket also change p99? | [Distinguish distribution statistics from the export scope](#distinguish-distribution-statistics-from-the-export-scope) |
| How do I find a function or see its call tree? | [Find and Filter](#choose-between-find-filter-and-trimming) · [Reveal an entry line hidden by a filter](#reveal-an-entry-line-hidden-by-a-filter); only trimming needs the CLI |
| How do I keep function calls and scheduler events in the same view? | [Keep calls and events in one filter](#keep-calls-and-events-in-one-filter) |
| Do inline frames replace real calls? | [Read a shared inline context](#read-a-shared-inline-context) |
| Was the task blocked or already runnable? | [Read an off-CPU wait](#read-an-off-cpu-wait) · [Verify the wait in Text](#verify-the-wait-in-text) · [Check a wait with no recorded end](#when-a-wait-has-no-recorded-end) |
| Why can't I find a task in the chart? | [Find a task with no recorded calls](#find-a-task-with-no-recorded-calls) |
| Does the width of a CPU bar measure a task's running time? | [Check the evidence on a CPU track](#check-the-evidence-on-a-cpu-track) |
| Did a preemption-disabled interval delay scheduling? | [Distinguish critical sections from reschedule windows](#distinguish-critical-sections-from-reschedule-windows) |
| Why did the scheduling windows disappear after I filtered by function? | [Check windows before and after filtering](#check-windows-before-and-after-filtering) |
| Did this error return make the whole operation fail? | [Trace a return to its caller](#trace-a-return-to-its-caller) |

### Generate, compare or share reports

For CLI steps, [install the tools](../README.md#install) and use the sample files from this checkout.

#### Open or generate a report

| Goal | Start here |
| --- | --- |
| Generate reports without a live capture | [Replay the included text and JSONL](#offline-replay); no root, uftrace, QEMU or kernel image needed |
| Is the time from exec to exit the time spent in `main`? | [Distinguish lifecycle events from function duration with an offline sample](#distinguish-lifecycle-events-from-function-duration) |
| Open an existing trace-cmd `trace.dat` | [Choose KernelShark or HTML conversion](raw-input.md#quick-start) |
| A `.dat.gz` has the right header but fails to convert | [Distinguish compression damage, unreadable containers, and capture loss](raw-input.md#distinguish-file-damage-from-capture-loss) |
| The desktop archive does not open | [Check launch files, open the bundled recording, then try yours](../integrations/kernelshark/preview-guide.en.md#if-something-does-not-start) |
| Find a copied KernelShark event in HTML | [Use the recorded timestamp and verify the Text row](../integrations/kernelshark/preview-guide.en.md#find-a-copied-desktop-event-in-html) |
| Analyze a uftrace directory on a machine without uftrace | [Export and transfer JSONL](uftrace.md#move-a-recording-to-a-machine-without-uftrace) |
| A user-space line number looks right but the code looks wrong | [Compare two source versions at the same path offline](uftrace.md#verify-the-user-source-version) |
| Can I trust the duration of a slice with a dotted end? | [Check a call with no recorded exit](#check-a-call-with-no-recorded-exit) |
| Read Guest / Host windows in a KVM report with 0 calls | [Verify window boundaries with the offline sample](kvm.md#read-a-window-without-running-a-vm); no VM or capture privileges needed |
| Open per-CPU text files from one recording | [Merge them into one timeline](#merge-files-from-one-recording) |
| Open a report at the problem interval without dropping other data | [Set the opening viewport](#open-a-report-at-a-specific-interval) |
| Time trimming didn't work and Timeline says `compressed time` | [Check whether the recording has timestamps](#why-trimming-doesnt-work-without-timestamps) |
| Reuse matching kernel sources across reports | [Save a kernel preset](#kernel-presets); use the image and sources from the recorded kernel |
| A kernel call shows an offset but no source position | [Compare two reports of the same call](#a-call-site-offset-without-a-source-position), then [check the kernel image and line table](guide.en.md#check-the-kernel-image-and-line-table) |
| Module frames have no source | [Check which module file was selected and recover the call site](guide.en.md#diagnose-missing-module-source) |

#### Compare and export

| Goal | Start here |
| --- | --- |
| Compare call counts and durations across two recordings | [Read Compare](#read-calls-and-durations-in-compare) · [Check new/gone](#check-what-new-and-gone-mean) |
| Both recordings are named `trace.dat`, or use named trace buffers | [Label Base and Current](#tell-two-same-named-recordings-apart) · [Select the buffers to compare](raw-input.md#compare-two-trace-cmd-recordings) |
| The call count matches, but one call may be incomplete | [Check for a recorded return before trusting the delta](#check-for-missing-returns-before-comparing-durations) |
| Does a zero delta in Compare mean the duration distribution is unchanged? | [Compare the medians from two exports](#when-a-zero-delta-hides-a-change-in-the-median) |
| A function may have changed under one caller even though its total didn't | [Compare the same function under different callers](#compare-the-same-function-under-different-callers) |
| The same name may refer to a different kernel module | [Check the recorded module on each side](#check-whether-a-symbol-refers-to-the-same-module) |
| Compare only the same task, call tree, or workload phase | [Compare within a call tree](#compare-within-a-call-tree) · [Match tasks when PIDs differ](#compare-a-task-whose-pid-changed) · [Align the workload phase](#compare-the-same-phase-not-the-same-offset) |
| The delta reverses when tracing overhead is subtracted | [Check measured and adjusted values](#why-subtracting-tracing-overhead-can-reverse-a-delta) |
| Export totals, individual errors, or one call's children | [Choose an export](#choose-an-export) · [Export the direct children of one call](#export-the-direct-children-of-one-call) |
| Function totals exceed elapsed time, or you need CPU time | [Distinguish summed duration from elapsed and CPU time](#distinguish-summed-duration-from-elapsed-and-cpu-time) |
| Share a call stack without counting inline frames as recorded calls | [Export a stack with inline context](#export-a-stack-with-inline-context) |
| Do identical per-function CSVs prove that timings match? | [Check timing evidence in JSON, then verify the original rows](#check-duration-evidence-before-comparing-csvs) |
| Check a function's p99 in CI | [Check timing evidence before comparing the budget](guide.en.md#check-a-functions-p99-in-ci) |
| Revisit an interval from a range-summary CSV | [Return to the exported time range](#return-to-an-exported-time-range) |

#### Share and recover

| Goal | Start here |
| --- | --- |
| Check kernel arguments or returns without source | [Transfer the capture's kernel BTF separately](#transfer-kernel-types-without-a-debug-image) |
| Send only the relevant calls | [Generate a trimmed report](#choose-between-find-filter-and-trimming) · [Check what you are sending](viewer.md#share-only-what-you-intend-to-send) |
| Share interval totals, call counts, or p99 without the HTML | [Choose a statistics CSV](viewer.md#choose-a-statistics-csv) |
| Open or send a large directory report | [Use the local viewer](#large-reports-and-the-local-viewer) · [Package the whole sidecar](#share-and-reopen-a-sidecar) |
| Regenerated or replaced a report directory but still see the old report | [Decide whether to refresh the page or restart the viewer](viewer.md#open-an-updated-directory-report) |
| A received report opens but Text or an excerpt isn't available | [Check whether the data was included or failed to load](viewer.md#check-the-received-report-before-relying-on-it) |
| Read a sidecar left on a headless capture machine | [Open it in your browser through SSH forwarding](viewer.md#open-a-remote-sidecar-in-your-local-browser) |
| Share one original record | [Send a line reference](#share-a-text-line) if the recipient has the report, or [copy the row as plain text](#copy-trace-rows-without-sending-the-report) if they don't |
| Send someone to the same call and filter scope | [Share the matching report and Saved views JSON](#hand-off-an-analysis-view) |
| Saving says `Saved views changed in another tab` | [Back up this tab's list and reload before retrying](viewer.md#when-another-tab-changed-saved-views) |
| Saved views do not match and I only have a trimmed report | [Find the call again by task and recorded timestamp](#find-the-same-call-when-you-only-have-a-trimmed-report) |
| The received report says `Text omitted` | [Match the call in Timeline and check what evidence is missing](#match-a-call-when-text-is-omitted) |

### Record your own workload

| Goal | Walkthrough | Requirements |
| --- | --- | --- |
| Trace the kernel without rebuilding the application | [Kernel-only case](capture.md#case-3-kernel-only-recording-without-rebuilding-an-application) | Root and idle tracefs |
| Inspect user calls, arguments, returns and callers | [File copy and UDP](capture.md#case-1-user-file-copying-and-udp-calls) | Instrumentation, debug information and patched uftrace |
| Observe exec → user → kernel → exit in one run | [Mixed capture](capture.md#case-2-same-run-exec--user--kernel--exit) | User requirements plus root and dedicated tracefs |
| Trace a real tool and its dependency | [pigz + zlib](pigz.md) | Git, GCC, Make and binutils; the script pins both upstream commits |

If the recorder refuses to start, begin with the [read-only tracefs checks](capture.md#diagnose-a-tracefs-capture-refusal).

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

## Follow a UDP send from user to kernel

Open the [live mixed report](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html) or the [offline HTML](../sample_mixed.html). Nothing to install. How many bytes did the application ask to send, and did the report link that call to its kernel entry?

1. In **Timeline → Find function**, enter `^dispatch_datagram$` and press Enter. `user args` includes `length=512`, and `user return` also shows `512`. One is the requested length; the other is the recorded return value. `caller site` points into `send_frame`; `recorded address` is the entry address of `dispatch_datagram` itself.
2. Search for `^__x64_sys_sendto$` and press Enter. In **Call stack**, find the user-space `sendto` and the kernel frames below it, separated by the change from `U` to `K`. In a narrow window, choose **Actions → Show call stack**. The kernel side can include an `inline` row; don't count it as a separate recorded syscall.
3. Click **trace lines → line 991**. The highlighted `__x64_sys_sendto` entry in **Text** has an underlined `K` and belongs to PID `9416`. Switch back to **Timeline** and click **line 1350** in the same call's details to see the exit row in **Text** (`return 512`). To see the raw `0x200`, expand **return (BTF) → Original return bits** in the call details.

This verifies the requested length, the recorded call boundary, and the return value. **A return of `512` doesn't by itself prove the peer received the data.** In your own report, only matched kernel entries get this marker. A missing divider can mean the kernel call wasn't recorded or couldn't be matched. To explore timings next, [break down a send syscall in the kernel-only report](#go-from-elapsed-time-to-evidence).

## Find a slow call in a time range

Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html). Start from a time window rather than guessing a function name:

1. In **Timeline → Tools → Select range**, leave **All tracks** selected. Click twice in the chart area below the time ruler, about 10% and 90% across, to open the range summary. For your own trace, use the interval where you observed the slowdown. Use **Start track** and pick the first point on the affected task track if you know which task to inspect.
2. Click the **max** column to see the longest single call first. In the sample, `__x64_sys_sendto` is about **73.43 µs**. Sort by **self** instead to find functions with the most estimated time in their own code across the selected range. In the sample, `ip_rcv_finish` ranks higher on **self** than `__x64_sys_sendto`; the two rankings answer different questions.
3. Sort by **max** again, click the `__x64_sys_sendto` row, then press Enter in **Find function** to open the matching invocation. In your own report there may be several matches: the row fills in a name search, not a time filter, so verify the call's task and timestamp before drawing a conclusion. Inspect **Where the time went**, then [jump to the original record](#go-from-elapsed-time-to-evidence).

Treat the summary as a shortlist, not a diagnosis. Open the full call to verify where its time went.

### Why can calls be zero?

In the same sample, keep **Overhead** off (measured time) and select just the middle of `__x64_sys_sendto`:

1. Open **Timeline → Tools → Go to…**. Keep **Offset from report origin**, enter `830 us` in **Start / center** and `870 us` in **End (optional)**, then click **Go**. This zooms the chart but does not select a range.
2. Open **Tools → Select range**, keep **All tracks**, and click in the chart area below the ruler about one-quarter and three-quarters of the way across. This selects roughly `840–860 µs` from the report origin.
3. Sort by **max** and read the `__x64_sys_sendto` row: **calls** is `0`, **self** is about `239 ns`, **inclusive** is about `20 µs`, and **max** is `73.43 µs`. **Export CSV** lets you check the actual boundaries (`range_start_ns`, `range_end_ns`), which depend on where you click.

The call was already running when the selection began, so there is no new start to count. The overlap contributes estimated time; **max** still describes the entire invocation. The `239 ns` is the call's whole self time (`877 ns`) scaled by the overlap fraction, not an observation of when its own code ran. See [all range metrics](guide.en.md#71-range-summary-shift--drag).

### Why a one-CPU display can export other calls

**Timeline's CPU and depth menus change only the display. The range summary uses the selected interval, tracks, and applied `Filter calls` expression.** Generate this synthetic report in a fresh directory; no capture is needed:

```bash
cat > range-scope.txt <<'EOF'
# tracer: function_graph
  100.000000 |   0) worker-42 |  ..... |   1.000 us    |  start_marker();
  100.000150 |   0) worker-42 |  ..... |               |  root_cpu0() {
  100.000250 |   0) worker-42 |  ..... |   5.000 us    |    nested_cpu0();
  100.000400 |   0) worker-42 |  ..... |  250.000 us   |  } /* root_cpu0 */
  100.000600 |   1) helper-43 |  ..... |  25.000 us    |  peer_cpu1();
  100.001000 |   0) worker-42 |  ..... |   1.000 us    |  end_marker();
EOF
fgreport -P -o range-scope.html range-scope.txt -- --no-config --initial-timeline-range fit
```

1. Open the report, choose **Tools → Select range**, leave **All tracks** selected, and click in the chart area about 10% and 90% across. **Export CSV** in the range summary should include `root_cpu0`, `nested_cpu0`, and `peer_cpu1`, but neither boundary marker.
2. Keep the selection. Set **Tools → Show calls and waits on** to **CPU 0**, and **Call depth** to **Through depth 0**. This hides `peer_cpu1` and `nested_cpu0` in the chart, but the range CSV still has three rows. `scope` is still `all tracks` and `filter` is empty.
3. In **Tools → Filter calls**, apply `cpu:="0"` and export again. The range CSV now contains only the two CPU 0 calls and records the expression in `filter`. `nested_cpu0` still matches even though the depth setting hides it. To summarize only `root_cpu0` in this range, apply `func:^root_cpu0$` instead.

`scope` describes the selected tracks, while `filter` selects calls for the summary. The shared call filter does not change the off-CPU total for those tracks.

### Return to an exported time range

Use the CSV from the example above. Each row repeats the selection's `range_start_ns`, `range_end_ns`, `scope`, `filter`, and `duration_basis`. Keep those columns when handing off the numbers: `scope` is `all tracks` in this example, and `duration_basis` is `measured`. Even then, `self_estimate_ns` and `inclusive_estimate_ns` are estimates for partly overlapping calls.

- **To see the interval again:** Open the same report. In **Tools → Go to…**, choose **Offset from report origin**, not **Recorded timestamp**, and enter the two CSV boundaries as start and end. If a click produced a fractional nanosecond, round to a whole nanosecond for navigation; you can also enter `840 us` and `860 us` to see roughly the same part of this sample. For `time_mode=count`, use the `_units` columns with up to three decimal places and the unit `u`, not `ns`. `compressed` coordinates do not recover elapsed wall-clock time.
- **To restore the exact selection:** **Go to…** only moves the chart; it does not recreate a range summary or apply the CSV's track, filter, or timing settings. With the original range still selected, use **Tools → Saved views… → Save current view**, then [share the view with the matching report](#hand-off-an-analysis-view). This also avoids rounding the exported boundaries back into the chart.

## Go from elapsed time to evidence

Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html). Ask: did this 73-microsecond `sendto` spend most of its time in the syscall's own code?

1. In **Timeline**, enter `^__x64_sys_sendto$` in **Find function** and press Enter. `1 / 1 calls` means the sample has one match.
2. Read **Where the time went** in the details. In the default measured mode, the total is about **73.43 µs**: **877 ns** in its own code, **40.49 µs** in traced callees, and **32.07 µs** in interrupts or softirqs. The whole 73.43 µs is not self time; about 44% is attributed to interrupt work.
3. To verify the evidence, click `line 276` or `line 644` under **trace lines**. **Text** shows the entry or return of the same invocation. The recorded return is `512`; a longer call is not necessarily a failure.

For your own trace, check the report's notes about missing data first. The breakdown uses recorded evidence; it is not complete CPU sampling. **Tracing overhead** is estimated within own code and callee time, not an extra term to add to the total. If you need to explain blocking and wakeups, check whether you recorded [scheduler events](guide.en.md#check-what-was-recorded).

### Compare measured and corrected durations

Back in **Timeline** in the same sample, use **Find function** to select `^__x64_sys_sendto$`. This report already carries a calibration estimate; no new capture is needed.

1. In **Tools → Display**, confirm that the button reads **Overhead: measured**. The call details show **73.43 µs** for **duration** and **877 ns** for **self**.
2. Click the button to switch to **Overhead: subtracted**. The details now show **36.89 µs** and **734 ns**, but the slice doesn't shrink and **Where the time went** still shows **73.43 µs measured**. The breakdown's **21.24 µs** estimate covers only overhead within own code and traced callees, excluding work attributed to interrupts or softirqs. Don't subtract that number from the total again.
3. Leave **subtracted** on and click **trace lines → line 644**. **Text** still shows the recorded return timestamp `218.283057`, duration `73.434 us`, and return value `512`. Cite the original row for measured evidence. If you cite the corrected value, label it an overhead-subtracted estimate, not a measurement from an untraced run.

No **Overhead** control in your report? Check whether it has [a calibration or an explicit overhead estimate](guide.en.md#67-measured-durations-and-overhead-subtraction). Don't reuse the sample's calibration.

### Distinguish distribution statistics from the export scope

Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html). In **Timeline**, clear the shared filter and check that **Tools → Display** shows **Overhead: measured**. Search for `^__x64_sys_recvfrom$` in **Find function**, press Enter to select a call, then choose **Actions → Duration distribution** in the details.

1. The heading shows **2 calls**. The list shows **9.129 µs** and **3.005 µs**, slowest first, and p99 is **9.129 µs**.
2. In **Duration bucket**, select the slower bucket. The list now has only the slower call, but the heading still says **2 calls** and p99 is unchanged. The bucket narrows the list and export, not the sample used for percentiles.
3. Click **Export calls CSV**. Expect one data row with `duration_ns=9129`, `trace_line=645`, and `duration_basis=measured`. The menu rounds the upper limit to `< 9.129 us`, but the CSV's unrounded `bucket_upper_ns` is slightly above `9129`. To check bucket membership, use the CSV's inclusive lower and exclusive upper bounds, not the rounded label.
4. Select **All durations** and export again to get both calls (`trace_line` values `645` and `705`). To change the sample used for percentiles, select a call site or change the shared filter. Choosing a duration bucket alone does not change it.

These two calls demonstrate how the panel works; they don't characterize a production workload's tail. See [Duration distribution](guide.en.md#72-duration-distribution-h) for the other controls.

### Jump to a recorded timestamp

In the same sample, **Text** line 644 shows the return at `218.283057`. To see the interval around that call on the chart:

1. Open **Timeline → Tools → Go to…**. Under **Coordinate basis**, choose **Recorded timestamp** before entering the values. Enter `218.282980` in **Start / center** and `218.283058` in **End (optional)**, then click **Go**. Bare values here are seconds in the recorded clock, not a calendar time.
2. The same interval in **Offset from report origin** is `815 us` to `893 us`. Don't paste the raw timestamps into that mode: a bare value there is read as nanoseconds. Both forms move the viewport, not the current selection. To select a call, click its slice or use **Find function**.

If the dialog doesn't offer **Recorded timestamp**, [check the coordinate mode](guide.en.md#610-precise-positioning-go-to). If you already have the function's Text row, use `Alt+Enter` on that row instead of converting its timestamp.

### Open a report at a specific interval

To send a report that opens at the problem interval but preserves the surrounding context, use `--initial-timeline-range`, not `--time-range`. Run from the repository root:

```bash
fgreport -P -o sendto-focused.html samples/sample_io.txt -- --no-config --initial-timeline-range 218.283005:218.283025
```

Open `sendto-focused.html`. It opens on **Timeline**, zoomed to 20 µs in the middle of `sendto`, but keeps all 485 recorded calls and **Text**. Click **Fit trace**, then use **Find function** to search for `^__x64_sys_recvfrom$`: both calls outside the starting viewport are still there. The opening viewport is not a range-summary selection and does not reduce the data you share.

Enter both endpoints as **absolute timestamps in the recorded clock**. Values without units are seconds. Don't paste `range_start_ns` and `range_end_ns` directly from a range CSV; those are offsets from the report origin. If Timeline has no shared absolute clock, use `fit` for the default overview rather than supplying an absolute interval.

### Generate a smaller report from a range

**The browser's range summary includes time where a call overlaps the selection; `--time-range` keeps whole call trees based on when their root starts.** In this sample, `sendto` enters at `218.282983` and returns at `218.283057`. The range from `218.283005` to `218.283025` overlaps the call in the browser summary, but trimming to that range drops the call entirely.

From the repository root, run both commands. Keep the same end time and move only the start to before the call's entry:

```bash
fgreport -P -o sendto-middle.html samples/sample_io.txt -- --no-config --time-range 218.283005:218.283025
fgreport -P -o sendto-with-entry.html samples/sample_io.txt -- --no-config --time-range 218.282980:218.283025
```

The first report has no calls and no Timeline. The second keeps `sendto` and its children; **Text** still shows the return at `218.283057`, past the trim's end. For your own trace, check the root call's entry through **trace lines** in the original report, then use the recorded clock's timestamps to trim **the same original recording**. If you only want to see one interval in the current report, use **Go to…** instead of trimming.

#### Why trimming doesn't work without timestamps

**A duration is not a timestamp.** This recording has call durations of `5 µs` and `3 µs`, but it does not say when either call began. Run the example in a fresh directory; no tracing permissions are needed:

```bash
cat > untimed.txt <<'EOF'
# tracer: function_graph
  0) worker-42 |   5.000 us    |  first_job();
  0) worker-42 |   3.000 us    |  second_job();
EOF
fgreport -P -o untimed-trim.html untimed.txt -- --no-config --time-range +1ms:+2ms
fgreport -P -o untimed-absolute.html untimed.txt -- --no-config --initial-timeline-range 100:101
fgreport -P -o untimed-fit.html untimed.txt -- --no-config --initial-timeline-range fit
fgreport -P -o untimed-tree.html untimed.txt -- --no-config --graph '^second_job$'
```

- **`untimed-trim.html`:** The terminal reports `kept 3 of 3 lines`, including the header. In Timeline's **Find function**, `^first_job$` and `^second_job$` each match once. `--time-range` does not exclude roots with no entry timestamp; other filters still apply.
- **`untimed-absolute.html` and `untimed-fit.html`:** The former warns `initial Timeline range requires a shared absolute trace clock` and falls back to the overview. Both open directly on Timeline. `compressed time (no timestamps)` means calls in a task are laid out back-to-back by duration, not that there was no gap between them.
- **`untimed-tree.html`:** To narrow the report to a call tree, filter by function instead. Timeline and Text retain only the `second_job` call.

To jump or trim by recorded time, get the original recording with entry timestamps. If you can capture again, [check `funcgraph-abstime`](guide.en.md#33-what-each-option-contributes). You cannot recover missing timestamps from the compressed coordinates.

## A call-site offset without a source position

From the checkout root, generate a report from `samples/sample_io.txt` without a kernel image. No new capture or root access is needed:

```bash
fgreport -P -o kernel-address-only.html samples/sample_io.txt -- --no-config
```

1. In `kernel-address-only.html`, enter `^filemap_get_pages$` in **Timeline → Find function** and press Enter. The **caller site** is `filemap_read+0xd9/0x370` with no `file:line`, and **Call stack** says `Source unavailable`.
2. Click **trace lines → line 40** to open **Text**. The entry ends with `/* <-filemap_read+0xd9/0x370 */`, evidence that this invocation has a recorded return address. The hexadecimal pointers in its arguments are not call sites.
3. Open the [report with source](../sample.html) and find the same call. It still belongs to `demo_io-613` and starts on line 40. The **caller site** now includes `mm/filemap.c:2853`. Scroll down to **Call site source** and expand it if collapsed. Its `+0xd8` is the byte before the return address, used for source lookup. It is not a different trace record or necessarily the start of the call instruction.

For your own trace, check the original entry first. **Caller `symbol+offset/size` but no `file:line`:** [check the matching debug image and line table](guide.en.md#check-the-kernel-image-and-line-table) before recording again. **No usable return address for this call:** a source tree alone cannot recover the calling line. If you need that evidence, [check `funcgraph-retaddr`](guide.en.md#33-what-each-option-contributes) when recording again. **A line number but no excerpt:** [check source inputs or report resources](viewer.md#if-you-see-a-line-number-but-no-source-code).

## Read a shared inline context

Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html) or the [offline HTML](../sample.html). Does one `new_sync_read` frame mean that the nested read calls were merged?

1. In **Timeline**, turn on **Inline**, then enter `^filemap_read$` in **Find function** and press Enter.
2. Read **Call stack** (expand it if collapsed). `new_sync_read` appears once, but `ext4_file_read_iter`, `generic_file_read_iter`, and `filemap_read` are all still listed as recorded calls.
3. Keep `filemap_read` selected and turn **Inline** off. The extra slice disappears from the chart, but `new_sync_read` remains in **Call stack**, alongside the same three recorded calls. Turn **Inline** back on to restore the slice. The switch changes the chart, not the recorded calls or their source context.
4. Check **Shared return-site source** in the details. The repeated recorded return site reuses a single inline source context. [Compare both reports](#use-text-to-distinguish-a-shared-return-site-from-a-tail-jump) to see which evidence is about the source and which is about the jump.

Try `^new_sync_read$` in **Find function**: it shows `0 calls` in this sample even though `new_sync_read` is in the stack. Find searches recorded calls, not inline frames. Search for `^filemap_read$` again to return to the shared stack.

Inline slices span the traced calls they enclose, not the full execution of the inlined code. If a slice is too narrow for its name, zoom in or hover rather than counting visible labels. If your own report has no **Inline** control, check [source and inline evidence](guide.en.md#check-source-and-types).

### Use Text to distinguish a shared return site from a tail jump

In both reports below, use **Find function** to select `^filemap_read$`. Check the details, then click the call's line number to jump to **Text** and read the two entry lines immediately above it:

| Report | Where to look | What you can verify |
| --- | --- | --- |
| [Kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html) | **line 39**, then lines 37–39 | Three different entries record `vfs_read+0x208/0x330`. The details also show **tail jump (static)**: an instruction in the supplied binary jumps from `generic_file_read_iter` to `filemap_read`. The trace did not record this branch executing. |
| [Mixed sample](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html) | **line 83**, then lines 81–83 | Again there are three entries, one return site and one shared inline context, but no static jump badge. A missing badge does not rule out a tail call. |

In your own report, **use the recorded entries to distinguish calls and the shared return site to explain why the source context appears once**. Neither proves that a tail jump executed. To inspect the binary separately, see [optional static tail-call evidence](guide.en.md#optional-static-tail-call-evidence).

In KernelShark, [use **Original events → Entry event** to do the same check](../integrations/kernelshark/preview-guide.en.md#check-apparent-duplicates-against-the-recorded-calls).

### Export a stack with inline context

With **Inline** on and `filemap_read` selected, click **Export stack CSV** next to **Call stack**. The exported stack has these four consecutive rows:

| `function` | `kind` | `trace_line` in the kernel-only sample | `trace_line` in the mixed sample |
| --- | --- | --- | --- |
| `new_sync_read` | `inline` | blank | blank |
| `ext4_file_read_iter` | `traced` | `37` | `81` |
| `generic_file_read_iter` | `traced` | `38` | `82` |
| `filemap_read` | `traced` | `39` | `83` |

Turn **Inline** off and export the same selected call again. The inline row and the three recorded rows are identical: **Export stack CSV** exports call context, not just the slices currently visible on the chart.

The inline row points to `fs/read_write.c:493` in `source_file` and `source_line`. Its `recorded_slice_index` is blank because it has no recorded entry. Blank `duration_ns` and `self_ns` mean “not measured,” not zero. The three traced rows all have `call_site=vfs_read+0x208/0x330`, but each has a different `trace_line`. Open those lines in **Text** in the **same report** to verify the entries. `source_line` locates code; `trace_line` locates a recording row.

To check **which call supplies the shared source**, compare two columns in those three traced rows:

- `source_context_owner_slice_index` matches the `recorded_slice_index` of `ext4_file_read_iter` in all three rows. Use the indices from the **same CSV**; they are not trace line numbers.
- `source_context_basis` is `recorded_return_site` for `ext4_file_read_iter` and `shared_recorded_return_site` for the other two. This explains the reused source context, not a merge of recorded calls.

For `filemap_read`, only the kernel-only sample has `relationship=tail_jump_evidence` with `relationship_basis=supplied_binary_static`. That is separate evidence from the owner column. It says the supplied binary contains a jump, not that the trace observed it executing.

When handing off the CSV, identify which report it came from and which call you selected. Review columns such as `args`, `pid`, and `source_url` before sending it. The recipient can [verify the entry and return without recreating your Timeline view](#verify-a-csv-row-in-text).

## Read an off-CPU wait

Open the [mixed sample](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html). Did the worker wait about 240 ms because it was runnable but could not get CPU time?

1. In **Timeline**, click **Fit trace**, then open **Tools → Tasks**. Click **Show** for `kworker/7:0` (PID `9405`). This brings its track into view and zooms to that task's recorded span.
2. Click the middle of the long shaded bar below the `kworker/7:0` track label. The **Wait chain** header shows **Switch-out → wakeup** and a whole wait of **239.9 ms**. If the bar is missing, verify that **Off-CPU** is enabled in **Tools**.
3. In the first row, check **wake latency** and **run again on** (select **All columns** if needed): **14.69 µs**, **CPU 7**. The waker column shows `demo_mixed` in **softirq** context, not proof that its application code directly woke the worker. Almost all the 239.9 ms was *before* the worker became runnable; only the 14.69 µs was spent runnable before it ran again.

To check the arithmetic, use **Export chain CSV**. On the `link_kind=selected` row, `wait_end_ns − ready_time_ns` is `347566289 − 347551604 = 14685 ns`. Do not subtract `wake_time_ns` instead: here it marks the earlier `sched_waking` request, not the `sched_wakeup` runnable boundary. See [Wait chain](guide.en.md#75-wait-chain-click-an-off-cpu-segment) for how to handle blank or zero latency in your own exports.

**Contrast with a task that was already runnable.** Use **Tools → Tasks → Show** for `demo_mixed` (PID `9416`). Open **Tools → Go to…** and enter `107.60 ms` and `107.68 ms` as offsets from the report origin. Click the **Preempted** segment on that track (hover to check the label). It shows **24.82 µs**, state `R+`, and a return to **CPU 7**, but no wake latency. The task was runnable at switch-out; this is not another example of a task sleeping until it received a wake request.

### Verify the wait in Text

In a report generated with replay support, open **Wait chain → Replay wait** and use **Open line … in Text** on each of the four steps. Select **Runnable → Zoom to phase** to enlarge the final **14.69 µs** of runnable wait.

Switch to **Text** in the same mixed sample. If needed, change **Events: hidden** to **Events: shown** and clear any applied **Filter**. Replace the `#…` at the end of the report address with `#L22`, or append it if there is none. This takes you to the first of three consecutive events at the end of the long wait. Use `#L11` to jump back to the switch-out.

| Text line | Recorded time (s) | What to check |
| --- | --- | --- |
| 11 | `88350.920207175` | `sched_switch`: `prev_pid=9405` and `prev_state=I`; the worker leaves the CPU. |
| 22 | `88351.160092216` | `sched_waking`: `pid=9405`; a wake request is recorded. |
| 23 | `88351.160109750` | `sched_wakeup`: `pid=9405`; the worker is recorded as runnable. |
| 24 | `88351.160124435` | `sched_switch`: `next_pid=9405`; the worker runs again on CPU 7. |

Line 24 minus line 23 is **14.685 µs**, as in **Wait chain**. Line 24 minus line 22 is **32.219 µs**, not the runnable delay. Text shows recorded timestamps, whereas the CSV above uses nanoseconds relative to the report origin. Subtract times in the same coordinate system.

For your own trace, use **Event type** to focus on these scheduling events, then check `pid`, `prev_pid` and `next_pid` in the event payload. The PID column on the left need not be the affected task: lines 22–24 show `9416` there. Filtering that column to `9405` keeps the switch-out but hides the other three pieces of evidence.

#### Find wakeups by event name

In the same mixed sample, make sure **Text** shows **Events: shown**. Open **Filter** if needed, enter `event:="sched:sched_wakeup"`, and click **Apply**. The result contains seven wakeups, including line 23: the PID column shows `9416`, while the payload identifies the target as `pid=9405`. This query does not match the `sched_waking` request on line 22.

Add `AND pid:="9405"` and click **Apply** again. The result is empty because `pid:` matches the recorded PID column, not the event payload. Click **Clear** to inspect lines 22–24 together again. In a large report, the same filter works in **Windowed Text** without switching to **Full Text**. A browser Find that misses unmounted rows does not show that the event was absent from the capture.

If the input is a trace-cmd `.dat` and you need a smaller report, [focus on one PID while keeping the scheduling evidence](raw-input.md#keep-wait-evidence-when-focusing-on-one-pid). This is different from the Text `pid:` filter.

### When a wait has no recorded end

In the same mixed sample, open **Timeline → Tools → Tasks** and click **Show** for `ksoftirqd/7` (PID `54`). Close the Tasks panel to leave more room for the chart. On that task's track, hover over the longer, right-hand wait and check for **resume not recorded**, then click it. **Wait chain** shows **≥ 416.9 ms**, not a completed wait of 416.9 ms.

In **Export chain CSV**, `wait_start_ns=287937036` is the recorded switch-out. `waited_ns=416903701` is the extent from that point to the report boundary; `end_status=trace_end_lower_bound` explains why `wait_end_ns`, `resume_cpu` and `wake_latency_ns` are blank. The report contains `sched_switch` events, but no matching switch back for **this** wait. An event count in **Text → Event type** cannot establish that the specific resume was recorded.

For your own trace, check the selected capture scope and any lost-record warnings before treating the extent as a minimum actual wait. Don't use the report boundary as a resume timestamp or interpret a blank latency as zero. See [how to check the recorded scheduling evidence](guide.en.md#check-what-was-recorded).

## Find a task with no recorded calls

Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html) or the [offline HTML](../sample.html). A task can have scheduling records even if it has no function slices.

1. In **Timeline → Tools → Tasks**, click **Reset** to clear the task list's conditions. On a narrow screen, open **Filters** first. Enter `bash` in **Find**. It matches both `bash 552` and `demo_io 613`: Tasks searches recorded old names as well as current names. Use the PID to distinguish the rows.
2. Turn on **Matching calls only**. `bash 552` disappears. Turn it off again, search for `552`, and check the row: **calls** is `0`, but **runs** is `1`. Click **Show** to reveal and fit that task's track. No function will be selected; the count is for calls in this report, not calls the task executed on the machine.
3. Switch to **Text**, turn on **Events: shown** if needed, and append `#L738` to the report address. At `218.283234` on CPU 1, `sched_switch` has `next_pid=552`. The PID on the left is `0` because the row records a switch *from* idle. The event payload, not the left-hand PID, identifies the task that resumed.

For your own trace, use the thread ID from the same recording. If Tasks still has no row after **Reset**, check the original events and any `--pid`, CPU, or time restriction used to generate the report. For a `.dat`, [look for the event in the original buffer](raw-input.md#check-for-an-event-in-the-original-recording). Clearing a browser filter cannot restore records excluded during generation.

## Check the evidence on a CPU track

A CPU track shows scheduling or CPU-tagged observations, while a call slice uses its entry and return boundaries. Start by checking a switch-in in the mixed report ([online](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html) or [offline HTML](../sample_mixed.html)):

1. In **Timeline → Tools → Go to…**, use offsets from the report start and enter `430.70 ms` to `431.30 ms`. Hover in the middle of the **CPU 4** row at the top, under **CPUs**. The tooltip shows **demo_mixed 9416**, **recorded on CPU 4**, and a start at about `430.6 ms`.
2. Click the segment. It opens **Tasks** scoped to that task and keeps the time range. No recorded call overlaps that time, so it does not select `main`. The CPU segment starts before the recorded function entry.
3. Switch to **Text** and use `#L31` at the end of the same report address. The `sched_switch` at `88351.243153487` is on CPU 4; `next_pid=9416` in the payload identifies the task switched in. **Recorded on CPU** does not guarantee a matching switch event at both ends of each bar. Check the actual events before treating either edge as a scheduling boundary.

**Compare with a trace that has only CPU tags.** From the checkout root, generate a report from the saved test input. No new capture or kernel image is needed:

```bash
fgreport -P -o cpu-observed.html tests/data/vm72_full.txt -- --no-config
```

Open `cpu-observed.html`, use **Go to…** to view `50 us` to `150 us`, and hover in the middle of the CPU 4 row. The tooltip shows **bash 736** and an **observation span on CPU 4** of about `198.2 µs` from **first observed** to **last observed**. That is the span covered by CPU-tagged records, not proof of continuous running time, task start, or task exit.

### Check a call that crosses CPUs

Run this synthetic example in a fresh working directory. `handle_job` enters on CPU 0; its child `resume_job` and its matching return are on CPU 1, with no scheduler events in between. `after_job` is a separate root call that starts later on CPU 1:

```bash
cat > migrated-call.txt <<'EOF'
# tracer: function_graph
  100.000000 |   0) worker-42 |  ..... |               |  handle_job() {
  100.000250 |   1) worker-42 |  ..... |   2.000 us    |    resume_job();
  100.000500 |   1) worker-42 |  ..... |  500.000 us   |  } /* handle_job */
  100.000550 |   1) worker-42 |  ..... |   1.000 us    |  after_job();
EOF
fgreport -P --report-mode single -o migrated-call.html migrated-call.txt -- --no-config
```

1. In **Timeline → Tools**, set **Color** to **CPU**. Find `^handle_job$` in **Find function** and press Enter. The details show `worker 42 on CPU 0`: that's the recorded entry CPU, not where the whole `500 µs` ran.
2. Under **trace lines**, check line 2 for the entry and line 4 for the return. Both are PID `42`; their CPU columns are `0` and `1`. The endpoints differ, but these lines cannot tell you when the task switched in on CPU 1, whether it moved again in between, or how long it ran on either CPU.
3. Back in the Timeline, set **Tools → Show calls and waits on** to **CPU 1**. Find can still match `resume_job` and `after_job`, but not `handle_job`: this display setting uses each call's entry CPU and each wait's switch-out CPU, not the return or resume CPU. Switch back to **All CPUs** to find `handle_job` again without regenerating the report.

**Compare conversion-time trimming with the initial display.** In the same directory, generate two more reports from the same input:

```bash
fgreport -P --report-mode single -o cpu-entry-0.html migrated-call.txt -- --no-config --cpu 0
fgreport -P --report-mode single -o cpu-display-0.html migrated-call.txt -- --no-config --initial-timeline-cpu 0
```

- `cpu-entry-0.html` trims by the root call's entry CPU. Timeline still contains `handle_job` and its child `resume_job` on CPU 1; Text still has the return on CPU 1 at line 4. `after_job` is not in this report, and selecting **All CPUs** cannot bring it back.
- `cpu-display-0.html` only opens Timeline on **CPU 0**. `resume_job` and `after_job` are hidden initially, but both records are still in Text. Switch back to **All CPUs** to find them in Timeline. The analysis data has not been trimmed.

To identify switch-out and resume times, match the task ID against `prev_pid` and `next_pid` in the Text `sched_switch` records and read each event's CPU column. A matched wait also shows `CPU … → CPU …` on hover. With call records alone, don't use slice colors or widths to estimate time spent executing on each CPU.

## Distinguish lifecycle events from function duration

From the checkout root, read the [synthetic JSONL sample](../samples/sample_lifecycle.jsonl). No uftrace, root, or kernel image is needed:

```bash
fgreport -P -o lifecycle.html samples/sample_lifecycle.jsonl -- --no-config
```

1. Open `lifecycle.html`. In **Timeline** click **Fit trace**, then open **Tools → Exec / exit**. Check the TID in **Task**: `4200` has an exec at `+0 ns` and an exit at `+1.500 ms`. The exit at `+900.0 us` belongs to `4201`, so don't pair it with the exec for `4200`.
2. Click **line 7** in the last row's **Text** column and verify `pid=4200` in the `sched_process_exit` payload. Alternatively, use **Export CSV** and subtract `trace_time_ns` for the two rows with `pid=4200`: `1500000 − 0 = 1500000 ns` (**1.5 ms**). Don't pair different threads or subtract a `timestamp_ns` from a `trace_time_ns`.
3. Return to **Timeline**, enter `^main$` in **Find function**, and press Enter. `main` starts at `+200.0 us` and its measured duration is **600.0 µs**, not **1.5 ms**.

`exec` marks the installed image and `exit` marks the thread exiting. The difference excludes time before exec and is neither time to final reap nor CPU time. In your own recording, verify that both rows belong to the same run; don't infer a missing endpoint. Interpret `main` on the same axis as the two kernel events only if the user and kernel clocks are aligned. If the CSV says `clock_aligned=false`, don't subtract timestamps across those clocks.

## Check a call with no recorded exit

**A dotted right edge means the call has no recorded exit. It is not a measured return time.** Try this synthetic trace in an empty directory. It needs only `fgreport` and a browser, not a new capture or a kernel image.

```bash
cat > missing-return.txt <<'EOF'
# tracer: function_graph
  1.000020 |  0) worker-42 |  20.000 us |  finished();
  1.000040 |  0) worker-42 |               |  no_return_record() {
  1.000100 |  0) worker-42 |  10.000 us |    inner_step();
CPU:0 [LOST 7 EVENTS]
EOF
fgreport -P -o missing-return.html missing-return.txt -- --no-config
sed '/^CPU:/d' missing-return.txt > without-loss-note.txt
fgreport -P -o without-loss-note.html without-loss-note.txt -- --no-config
```

1. Open `missing-return.html` in **Timeline**. Search for `^no_return_record$` in **Find function** and press Enter. The details show **no exit**; **trace lines** links to the opening row, not a return. Search for `^finished$` to compare: its single Text row contains a complete call and a recorded `20.000 us` duration.
2. Open **Notes** in the Timeline toolbar. `1 "LOST EVENTS" record(s)` counts **markers**, not events. In **Text**, `CPU:0 [LOST 7 EVENTS]` gives the CPU and the reported number of lost events. It does not identify which records were lost or prove that this call's exit was among them.
3. In `without-loss-note.html`, search for `^no_return_record$` again. **no exit** is still there, even though **Notes** has no `LOST EVENTS` warning. No warning is not proof that every call completed inside the recorded window.

**On your own trace:** Don't cite the visible slice width as a completed latency or use it to confirm a regression. Check the original entry and return rows, the capture's loss warnings, and whether the call started or ended outside the capture window. If you need a measured duration, record a short run that covers the entire operation. If records were lost, narrow the capture to the relevant workload or increase the per-CPU buffer (`-b KB`). See [Capture options](guide.en.md#31-with-fgcapture-recommended).

## Distinguish critical sections from reschedule windows

Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html). It has a **34 µs** preemption-disabled interval and a **3 µs** reschedule window. Check the tasks and times before assuming one delayed the other.

1. In **Timeline → Tools → Analyze → Critical sections**, choose **preempt off (11)** and sort by **duration** descending. The longest row is **34.00 µs** for `demo_io` (PID `613`), with `__local_bh_enable_ip` in both boundary columns. Click the duration link at the left to locate the interval on the chart. `ip_rcv_finish` tops **top self (est.)** because it has the largest estimated self time in the interval, not because it disabled preemption.
2. Click **Export CSV** in Critical sections. The row's `start_line=464` and `end_line=629` refer to the original **Text** rows. Switch to **Text**, then add `#L464` or `#L629` to the report address (replace any existing `#…`). Line 464 is the `do_softirq` entry; line 629 is the `__local_bh_enable_ip` return. These are the observed boundaries, not the instructions that disabled or enabled preemption.
3. Return to **Timeline → Tools → Analyze → Scheduling latency** and sort by **start** ascending. The first row is **idle on CPU 6**. It starts **10 µs** from the report origin, lasts **3 µs**, and says `flag cleared` under **ended by**. Its **top self (est.)** is `—`: no function self time was attributed to the window, but the window is not zero length. This is not the `demo_io` critical section at **856 µs**. To check for a task switch at the end, inspect `sched_wakeup` with flag `N` on **Text** line 19 and `sched_switch` on line 20. `flag cleared` does not mean that no switch occurred.

**On your own trace:** Match the task, CPU and time before checking for overlap, then verify the recorded flags and scheduler events. Overlap alone does not prove cause. A reschedule window starts when `need-resched` is observed; it is not [the time a woken task waited for a CPU](#read-an-off-cpu-wait). See [Critical sections](guide.en.md#73-critical-sections-sections) and [Scheduling latency](guide.en.md#76-scheduling-latency-sched-latency).

### Check windows before and after filtering

Keep the same report open. **Scheduling latency** shows two reschedule windows. Apply `func:^ip_rcv_finish$` under **Tools → Filter calls**. The panel now says **0 need-resched windows**, and **Export CSV** is disabled. The original windows are still in the report; neither window overlaps a matching call on its own task track.

1. Leave the filter on. Open **Tools → Analyze → Critical sections → preempt off (1)** and click **Export CSV**. The remaining interval still has `start_ns=856000`, `end_ns=890000`, and `window_duration_ns=34000`. `top_1_function` is still `ip_rcv_finish`, but the previous runner-up, `process_backlog`, is no longer counted. Filtering changes **which windows are shown and which calls contribute estimated self time**; it does not shorten a window.
2. Click **Clear** under **Tools → Filter calls** and return to **Scheduling latency**. Both windows return. The idle window on CPU 6 is still **3 µs**, even without a **top self (est.)** entry. To locate a function without hiding scheduling windows, use **Find function** instead of applying a shared filter.

## Trace a return to its caller

Open the [mixed sample](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html). The second receive returned `-1`. Did that make the whole operation fail?

1. Open **Timeline → Tools → Analyze → Errors**. Use **Errors** under **Analyze**, not the toggle of the same name under **Overlay**. The one group is `recvfrom → udp_recvmsg → -11 EAGAIN`, with `count` and `to user` both `1`. Click the row to locate `udp_recvmsg`, the first traced call that returned this error. `to user` means the return reached the syscall boundary, not that the application left it unhandled.
2. Enter `^__x64_sys_recvfrom$` in **Find function** and press Enter to visit the two calls in turn. The first returns `512`; the second returns `-11 EAGAIN`, and **Error chain** shows five kernel frames. In the second call, click **trace lines → line 1475** to verify the original `return -11` from `__x64_sys_recvfrom` in **Text**.
3. Return to **Timeline**, search for `^receive_frame$`, and press Enter twice to reach the second call (`2 / 2 calls`). Its details show `flags=64`, `user return -1`, and call site `demo_mixed.c:49`. Scroll to **User call site source**: the caller passes `MSG_DONTWAIT` and treats `-1` together with `errno == EAGAIN` as success. Click **Parent** and verify that the recorded return from `exchange_loopback` is `0`.

The trace records the kernel's `-11` and the user function's `-1`, not user-space `errno` directly. The call site's code and the caller's recorded return show why this is an expected path. In your own trace, check that return values and the relevant callers were recorded; `unknown` in **Errors** does not mean handled. See the [Errors field reference](guide.en.md#74-error-summary-errors).

## Choose between Find, Filter and trimming

Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html). Find the two `recvfrom` calls, narrow the report to their call trees, then check how to get the other calls back.

1. **Navigate only:** Enter `^__x64_sys_recvfrom$` in **Timeline → Find function** and press Enter. `1 / 2 calls` selects the first match; the header still says `485 recorded calls`. Find does not narrow Text or analysis.
2. **Filter to a function or its call trees:** In **Tools → Filter calls**, enter `func:^__x64_sys_recvfrom$` and click **Apply**. The status shows `2 of 485 calls`. In **Text**, you can see both entries and returns, but not their `udp_recvmsg` children. Return to Timeline and apply `graph:^__x64_sys_recvfrom$` instead. The status shows `58 of 485 calls`; Text now includes the children within the matching trees. Timeline dims unmatched calls and can still show call-stack context.
3. **Restore hidden calls:** With the filter in effect, search for `^__x64_sys_sendto$` in **Find function**. It shows `0 calls`. Click **Clear** under **Tools → Filter calls**; the same search finds the one matching call again. A zero count can mean no matches within the current filter, not that the call was never recorded.
4. **Check the recorded name:** With the filter cleared, `^inet_addr_hash$` also shows `0 calls`, but `inet_addr_hash` finds one call. In the call details, open **Actions → Show recorded symbol**: the recorded name is `inet_addr_hash.isra.0`, even though the label omits the suffix. To match only that name, use `^inet_addr_hash\.isra\.0$`.

**To save a smaller HTML file**, run this from the repository root and keep the original trace:

```bash
fgreport -P -o recv-only.html samples/sample_io.txt -- --no-config --graph '^__x64_sys_recvfrom$'
```

The header of `recv-only.html` says `58 recorded calls`, not `58 of 485 calls`. Clearing the filter cannot bring `sendto` back: it was not written to this report. Trimming at generation works with ftrace text and decoded trace-cmd containers; for uftrace directories and JSONL, use the browser filter. To change only the opening view, see the [viewport example](#open-a-report-at-a-specific-interval).

### Keep calls and events in one filter

Open the [mixed sample](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html), switch to **Text**, and check that **Events: shown** is on. Open **Filter**, enter each query in turn, and click **Apply**:

| Query | Expected result |
| --- | --- |
| `func:^__x64_sys_recvfrom$ AND event:="sched:sched_switch"` | 0 rows. This asks for one row to be both a function record and a scheduler event. |
| `func:^__x64_sys_recvfrom$ OR event:="sched:sched_switch"` | 18 rows: the entry and return of each of two calls, plus 14 switch events. |
| `(func:^__x64_sys_recvfrom$ OR event:="sched:sched_switch") AND cpu:="7"` | 8 rows, all switch events recorded on CPU 7. Both calls' entries and returns were recorded on CPU 4. The parentheses apply the CPU condition to both kinds of records. |

Apply the second query again, switch to **Timeline**, and press Enter in **Find function** with `^__x64_sys_recvfrom$`. The status is **1 / 2 calls**, not 18 calls: Text counts rows, while Timeline finds calls. The switch events provide context; they aren't all related to `recvfrom`. To check a specific task, read [`prev_pid` and `next_pid` in the event payload](#verify-the-wait-in-text), not just the PID column.

### Reveal an entry line hidden by a filter

Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html). This time, find the `recvfrom` that returned an error, then check both recorded lines for that call.

1. In **Timeline → Tools → Filter calls**, apply `ret:all AND func:^__x64_sys_recvfrom$`. The status shows `1 of 485 calls`. Enter `^__x64_sys_recvfrom$` in **Find function** and press Enter to select the only match.
2. Under **trace lines** in the call details, click **line 731** and check `ret=-11` in **Text**. Click **Return to Timeline**, then **line 705**. Text says `Line 705 is hidden by the current filter`. The call matches because of its error return; the entry line itself does not match.
3. Click **Return to Timeline**, then **Tools → Filter calls → Clear**. Find now shows `2 / 2 calls`, and the second call is still selected. Click **line 705** again to read the recorded entry. There is no need to run Find again or press Enter.

When you see `hidden by the current filter`, clear or edit the shared filter before regenerating the report. If the [data still appears to be missing](guide.en.md#find-where-the-data-is-missing), check how the report was generated and what the original trace contains.

## Try the installed wheel with a sample

Activate the virtual environment, then run this in Bash. No checkout is needed. It copies [the raw `sample_io.txt` file](https://raw.githubusercontent.com/pengdonglin137/FuncGraph/master/samples/sample_io.txt) if it is already in your current directory, or downloads it with `curl` otherwise. Each run keeps the sample and report in a new directory without replacing older files:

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

## Offline replay

Use the FuncGraph source archive (`funcgraph-VERSION.tar.gz` from Releases) or a
checkout. Both contain the sample recordings and two ready-made reports. To
read them offline, open `sample.html` or `sample_mixed.html` directly in a
browser; no Python, recorder, or server is needed.

To regenerate the reports, install the CLI and run these commands from the
extracted archive or checkout root. Installing a wheel alone does not put
`samples/` in your current directory.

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

### Save a report for one task

In `kernel.html`, select CPU 6 in **Text → Filter → cpu** to find `demo_io` (PID 613). Save a second report with just that task's `read` call trees. The first command previews the conversion; the second writes the file:

```bash
fgreport -P -n -o build/examples/task.html samples/sample_io.txt -- --no-config --pid 613 --graph '^__x64_sys_read$'
fgreport -P -o build/examples/task.html samples/sample_io.txt -- --no-config --pid 613 --graph '^__x64_sys_read$'
```

### Shorter commands and comparison with fgreport

```bash
fgreport -P samples/sample_mixed.jsonl -o build/examples/mixed-wrapper.html -- \
    --no-config --user-src "$PWD/samples"
fgreport -P -c samples/sample_io.txt samples/sample_io_slow.txt \
    -o build/examples/compare.html -- --no-config
```

`-P` skips kernel preset selection. Options after `--` go to `funcgraph`: put
`--user-src` there, and use `--no-config` to stop the converter from loading INI
settings. `fgreport` itself still reads its INI; if parsing fails, [run the
converter directly](guide.en.md#if-the-config-file-cannot-be-parsed).
Compare uses `sample_io.txt` as the baseline and
`sample_io_slow.txt` as the current trace. Different kernels and recording overhead
make these an interaction demo, not evidence of a performance regression.

### Read calls and durations in Compare

1. Open the [ready-made comparison](https://pengdonglin137.github.io/FuncGraph/sample_compare.html) in your browser, or use `build/examples/compare.html` from the preceding example. Select **Compare**, filter function names with `^__x64_sys_read$`, and press Enter. In a narrow window, expand **Filters** first.
2. Keep **subtract tracing overhead** off. **Calls** is `1` on both sides. **Self time** rises from `529 ns` to `1.00 µs` (`+471 ns`), but **Inclusive** drops from `6.02 µs` to `5.84 µs` (`−182 ns`). If there is a metric menu, use it to switch between the columns.
3. Now filter for `^__mark_inode_dirty$`. **Calls** rises from `1` to `2` and **Inclusive** from `21.8 µs` to `23.3 µs`. But **Mean incl** drops from `21.8 µs` to `11.6 µs`: there is more accumulated time, not a higher average cost per observed call.

These historical samples teach how to read the columns, not how to attribute a change. For your own data, [check that the two runs are comparable](guide.en.md#check-whether-the-runs-are-comparable) before drawing conclusions.

### Tell two same-named recordings apart

Compare shows the input filenames without their directories, so `before/trace.dat` and
`after/trace.dat` both appear as `trace.dat`. To make the direction clear without renaming
or copying either recording, run this from the directory containing `before/` and `after/`:

```bash
(
  set -eu
  trace=trace.dat
  labels=$(mktemp -d)
  trap 'rm -rf -- "$labels"' EXIT
  ln -s -- "$PWD/before/$trace" "$labels/base-$trace"
  ln -s -- "$PWD/after/$trace" "$labels/current-$trace"
  funcgraph --no-config --timeline --enable-fold --filter \
      --compare "$labels/base-$trace" --output compare-named.html "$labels/current-$trace"
)
```

Open **Compare** in `compare-named.html`. The header reads `base-trace.dat → current-trace.dat`,
and `Δ` is Current minus Base. The temporary links are removed when the command exits;
the HTML does not need them. If both files are `trace.dat.gz`, set `trace=trace.dat.gz`
so the links keep the compression suffix. Clear labels identify the sides; they do not
make the recordings comparable. For two uftrace directories, use the
[baseline export workflow](uftrace.md#compare-two-uftrace-recording-directories) instead.

### When a zero delta hides a change in the median

**Compare's `changed only` does not compare percentiles.** Run this synthetic example in a fresh directory. Both inputs contain five `work` calls, with the same total and maximum duration but different individual durations. No capture is needed:

```bash
(
  set -eu
  make_trace() {
    printf '# tracer: function_graph\n'
    printf '  0) worker-42 |  %s us  |  work();\n' "$@"
  }
  make_trace 1.000 1.000 4.000 4.000 10.000 > base.txt
  make_trace 1.000 2.000 2.000 5.000 10.000 > current.txt
  fgreport -P -c base.txt -o compare-median.html current.txt -- --no-config --export current.csv
  fgreport -P -o base.html base.txt -- --no-config --export base.csv
)
```

1. Open **Compare** in `compare-median.html`. With **changed only** checked by default, no rows match. Uncheck it to see `work`: **Calls** is 5 on both sides, **Inclusive** is 20 µs, and **Max** is 10 µs. Click **Export CSV** now: every delta for `work` is zero, and this CSV has no p50, p90 or p99.
2. Open `base.csv` and `current.csv` and check `p50` for `name=work`, in ns: **4000 → 2000**. The first command generates a comparison but `--export current.csv` still writes Current statistics only. Export Base separately.

To check a typical call or the tail, pick the relevant percentile and export each side separately. Make sure the recording scope and timing evidence are comparable. This tiny example teaches how to read the exports; it does not establish a performance change for a real workload.

### Compare call counts without timing

This example has one `work` call in Base and two in Current, with no timestamps or duration fields. No live capture is needed:

```bash
(
  set -e
  mkdir -p build/compare-call-order
  cd build/compare-call-order
  printf '# tracer: function_graph\n 0)   worker-42   |  work();\n' > base.txt
  { cat base.txt; printf ' 0)   worker-42   |  work();\n'; } > current.txt
  funcgraph --no-config --timeline --compare base.txt \
      --output call-order-compare.html current.txt
)
```

In `build/compare-call-order/call-order-compare.html`, open **Compare** and find `work`. **Calls** goes from **1 → 2**. Both inputs use call order, so there is no **time modes differ** warning. Read **Call-order data: compare calls, not durations** instead. **Inclusive** shows `1 µs → 2 µs`, but these numbers are display placeholders. In **Export CSV**, use `base_calls`, `current_calls`, and `delta_calls`; do not use `delta_incl_ns=1000` to claim a slowdown.

### Check for missing returns before comparing durations

Run the [missing-exit example](#check-a-call-with-no-recorded-exit) first. In that same directory, use `without-loss-note.txt` as **Current** and create a **Base** with a recorded return for the same function:

```bash
cat > complete-return.txt <<'EOF'
# tracer: function_graph
  1.000020 |  0) worker-42 |  20.000 us |  finished();
  1.000040 |  0) worker-42 |               |  no_return_record() {
  1.000055 |  0) worker-42 |  10.000 us |    inner_step();
  1.000070 |  0) worker-42 |  30.000 us |  } /* no_return_record */
EOF
funcgraph --no-config --timeline --compare complete-return.txt \
    --output compare-missing-exit.html without-loss-note.txt
```

1. In `compare-missing-exit.html`, open **Compare** and filter for `^no_return_record$`. **Calls** is `1 → 1`, and **Inclusive** is `30 µs → 70 µs` (`+40 µs`). Both inputs have timestamps, so there is no **time modes differ** warning.
2. Switch to **Timeline** and find `^no_return_record$`. The Current call says **no exit**. Its `70 µs` is the span FuncGraph uses to display the incomplete call, not a measured latency. Compare includes that span; exporting the table to CSV does not make it measured.

For your own data, check both inputs separately: the Timeline in a Compare report shows **Current**, not **Base**. If the function you want to compare lacks a return on either side, use a recording window that includes the full operation before treating the delta as a regression.

### Why subtracting tracing overhead can reverse a delta

In the same **Compare** report, filter for `^__x64_sys_write$`. Click **Export CSV** with **subtract tracing overhead** off and then again with it on. The filenames end in `-raw.csv` and `-adjusted.csv`, respectively. Both recordings have one call, but the **Inclusive** delta changes sign:

| Timing basis | Base `base_incl_ns` | Current `current_incl_ns` | `delta_incl_ns` |
| --- | ---: | ---: | ---: |
| Measured | 39103 | 44999 | +5896 |
| Estimated tracing overhead subtracted | 18148 | 17258 | −890 |

The table and CSV change, but **traced time** at the top still shows measured totals for the whole report, regardless of the toggle or the function-name filter. Adjusted values are not measurements from a run with tracing disabled: the overhead estimates and call trees can differ across recordings. If the direction depends on the adjustment, don't use just one column to claim a regression. Say which timing basis you used and repeat the measurement with matching capture settings. The toggle is unavailable if either side lacks a usable overhead estimate.

### Compare within a call tree

Suppose you want to compare `__rcu_read_lock` **only during `sendto`**. In the full `build/examples/compare.html`, filter **Compare** with `^__rcu_read_lock$`. The row shows **25 → 28 calls**. The Compare filter selects function rows; it doesn't restrict the calls behind those rows. Apply `graph:^__x64_sys_sendto$` under **Timeline → Tools → Filter calls** and return to Compare: it still shows **25 → 28**. Timeline zoom and the shared Timeline/Text filter don't change Compare totals.

To count the calls only within the `sendto` trees, generate a separate report from the same two recordings. Add `--graph` after `--` so it applies to **both** inputs during conversion:

```bash
fgreport -P -c samples/sample_io.txt samples/sample_io_slow.txt \
    -o build/examples/compare-sendto.html -- --no-config --graph '^__x64_sys_sendto$'
```

In the new report, apply the same Compare filter. Now **Calls** is **18 → 19**; **Export CSV** reports those same counts. Clearing the browser filter brings back other rows from the `sendto` trees, not calls from elsewhere in the recordings. Keep the full report if you also need whole-recording totals.

### Compare the same function under different callers

In this synthetic pair, `shared_step` gets slower in the request path and faster
during warmup. Both invocations have the same direct caller, `dispatch_step`,
so neither the overall totals nor the caller name distinguishes the changes.
Run from the checkout root; no live capture is needed:

```bash
(
  set -eu
  mkdir -p build/examples/compare-callers
  cd build/examples/compare-callers
  make_trace() {
    cat <<EOF
# tracer: function_graph
  1.000000 |  0) worker-42 |               |  serve_request() {
  1.000001 |  0) worker-42 |               |    dispatch_step() {
  1.000002 |  0) worker-42 |  $1 us |      shared_step();
  1.000011 |  0) worker-42 |  10.000 us |    } /* dispatch_step */
  1.000012 |  0) worker-42 |  12.000 us |  } /* serve_request */
  1.000020 |  0) worker-42 |               |  warm_cache() {
  1.000021 |  0) worker-42 |               |    dispatch_step() {
  1.000022 |  0) worker-42 |  $2 us |      shared_step();
  1.000031 |  0) worker-42 |  10.000 us |    } /* dispatch_step */
  1.000032 |  0) worker-42 |  12.000 us |  } /* warm_cache */
EOF
  }
  make_trace 2.000 6.000 > base.txt
  make_trace 6.000 2.000 > current.txt
  fgreport -P -o base-stack.html base.txt -- --no-config
  fgreport -P -c base.txt -o all-callers.html current.txt -- --no-config
  fgreport -P -c base.txt -o dispatch-only.html current.txt -- --no-config --graph '^dispatch_step$'
  fgreport -P -c base.txt -o request-only.html current.txt -- --no-config --graph '^serve_request$'
  fgreport -P -c base.txt -o warmup-only.html current.txt -- --no-config --graph '^warm_cache$'
)
```

1. Open **Timeline** in `base-stack.html` and `all-callers.html` to inspect Base and Current separately. The Timeline in a Compare report shows **Current** only.
2. In each Timeline, enter `^shared_step$` in **Find function** and press Enter twice, checking **Call stack** after each jump. At **1 / 2 calls**, the path is `serve_request → dispatch_step → shared_step`; at **2 / 2 calls**, it is `warm_cache → dispatch_step → shared_step`. Both calls are on `worker-42`. The direct parent alone cannot tell the paths apart.
3. Open **Compare** in the four reports that have it and filter with `^shared_step$`. In `all-callers.html` and `dispatch-only.html`, uncheck **changed only** to show the zero-delta row:

| Report | Calls (Base → Current) | Inclusive (Base → Current) | `delta_incl_ns` in Compare CSV |
| --- | --- | --- | --- |
| `all-callers.html` | 2 → 2 | 8 µs → 8 µs | `0` |
| `dispatch-only.html` | 2 → 2 | 8 µs → 8 µs | `0` |
| `request-only.html` | 1 → 1 | 2 µs → 6 µs | `4000` |
| `warmup-only.html` | 1 → 1 | 6 µs → 2 µs | `-4000` |

`--graph` keeps **all** call trees with a matching root name, not a particular
call stack. Filtering by `dispatch_step` therefore keeps both paths. For your
own recordings, pick an ancestor that identifies the intended phase on both
sides and check the resulting counts and stacks. If no recorded ancestor
distinguishes the paths, [align the phase before comparing](#compare-the-same-phase-not-the-same-offset)
or record it separately. The `--graph` recipe works on ftrace text or decoded
trace-cmd data, not uftrace input.

### Compare a task whose PID changed

Each of these synthetic recordings contains one `handle_job` call by a task named `worker`. The base PID is `4100`, but the current PID is `5200`. `fgreport -c` applies the same conversion filter to both inputs, so using the current PID also filters out the base call.

```bash
mkdir -p build/examples/compare-scope
cat > build/examples/compare-scope/base.txt <<'EOF'
# tracer: function_graph
  1000.000010 |   0) worker-4100 |   1.000 us |  handle_job();
EOF
cat > build/examples/compare-scope/current.txt <<'EOF'
# tracer: function_graph
  2000.000010 |   0) worker-5200 |   2.000 us |  handle_job();
EOF
fgreport -P -c build/examples/compare-scope/base.txt build/examples/compare-scope/current.txt \
    -o build/examples/compare-scope/by-pid.html -- --no-config --pid 5200
fgreport -P -c build/examples/compare-scope/base.txt build/examples/compare-scope/current.txt \
    -o build/examples/compare-scope/by-comm.html -- --no-config --comm '^worker$'
```

Open **Compare** in each report and check the `handle_job` row:

| Report | **Calls** (Base → Current) | What it shows |
| --- | --- | --- |
| `by-pid.html` | **0 → 1** | **new** because the filter dropped the base call, not because the function appeared in the second run |
| `by-comm.html` | **1 → 1** | The exact task-name filter retains the call on both sides |

Use `--comm '^worker$'` only if that recorded name reliably identifies the intended workload in both captures. If multiple tasks share it, check the task and operation boundaries separately in each recording, then prepare or capture just that operation on each side before comparing.

### Check whether a symbol refers to the same module

These two synthetic recordings each contain one `handle_packet` call. They record different modules, but **Compare** groups the calls under one name. Run this from the checkout root with `fgreport` available:

```bash
(
  set -eu
  mkdir -p build/examples/compare-modules
  cd build/examples/compare-modules
  printf '# tracer: function_graph\n  1.000000 |  0) worker-42 |   2.000 us |  handle_packet [driver_a]();\n' > base.txt
  printf '# tracer: function_graph\n  1.000000 |  0) worker-42 |   6.000 us |  handle_packet [driver_b]();\n' > current.txt
  fgreport -P -o base.html base.txt -- --no-config
  fgreport -P -c base.txt -o compare-modules.html current.txt -- --no-config
)
```

1. In `compare-modules.html`, open **Compare** and filter for `^handle_packet$`. The row shows **1 → 1 call** and **Inclusive 2 → 6 µs**. It does not establish that one implementation slowed down by `4 µs`.
2. In **Timeline** in each HTML report, find `^handle_packet$` and follow **trace lines → line 2** into **Text**. `base.html` records `handle_packet [driver_a]`; `compare-modules.html` shows `handle_packet [driver_b]` because its Timeline and Text show only Current.

For your own data, don't attribute a delta to one module if the name combines different implementations. Narrow both inputs to the intended implementation, or report separate observations from the original calls. If the record does not identify the module, leave that identity unverified; matching names and counts are not enough.

### Compare the same phase, not the same offset

Each sample has one `measured_operation` call tree. It starts `20 µs` after the first timestamp in the base and `100 µs` after the first timestamp in the current recording. The same relative time filter will not select the same work:

```bash
mkdir -p build/examples/compare-phase
cat > build/examples/compare-phase/base.txt <<'EOF'
# tracer: function_graph
  1000.000000 |   0) worker-4100 |   1.000 us |  setup();
  1000.000015 |   0) worker-4100 |   1.000 us |  poll_status();
  1000.000020 |   0) worker-4100 |               |  measured_operation() {
  1000.000021 |   0) worker-4100 |   2.000 us |    handle_job();
  1000.000024 |   0) worker-4100 |   4.000 us |  } /* measured_operation */
EOF
cat > build/examples/compare-phase/current.txt <<'EOF'
# tracer: function_graph
  2000.000000 |   0) worker-5200 |   1.000 us |  setup();
  2000.000015 |   0) worker-5200 |   1.000 us |  poll_status();
  2000.000100 |   0) worker-5200 |               |  measured_operation() {
  2000.000101 |   0) worker-5200 |   3.000 us |    handle_job();
  2000.000106 |   0) worker-5200 |   6.000 us |  } /* measured_operation */
EOF
fgreport -P -c build/examples/compare-phase/base.txt build/examples/compare-phase/current.txt \
    -o build/examples/compare-phase/by-offset.html -- --no-config --time-range +10us:+50us
fgreport -P -c build/examples/compare-phase/base.txt build/examples/compare-phase/current.txt \
    -o build/examples/compare-phase/by-operation.html -- --no-config --graph '^measured_operation$'
```

In **Compare**, find `measured_operation`. In `by-offset.html`, **Calls** is **1 → 0** and the row says **gone**: the second operation starts outside that recording's window. In `by-operation.html`, **Calls** is **1 → 1** and **Inclusive** is **4 → 6 µs**. `handle_job` is included on both sides; the separate `poll_status` calls are not.

For your own data, use a common call tree only if its entry marks the operation you want in both captures. Check the task, enclosing call and invocation count separately before comparing. If the function also runs in other phases, the name alone does not align the runs; capture the relevant operation separately. These generation-time filters apply to ftrace text and decoded trace-cmd input, not uftrace.

### Check what new and gone mean

Return to the full `build/examples/compare.html` report. In **Compare**, filter for `^(__)?netif_skb_features$` and press Enter. Read the tags and **Calls** together:

| Recorded function name | Base → Current | Tag |
| --- | --- | --- |
| `__netif_skb_features` | `1 → 0` | **gone** |
| `netif_skb_features` | `0 → 1` | **new** |

Check the entries in `samples/sample_io.txt` (base) and `samples/sample_io_slow.txt` (current). Search for the corresponding name followed by `(`, then read the `/* <-… */` caller on the entry line. Both record `validate_xmit_skb.constprop.0`. Compare groups by the recorded function name; it doesn't pair these two names. The labels only tell you which side recorded each name. They don't prove that code was removed, added, or renamed. Check the caller and capture scope on each side before comparing costs.

Use **Export CSV** with this filter to get the two rows. `delta_calls` is `-1` and `1`, respectively. A zero in `base_mean_ns` or `current_mean_ns` on the side with zero calls is a placeholder, not a measured zero-duration call. Don't calculate a percentage increase from a zero baseline.

## Merge files from one recording

If one recording was split by CPU into `cpu0.txt` and `cpu1.txt`, pass both files to one `fgreport` command. Keep each file in recording order and retain the CPU column and `funcgraph-abstime` timestamps. The timestamps must be comparable across files. No need to join them with `cat` first:

```bash
fgreport -P -o merged.html cpu0.txt cpu1.txt -- --no-config
```

- If the terminal says **`merged 2 inputs by timestamp`**, open `merged.html`. In **Timeline**, check a known call from each CPU, then view nearby original rows in **Text** in time order. Merging interleaves recorded timestamps; it does not align clocks, infer CPU IDs from filenames, or remove duplicates. Do not pass both a complete recording and its split files.
- For equal timestamps in two files, **Text** shows the tied records in input argument order. Swapping the arguments may swap those rows. This does not establish which event happened first across CPUs.
- If it says **`inputs without funcgraph-abstime: concatenated in the given order`**, the tool only joined the files in command-line order. Even if Timeline still shows time, do not infer cross-file timing or cross-CPU waits from that order. Use inputs that retain comparable timestamps when timing matters.

For files from two different runs, don't merge them into one timeline. Use [Compare](#read-calls-and-durations-in-compare) to inspect differences in counts and durations without joining the recordings.

### Call counts rise after merging files

First check which files were passed to the generator. For example, `trace.txt` may already contain all CPUs, but you passed `cpu0.txt` as well, or a wildcard matched an original and its backup. Even when the terminal reports a timestamp merge, both copies of a record remain. Don't delete rows just because the function and timestamp match: they can be different recorded events.

If you still have the full file from the same capture, generate a separate report from that file alone. This preserves the old report and doesn't require another capture:

```bash
fgreport -P -o full-only.html trace.txt -- --no-config
```

First compare **recorded calls** in both report headers; browser filters don't change this total. Then clear filters in **Text** and check the input files to see whether the extra calls came from overlapping inputs. If so, keep the full-file report or regenerate from only non-overlapping split files. A count difference alone doesn't prove overlap: check that the capture scope and generation options also match.

## Choose an export

Suppose you want to know **which functions accumulated time, and where this `EAGAIN` came from**. Use per-function statistics for the first question and individual error records for the second.

**For scripts:** Run these commands from the repository root. No kernel image is needed, and you do not have to open the generated HTML.

```bash
mkdir -p build/exports
funcgraph --no-config --export build/exports/functions.csv --output build/exports/functions.html samples/sample_io.txt
funcgraph --no-config --export build/exports/analysis.json --output build/exports/analysis.html samples/sample_io.txt
```

In `functions.csv`, `__x64_sys_recvfrom` has `calls=2` and `total=12134`: 12.134 µs across both calls. **`errors=0` does not mean both calls succeeded.** This column counts non-minor error chains originating in that function, not errors propagated to it. In `analysis.json`, the `errors` list still contains the chain with `origin=udp_recvmsg`, `top=__x64_sys_recvfrom`, `errno=-11`, and `fate=user`.

**To find the individual records:** Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html) and choose **Timeline → Tools → Analyze → Errors**. **Export groups CSV** gives one row per group (`chains=1` here). **Export occurrences CSV** gives one row per occurrence, with `origin_line=713` and `top_line=705`. Use Text in the same report to check those entry records. Both exports include all matches in scope, not just the current page.

**Missing an expected row?** Errors applies the shared filter to the origin call. `func:^__x64_sys_recvfrom$` excludes this chain; use `func:^udp_recvmsg$` or clear the filter to include it. The occurrence CSV records the active expression in `filter`. Browser filters do not rewrite files created on the command line. See [Export and automation](guide.en.md#9-export-and-automation) for the other options.

### Check whether Compare and export both succeeded

When you combine `--compare` with `--export`, the CLI writes **Current-only** statistics, not a Base/Current delta. For deltas, open **Compare → Export CSV** in the generated report.

An existing baseline that fails to decode can leave a newly written Current CSV but no new comparison HTML. If you reuse output names, the HTML you see may still be from a previous run. Write both outputs to a fresh directory, and use the pair only if the command succeeds. Replace `before.txt.gz` and `after.txt` with your own inputs:

```bash
out=$(mktemp -d) &&
  fgreport -P -c before.txt.gz after.txt -o "$out/compare.html" -- \
    --no-config --export "$out/current.csv" &&
  printf 'Compare report: %s\nCurrent statistics: %s\n' "$out/compare.html" "$out/current.csv"
```

If the terminal says `cannot read comparison input`, check the **baseline**. Don't treat the presence of `current.csv` as evidence that Compare ran.

### Distinguish same-named user and kernel functions

Run this from the repository root. Both synthetic uftrace JSONL files contain one user call and one kernel call named `process_request`. No capture, uftrace installation, or kernel image is needed.

```bash
out=$(mktemp -d)
fgreport -P -c samples/sample_same_symbol_before.jsonl -o "$out/compare.html" \
  samples/sample_same_symbol_after.jsonl -- --no-config --export "$out/functions.csv"
fgreport -P -o "$out/current.html" samples/sample_same_symbol_after.jsonl \
  -- --no-config --export "$out/analysis.json"
python3 - "$out/analysis.json" <<'PY'
import json
import sys

with open(sys.argv[1], encoding='utf-8') as stream:
    functions = json.load(stream)['functions']
row, = (row for row in functions
        if (row['space'], row['name']) == ('kernel', 'process_request'))
print(row['space'], row['name'], row['calls'], row['total'])
PY
printf 'Outputs: %s\n' "$out"
```

1. **Read only the current recording:** `functions.csv` and the `functions` list in `analysis.json` both have two rows: `total` is `6000` for `kernel` and `10000` for `user`, in ns. Look up `(space, name)`, not the row number or `name` alone. The command should print `kernel process_request 1 6000`. CLI `--export` only exports Current even when you pass `-c`.
2. **Compare the two recordings:** Open `compare.html` and enter `^process_request$` in the **Compare** function filter. Look for the `kernel` and `user` badges. In **incl**, the kernel row goes from **3 µs** to **6 µs** and the user row stays at **10 µs**. User **self** drops from **7 µs** to **4 µs** because the traced child takes longer, not because the user call returns sooner.
3. **Export the before/after delta:** Use **Compare → Export CSV**. The function column here is `function`, not `name`, so use `(space, function)`. For `base_incl_ns,current_incl_ns,delta_incl_ns`, the kernel row has `3000,6000,3000` and the user row has `10000,10000,0`.

### Check duration evidence before comparing CSVs

Per-function CSVs omit the time mode and do not mark estimated durations. Each of these three synthetic recordings contains one `work` call: one has only a duration value (`1.000 us`), one has only entry and return timestamps, and one has only a blank duration column. Run this in Bash from the repository root. No live capture or kernel image is needed. To check the timing evidence in JSON, use a [build that exports the evidence fields](guide.en.md#9-export-and-automation).

```bash
(
  set -e
  mkdir -p build/export-timing
  cd build/export-timing
  printf '# tracer: function_graph\n 0)   1.000 us   |  work();\n' > timed.txt
  printf '# tracer: function_graph\n1.000000 |   0)   worker-42   |  ...1. |               |  work() {\n1.000001 |   0)   worker-42   |  ...1. |               |  } /* work */\n' > from-timestamps.txt
  printf '# tracer: function_graph\n 0)               |  work();\n' > estimated.txt
  for run in timed from-timestamps estimated; do
      funcgraph --no-config --timeline --export "$run.csv" --output "$run.html" "$run.txt"
      funcgraph --no-config --timeline --export "$run.json" --output "$run.html" "$run.txt"
  done
  diff -u timed.csv from-timestamps.csv
  diff -u timed.csv estimated.csv
  funcgraph --no-config --timeline --compare timed.txt --output compare-timing.html estimated.txt
)
```

Neither `diff` prints anything: all three CSVs give `calls=1` and `p99=1000`. Open each matching JSON and check `meta.mode` and `estimated_calls` on the `name=work` row in `functions`. To tell the estimates apart, open each HTML file, find `^work$` in **Timeline → Find function**, and press Enter. Follow **trace lines** in the details to verify the evidence in **Text**:

| Filename stem | `meta.mode` | `estimated_calls` | Where `1000` comes from in Text |
| --- | --- | --- | --- |
| `timed` | `compressed` | `0` | The original line has no timestamp but records `1.000 us`. |
| `from-timestamps` | `abs` | `1` | The duration field is empty. The tool computes `1.000001 − 1.000000` seconds, and the details show **(estimated)**. |
| `estimated` | `compressed` | `1` | There are no timestamps and the duration column is blank. **(estimated)** marks a display placeholder, not a measured `1 µs`. |

All three JSON exports have `incomplete_calls=0`: complete call boundaries do not guarantee usable timing. `estimated_calls` flags calls to check, but does not distinguish timestamp-derived durations from placeholders or exclude estimates from `p99`. If you only have a CSV or an older JSON without these fields, treat the evidence as unknown, not zero. Re-export from the original recording or ask the sender to check the original lines.

**Now open Compare.** Open `compare-timing.html`, go to **Compare**, and uncheck **changed only** to show the zero-delta `work` row. `timed.txt` is Base and `estimated.txt` is Current. Both are `compressed` because the parser recognizes the duration column, even when it is blank. Neither **time modes differ** nor **Call-order data** appears. The **inclusive** cells for `work` both show `1.00 us`, and **Export CSV** gives `delta_incl_ns=0`. You can confirm that each side recorded one `work` call, **not that the duration stayed the same**.

Even in **Call stack → Export stack CSV** for `from-timestamps.html`, `time_mode=abs` and `duration_basis=measured_duration` only mean the positions come from timestamps and no tracing overhead was subtracted. They **do not prove the original line recorded a duration**. Keep both original recordings and check the recorded duration or the entry and return timestamps for the calls you compare. If the evidence is missing, report only the counts you can verify or capture the missing timing data.

### Distinguish summed duration from elapsed and CPU time

The per-function `total` adds the duration of each call, even when calls overlap. The `self` column subtracts **recorded direct children** before summing; it does not subtract off-CPU waits. Try this synthetic recording offline, without capture privileges:

```bash
(
  set -e
  mkdir -p build/export-overlap
  cd build/export-overlap
  cat > overlap.txt <<'EOF'
# tracer: function_graph
1.000000000 |   0)   worker-42   |  ...1. |               |  work() {
1.000000000 |   1)   worker-43   |  ...1. |               |  work() {
1.000001000 |   0)   worker-42   |  ...1. |               |  /* sched_switch: prev_comm=worker prev_pid=42 prev_prio=120 prev_state=D ==> next_comm=idle next_pid=0 */
0) worker-42 => idle-0
1.000003000 |   0)     idle-0    |  ...1. |               |  /* sched_switch: prev_comm=idle prev_pid=0 prev_prio=120 prev_state=R ==> next_comm=worker next_pid=42 */
0) idle-0 => worker-42
1.000003000 |   0)   worker-42   |  ...1. |   2.000 us   |    child();
1.000005000 |   0)   worker-42   |  ...1. |   5.000 us   |  } /* work */
1.000005000 |   1)   worker-43   |  ...1. |   5.000 us   |  } /* work */
EOF
  funcgraph --no-config --timeline --export overlap.csv --output overlap.html overlap.txt
)
```

In `build/export-overlap/overlap.csv`, `work` has `calls=2`, `total=10000`, and `self=8000`, with durations in ns. Open `overlap.html`, enter `^work$` in **Timeline → Find function**, and press Enter to visit the two calls:

| Value | How to check it |
| --- | --- |
| **5 µs** elapsed | The two calls run on separate task tracks, on CPUs 0 and 1, and both span `1.000000000 s` to `1.000005000 s`. |
| **10 µs** `total` | Each call lasts 5 µs. Their overlapping time is counted once for each call. |
| **8 µs** `self` | PID 42 has 3 µs after subtracting the 2 µs `child()` call. PID 43 has no recorded children, so its contribution is still 5 µs. |

Enable the **Off-CPU** overlay to see PID 42's **2 µs** wait within its call. That wait is included in the call's 3 µs of `self`; `self` is not time spent running on the CPU. To investigate when a task ran or waited, check the [recorded scheduling boundaries](#verify-the-wait-in-text) instead of inferring them from function totals.

### Export the direct children of one call

To check repeated calls within one `vfs_write`, use the child list rather than per-function statistics for the whole report. Open the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html) and clear the shared filter before starting:

1. In **Timeline → Find function**, enter `^vfs_write$` and press Enter to select the only invocation. Open **Explore all children** in the details, or choose it from **Actions** in a narrow window.
2. **Groups CSV** has five rows, one per function, including `preempt_count_add` with `calls=2`. **Calls CSV** has seven rows, one per direct recorded child. Both exports include all matches, not just the current page; neither includes grandchildren or synthetic inline frames.
3. To check just those two `preempt_count_add` calls, click **Calls** on that group's row, then **Calls CSV**. Both rows say `parent_function=vfs_write` and `function_scope=preempt_count_add`, with `trace_line` values `75` and `271`. Use those line numbers to check the original records in **Text** in the same report.

If the export has fewer rows than expected, use **All functions / reset** to clear the panel's function scope and **Find** query. If rows are still missing, check **Tools → Filter calls**: the shared filter matches the children, not the parent. For example, `func:^vfs_write$` matches the parent alone and excludes every child even when the child panel is open. The CSV's `shared_filter` column records the applied expression.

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

### Read the recorded kernel's source without switching branches

If the call site already has a `file:line` position but the code does not match, first verify that `VMLINUX` comes from the recorded build. Set `KERNEL_SRC` to a local Git repository that contains the build's source commit and `KERNEL_REV` to that commit. Set `SOURCE_FILE` to the repository-relative path (for example `fs/read_write.c`) and `SOURCE_LINE` to the line shown in the report. Set `KERNEL_WEB_REV` to the version available in the source browser. Use the same value only if the browser actually has that commit. Run these commands from the directory containing `trace.txt`. `--fast` needs pyelftools; add `[fast]` or `[all]` when [installing the wheel](../README.md#install).

```bash
git -C "$KERNEL_SRC" rev-parse --verify "${KERNEL_REV}^{commit}"
git -C "$KERNEL_SRC" show "${KERNEL_REV}:${SOURCE_FILE}" | nl -ba | sed -n "${SOURCE_LINE}p"
funcgraph --no-config trace.txt --timeline --enable-fold --fast --func-links \
    --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" --source-rev "$KERNEL_REV" \
    --source-browser github --source-browser-rev "$KERNEL_WEB_REV" --output pinned-source.html
```

Select the same call in the Timeline of `pinned-source.html` and compare the highlighted line with `git show`. `--source-rev` reads Git objects without switching branches; `--source-browser-rev` changes only links and does not fetch the page at report generation. If your custom commit exists only locally, verify the embedded code instead of treating upstream line numbers as evidence. If you have a source browser for your custom tree, point `--base-url` at it. If the commit is missing, obtain the matching commit or source snapshot rather than guessing with the analysis machine's `HEAD`. Matching source still cannot restore an unrecorded call site.

### Fix a kernel source link without changing the excerpt

If the source panel shows the right code but the ↗ link opens a 404 or the wrong revision, copy the link address. Check the repository, revision, file path and line fragment against the recorded build. A working upstream link still isn't proof it matches a locally patched build.

- **The matching revision is published:** Keep the existing debug image and embedded-source options. Set `--source-browser github --source-browser-rev REV` for the upstream GitHub repository, or use `--base-url` for your own repository. An explicit `--base-url` takes precedence over the built-in browser settings. If only a module link is wrong, also check its `--module-url` mapping.
- **There is no matching web page:** Keep the embedded excerpt and omit the external link. With the same variables and input as in the previous example, generate a separate report:

```bash
funcgraph --no-config trace.txt --timeline --enable-fold --fast --func-links \
    --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" --source-rev "$KERNEL_REV" \
    --base-url '' --output offline-source.html
```

Keep the empty quotes after `--base-url`. This example also skips any preset that could supply a module URL. In the new report, check that the same call still shows its `file:line` and highlighted code; the external source link should be gone. Neither change requires another capture.

## Large reports and the local viewer

From the checkout root, practice directory output with the small sample before substituting a large trace:

```bash
mkdir -p build/examples &&
    funcgraph --no-config samples/sample_mixed.jsonl --timeline --enable-fold --filter \
        --user-src samples --report-mode sidecar --output build/examples/mixed.report &&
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

**Sender:** Follow the [pre-send checklist](viewer.md#share-only-what-you-intend-to-send),
then run this from the checkout root. It regenerates the same sample and options
in a fresh directory rather than packaging a `build/examples/mixed.report` that
may contain older data. For your own recording, substitute the input and report
options. Choose an unused `archive` name if either output already exists.

```bash
(
  set -eu
  archive=mixed.report.tar.gz
  if [[ -e "$archive" || -L "$archive" || -e "$archive.sha256" || -L "$archive.sha256" ]]; then
    printf 'Choose an unused archive name: %s\n' "$archive" >&2
    exit 1
  fi
  stage=$(mktemp -d)
  trap 'rm -rf -- "$stage"' EXIT
  funcgraph --no-config samples/sample_mixed.jsonl --timeline --enable-fold --filter \
      --user-src samples --report-mode sidecar --output "$stage/mixed.report"
  tar -czf "$archive" -C "$stage" mixed.report
  tar -tzf "$archive"
  sha256sum -- "$archive" > "$archive.sha256"
)
```

Before sending, look at the `tar -tzf` listing. Expect `mixed.report/index.html`,
the hidden `.funcgraph-sidecar` marker, and **one** `data-…/` resource directory.
`tar` includes hidden files too. If you see another recording, an old data directory,
or a private file, don't send the archive. The listing checks which files are
included; it is not a review of the report content.

**Recipient:** Keep the original filenames and put the archive and its `.sha256`
file from the same transfer in one directory. With FuncGraph installed, run
this from that directory in Bash:

```bash
(
  set -euo pipefail
  archive=mixed.report.tar.gz
  destination=received-report
  awk -v file="$archive" 'substr($0, 67) == file { entry = $0; count++ } END {
    if (count != 1) { print "Expected one checksum for " file > "/dev/stderr"; exit 1 }
    print entry
  }' "$archive.sha256" | sha256sum --check --strict -
  mkdir -- "$destination"
  tar -xzf "$archive" -C "$destination"
  fgview "$destination/mixed.report" --open
)
```

The check must print `mixed.report.tar.gz: OK`. A `.sha256` file that names
another archive does not verify this one. If verification fails, ask the sender
for both files again. A matching checksum checks the transferred bytes, not who
sent them; only extract archives you trust. If `received-report` already exists,
set `destination` to a new name instead of unpacking over the previous copy.

Without a browser, first [check the resources referenced by the extracted
entry](viewer.md#check-a-sidecar-without-a-browser) in `received-report/mixed.report`.

If the browser doesn't open automatically, use the URL printed by your own
`fgview`. For this sample, use **Timeline → Find function** with
`^receive_frame$` and advance to **2 / 2 calls**. Scroll to **User call site
source**, expand it if collapsed, and check that the highlighted line contains
`MSG_DONTWAIT`. Then click **line 1439** under **trace lines**: Text should open on the
`receive_frame` entry. This checks three separately loaded parts of the report:
Timeline data, the embedded source excerpt, and Text. The recipient does not
need the original trace or source tree.

## Share a Text line

To show someone the original return value of a call, send **the same report and its line number**. Try it with [the `sendto` example](#go-from-elapsed-time-to-evidence):

1. Select `__x64_sys_sendto` in Timeline and click **trace lines → line 644**. In **Text**, verify the recorded timestamp `218.283057` and return value `512`.
2. Click the `644` at the start of the Text row to copy the address ending in `#L644`. If copying fails, take `#L644` from the address bar or send the line number. To continue inspecting the same call, click **Return to Timeline** beside the tabs instead of searching again.
3. The recipient opens the same report, switches to **Text**, and replaces any `#…` at the end of its address with `#L644`, or appends it if there is none. For offline HTML, use the recipient's own file address. For a sidecar, use the address from the recipient's `fgview`, not the sender's `127.0.0.1` address.

This is a trace line, not a source line or a call number. A rebuilt or trimmed report may not have the same line. The link locates **Text** only; it does not restore filters or the Timeline range. For those, [send a saved view](#hand-off-an-analysis-view). If the report says `Text omitted`, ask the sender to [regenerate it with Text](guide.en.md#a-report-tab-is-missing).

### Copy trace rows without sending the report

If the recipient only needs the return record, send a reviewed plain-text excerpt instead of the HTML. Try it in the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html) or the [offline HTML](../sample.html):

1. In **Text → Filter**, apply `ret:all AND func:^__x64_sys_recvfrom$` and check that the return row shows `ret=-11`. The entry does not match this filter.
2. Click **Copy** in the Text toolbar (under **More** on narrow screens). It should report **Copied 1 lines**. Paste into a plain-text editor and verify the excerpt: one row, timestamp `218.283070`, task `demo_io-613`, and `__x64_sys_recvfrom ret=-11`. Clicking the line number instead copies a report address, not the row.
3. Review the pasted text before sending it: it can still contain task names, timestamps, arguments, or return values. Add the filter in your message if the recipient needs to know why the entry and other calls are absent. Don't present the one row as a complete call record.

**Copy** includes all rows not hidden by filtering, folding, or the Events toggle, including rows below the current scroll position. It does not copy line numbers or expanded source panels. This lets you share the excerpt without sharing the report; clearing the filter can still recover other rows in the original HTML. For a different sharing scope, see [what each export includes](viewer.md#share-only-what-you-intend-to-send).

### Verify a CSV row in Text

If you received a [stack CSV](#export-a-stack-with-inline-context) and its report, find the `filemap_read` row with `kind=traced`. This call has separate entry and return records: `trace_line` points to the entry and `exit_trace_line` to the return. Open the **same report** and append `#L` plus the line number to its URL, or replace its existing `#…` fragment. No Saved views import is needed.

| Report | PID in the CSV | Entry | Return |
| --- | --- | --- | --- |
| Kernel-only sample | `613` | `#L39`: `218.282940` | `#L57`: `ret=4096` |
| Mixed sample | `9416` | `#L83`: `88351.489548861` | `#L668`: `return 4096` |

Check `function` and `pid` on the highlighted lines before using the return value as evidence. Both reports show `4096`, but they do not show the same invocation. If you have only the CSV, or the report says `Text omitted`, ask for the matching report with **Text** included.

#### When the exit line is blank or the two line numbers match

Check the original row rather than using the two columns to classify a call as complete. Generate this small report in an empty directory; it needs no capture privileges or kernel image:

```bash
cat > stack-boundaries.txt <<'EOF'
# tracer: function_graph
  1.000020 |  0) worker-42 |  20.000 us |  finished(); /* ret=0 */
  1.000040 |  0) worker-42 |               |  no_return_record() {
  1.000100 |  0) late-43   |   8.000 us |  } /* only_return ret=0 */
EOF
fgreport -P -o stack-boundaries.html stack-boundaries.txt -- --no-config
```

In **Timeline → Find function**, search for each function below and press Enter. Each time, choose **Call stack → Export stack CSV**, find the selected function's `kind=traced` row, then use the fragment in the last column to open **Text**:

| Function | `trace_line` | `exit_trace_line` | `return` | Original evidence |
| --- | --- | --- | --- | --- |
| `finished` | `2` | blank | `0` | `#L2` is a complete single-line call: `finished();`, `20.000 us`, and `ret=0` are on that row. There is no separate return row. |
| `no_return_record` | `3` | blank | blank | `#L3` contains only the opening `{`, and the details show **no exit**. The blank `return` does not mean `0`. |
| `only_return` | `4` | `4` | `0` | `#L4` contains only the closing `}` and `ret=0`, and the details show **no entry**. Both columns point to the same return record; neither identifies an entry. |

`kind=traced` means there is an original record, not that both boundaries were recorded. A blank `exit_trace_line` alone isn't evidence of lost events, and equal line numbers don't prove the call is complete. Share the matching report and say which boundaries you verified.

## Hand off an analysis view

To let someone review a specific call without finding it again, send **the original report and the Saved views JSON**. Send a self-contained HTML file as-is; for a sidecar, archive the complete directory as described above. The views JSON is not a report and cannot be opened on its own. An `analysis.json` export is not a views file either.

Try it with the [kernel-only sample](https://pengdonglin137.github.io/FuncGraph/sample.html). If you already have filters or views saved, start in a clean browser profile to reproduce the counts below.

1. **Sender:** In **Timeline → Tools → Filter calls**, apply `graph:^__x64_sys_recvfrom$`. Enter `^__x64_sys_recvfrom$` in **Find function** and press Enter twice to reach `2 / 2 calls`. This call returns `-11 EAGAIN`.
2. Open **Tools → Saved views…** and name the view `Second recvfrom`. Expand **Add a note (optional)** and record what to verify, such as `Kernel return -11. Check Text line 731.` Click **Save current view**, expand **Import / export**, then click **Export views** to download the JSON. It includes the report's saved views and notes, not just the current view; review the contents before sending it.
3. **Recipient:** Open the same report in a separate browser profile (or a private window for this exercise). In **Timeline → Tools → Saved views… → Import / export**, click **Import views…** and select the JSON. Look for `Imported 1 view` and the note. Click `Second recvfrom` to restore the view: the second `recvfrom` is selected, the filter still matches `58 of 485 calls`, and **trace lines → line 731** opens the original return record.

If import reports `different report data`, ask for the report used to export the views. The same file name or function name is not enough, and rebuilding the same trace with different options may change the report data. A failed import leaves existing views unchanged. See [what is saved and what is not](guide.en.md#611-saved-views).

### If import succeeds but the view does not restore

`Imported 1 view` means the view was added to the list; it doesn't move the Timeline. Click the saved name. A successful restore closes the dialog and shows **Restored …**. Then check that the filter results and selected call match what the sender described.

If the dialog stays open with **The saved filter could not be applied**, the view is still saved, but its filter wasn't applied and the Timeline didn't move to the saved position. This is not a zero-match result. If the sidecar's filter error mentions `text-index.json`, HTTP 404, or a checksum failure, [restore the matching report resource](viewer.md#recover-missing-or-damaged-sidecar-resources). After putting the original file back at the same path, **click the saved name again** in the same tab. No reimport is needed. **Retry filter** alone does not restore the saved call or range.

### If a restored view does not show the slice

**Saved views** restores the selected call and applied **Filter calls** query, not **Show calls and waits on** (the display CPU) or **Call depth**. If the details open but the slice is missing, choose **All CPUs** and **All levels** under **Timeline → Tools**. This changes only the display, not the restored filter; you don't need to export the report again. If the recipient should use a particular CPU or depth, put that in the note.

Try this with the same kernel-only sample. In a clean sender profile, search for `^udp_recvmsg$` in **Find function**, press Enter twice, then save and export that view. In the recipient profile, set **Call depth** to **Through depth 1** before importing and clicking the saved name. Details open for the second `udp_recvmsg`, but **Find function** shows `0 calls` because the depth limit still applies. Choose **All levels** to get `2 / 2 calls` back; the return reference in the details is still **line 727**.

### Share just one saved view

**Export views** downloads the whole list; there is no export-current-view option. Suppose the list contains `Second recvfrom` and another view with a private note:

1. Export the complete JSON from your usual browser profile. Keep it as a local backup; do not send it.
2. Open the same report in a **separate browser profile**, not a new tab in the same profile. Check that the **Saved views** list is empty before importing the backup. In this temporary list, click **Remove** on the other views so only `Second recvfrom` remains.
3. Click **Export views** again. Open the new download and check that `views` has one entry and that its name, note, search, and filter are intended for sharing. Send only this new JSON and the matching report, not your complete backup. This leaves your usual profile's views unchanged.

If the recipient imports the same content again, `Imported 0 views` means there was nothing new to add. Import does not overwrite existing entries: views with the same name but different notes or state remain separate. Use a distinct name when sharing an update so the recipient can tell them apart.

This changes only the views JSON. It **does not trim or redact the report**; [check the report separately](viewer.md#share-only-what-you-intend-to-send).

### Hand off between offline HTML and sidecar

If the recipient cannot run `fgview`, send a self-contained HTML report instead of a sidecar. Don't send the sidecar's `index.html` alone: the data is in separate files. If you have the original recording, generate the offline copy with the same analysis options. To try both formats with the sample, run this in Bash from the checkout root. It skips local configuration and keeps the new pair separate from your existing reports:

```bash
(
  set -eu
  work=$(mktemp -d "$PWD/funcgraph-handoff.XXXXXX")
  funcgraph --no-config --timeline --enable-fold --filter --text-view \
      --report-mode single-windowed --output "$work/handoff.html" samples/sample_io.txt
  funcgraph --no-config --timeline --enable-fold --filter --text-view \
      --report-mode sidecar --output "$work/handoff.report" samples/sample_io.txt
  printf 'Handoff directory: %s\n' "$work"
)
```

In the printed **Handoff directory**, open `handoff.html` directly in a browser and run `fgview handoff.report --open` from that directory to open the sidecar. Repeat the search, filter and export for `Second recvfrom` in either report, then import the JSON in the other. Click the view name: it restores `2 / 2 calls` and `58 of 485 calls`. Open Text line 731 to verify `ret=-11`. For a real handoff to someone without `fgview`, send the reviewed `handoff.html` and the views JSON, not the viewer URL.

**The same recording alone is not enough.** Changing analysis options, such as trimming at generation time or adding source annotations, can change the Timeline data. The report from the [trimming example](#choose-between-find-filter-and-trimming) still has the second `recvfrom`, but cannot import the full report's bookmark. If import says `different report data`, open the matching report rather than editing the JSON fingerprint. If you only have the sidecar and cannot regenerate it, ask the sender for the offline copy or [request the relevant Text rows](#copy-trace-rows-without-sending-the-report).

### Find the same call when you only have a trimmed report

When sending a report, include an anchor in the handoff message as well as the views JSON: **task, full function name, recorded entry timestamp, and return value**. For example: `demo_io-613 · __x64_sys_recvfrom · 218.283067 s · ret=-11`. This comes from the entry on Text line 705 and the return on line 731. A link ending in `#L731` is not enough because trimming can change line numbers.

If the recipient has only `recv-only.html` from the same recording, they can check the call without editing the saved views JSON:

1. In **Timeline → Find function**, search for `^__x64_sys_recvfrom$` and press Enter to step through the matches. In this example the first returns `512` and the second returns `-11`. Do not assume a call keeps its position in the search results after trimming.
2. On the second match, use **trace lines** to open its entry row in **Text** and check `218.283067`, `demo_io-613`, and the function name. Click **Return to Timeline**, open the return row, and verify `218.283070` and `ret=-11`. Use the line numbers shown by the new report, not the old bookmark's line numbers.
3. To keep this location, return to **Timeline → Tools → Saved views…** and save a new view. This recovers the verified call, not the previous selection range, filters, or notes.

With many matches, [navigate by recorded timestamp](#jump-to-a-recorded-timestamp), then verify the Text rows. If trimming removed the records you need, or you cannot distinguish same-named calls, ask the sender for the matching report or a fuller copy. The same timestamp in another recording is not evidence that it is the same call.

### Match a call when Text is omitted

If the sender confirms that the report came from the same recording, you can still match a call using Timeline details even when the report says `Text omitted`. To try it from the repository root, generate a Timeline-only copy of the `recvfrom` example:

```bash
fgreport -P --report-mode single -o timeline-handoff.html samples/sample_io.txt -- --no-config --no-text-view
```

1. In `timeline-handoff.html`, use **Timeline → Find function** to search for `^__x64_sys_recvfrom$`. Press Enter to step through the matches. Check the function name and **task** (`demo_io 613`, CPU `6`) in the call details.
2. In **start**, compare the recorded timestamp `218.283067 s` on the second match, **not** `+902.0 us`, which is relative to this report's origin. Its **return** shows `-11 EAGAIN`. The first match starts at `218.283057 s` and returns `512`.
3. This matches the call and its decoded return in the report. It does not let you inspect the original entry or return row: **trace lines** can list row numbers even when Text is omitted. If you need the original row, ask for a Text-enabled report from the same recording or a [reviewed plain-text excerpt](#copy-trace-rows-without-sending-the-report).

If **start** shows only a relative position, or several calls still match the supplied details, don't assume a match from the search order. Ask the sender for the matching report or more context. Omitting Text does not remove all sensitive data: Timeline can still show tasks, arguments, and returns.

## What to retain after recording

To regenerate a report on a different machine, transfer the recording, not just
its report. Use the capture mode to choose what to copy; a `.dat` suffix alone
does not identify the format.

| Recording | What to transfer | What the analysis machine needs |
| --- | --- | --- |
| ftrace text | The complete text file, including its headers and lost-event markers. Keep separate per-CPU files if that is how you saved the recording. | FuncGraph; no recorder or native decoder needed. |
| Binary `trace-cmd` | The original `.dat` container, its checksum, and the intended buffer name if known. A `trace-cmd report` text export is not a replacement. | [Verify the binary handoff and find the intended buffer](#verify-a-binary-recording-and-find-its-buffer). |
| uftrace | The entire capture directory, plus its adjacent `*.data.fgcapture/` diagnostics when present, for re-export. If the recipient only needs to generate reports, send a [completed FuncGraph JSONL export](uftrace.md#move-a-recording-to-a-machine-without-uftrace) instead and retain the original. | FuncGraph's patched exporter for a capture directory; no uftrace needed for exported JSONL. |

### Verify the copy before conversion

On the capture machine, once `trace.txt` is no longer being written, run this
in its directory. To rehearse without recording, copy the repository's
[`samples/sample_io.txt`](../samples/sample_io.txt) into a fresh directory as `trace.txt`.

```bash
sha256sum -- trace.txt > trace.txt.sha256
```

Copy **both** `trace.txt` and `trace.txt.sha256` to the same fresh directory on the
analysis machine. Keep the filenames and run this in Bash from that directory.
It verifies the `trace.txt` the converter will use, not whatever path the checksum file names:

```bash
(
  set -o pipefail
  if ! sha256sum -- trace.txt | cmp -s -- - trace.txt.sha256; then
    printf '%s\n' 'Checksum does not match trace.txt' >&2
    exit 1
  fi
  printf '%s\n' 'trace.txt: OK'
  fgreport -P --report-mode single -o trace-handoff.html trace.txt -- --no-config
)
```

If the check fails, recopy the original; don't regenerate the checksum from the
received file. With the sample, open `trace-handoff.html` and search **Timeline →
Find function** for `^__x64_sys_recvfrom$`: there should be two matches.

The checksum verifies the copied bytes, not whether the capture contains the
events you need. Check the capture diagnostics for lost records and [look for an
expected event or call in the report](guide.en.md#find-where-the-data-is-missing).
For uftrace, `complete:true` means export ended, not that every call was recorded.
If you need to resolve or show source, keep the matching debug images and source
revisions and [check source mapping separately](guide.en.md#check-source-and-types).
For capture setup and restoration, see the [capture guide](capture.md).

### Verify a binary recording and find its buffer

On the capture machine, after `trace.dat` stops changing, run this beside the recording. If you have already identified the event someone needs to inspect, send its type (for example `sched:sched_switch`), recorded CPU and timestamp, and the buffer name if known.

```bash
sha256sum -- trace.dat > trace.dat.sha256
```

Copy both files with their original names into a fresh directory on the analysis machine. Run this in Bash from that directory to verify `trace.dat` before opening it:

```bash
(
  set -o pipefail
  if ! sha256sum -- trace.dat | cmp -s -- - trace.dat.sha256; then
    printf '%s\n' 'Checksum does not match trace.dat' >&2
    exit 1
  fi
  printf '%s\n' 'trace.dat: OK'
)
```

If the check fails, recopy the original. If it says `trace.dat: OK` but the expected event is missing and no buffer name was supplied:

1. [List the buffer names](raw-input.md#select-a-recording-buffer). Keep the default report and generate [a separate diagnostic report for each candidate buffer](raw-input.md#check-what-a-converted-buffer-contains). Look in **Text** for the target row, not just for function slices on Timeline.
2. **Found in another buffer:** Use that name with `--raw-instance` and include it when handing the recording on. If more than one buffer contains the event type, match the recorded CPU and timestamp instead of choosing by event type alone.
3. **Not found in the reports:** [Check actual rows in the original container](raw-input.md#check-for-an-event-in-the-original-recording). An event-format listing, a failed read, or one missing row in one report does not establish absence from the file. If you can read the original and there is no matching row in any buffer, the saved recording cannot answer that question. Then check the capture scope and any loss warnings; the checksum alone cannot distinguish those causes.

### Transfer kernel types without a debug image

If you only need to interpret **recorded arguments or returns from built-in kernel functions**, you don't need to copy a DWARF `vmlinux` or a source tree. On the capture machine, after `trace.txt` stops changing and while the recorded kernel is still running, run this from the recording's own directory:

```bash
cp -- /sys/kernel/btf/vmlinux kernel.btf &&
    sha256sum -- trace.txt kernel.btf > typed-inputs.sha256
```

If the target doesn't expose that file, don't substitute BTF from the analysis machine. You can [generate a report without supplying types](#verify-the-copy-before-conversion) and leave uncertain returns unverified. Module calls may also need the matching module's BTF; this step copies only the kernel BTF.

Send `trace.txt`, `kernel.btf`, and `typed-inputs.sha256` together, keeping their names. On the analysis machine, run this in Bash from a fresh directory containing those files. If either input is missing from the checksum file, neither report is generated:

```bash
(
  set -o pipefail
  if ! sha256sum -- trace.txt kernel.btf | cmp -s -- - typed-inputs.sha256; then
    printf '%s\n' 'Checksums do not match trace.txt and kernel.btf' >&2
    exit 1
  fi
  fgreport -P -o without-btf.html trace.txt -- --no-config --no-btf &&
    fgreport -P -o with-kernel-btf.html trace.txt -- --no-config --btf kernel.btf
)
```

Compare the same call in the Timeline **Errors** panel, then use **trace lines** to check the original `ret=`. For example, if BTF confirms the function returns `void`, a negative value is not classified as an errno returned by that function; the recorded value is unchanged. BTF can't add arguments that were not recorded or supply source line numbers. For call sites or inline frames, [check the matching debug image and line table](guide.en.md#check-the-kernel-image-and-line-table).

# FuncGraph desktop preview: first run

This Linux x86_64 archive includes KernelShark, the FuncGraph plugin, a raw decoder, and synthetic recordings. It is not a Python wheel. Launch it as your regular desktop user, without `sudo`. The archive's Chinese guide is `打开说明.md`.

Skip to: [Open a recording](#open-your-own-recording) · [Convert to HTML without a desktop](#generate-html-without-starting-the-desktop) · [Troubleshoot startup](#if-something-does-not-start).

## Before you start

- **Want a preview without installing anything?** Open `离线交互报告.html` from the extracted archive in a browser. It needs no Qt, decoder, or server.
- **Just want HTML for your own `.dat`?** [Use the archive's command-line tools](#generate-html-without-starting-the-desktop). No need to start Qt, install a wheel, or build the decoder.
- **Want the native viewer?** The repository's portable build targets **Ubuntu 22.04 and 24.04 x86_64**. Opening a window still needs Python 3, a compatible glibc/C++ runtime, and X11 or XWayland with OpenGL. Older archives with the same filename can have different requirements; check the copy you have. On an incompatible system, [build on the target system](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark#build-the-bundled-ui--构建仓库自带的界面).

Keep the bundled `.so` plugins with the KernelShark build they shipped with. When upgrading, extract the new archive into its own directory instead of copying individual binaries or plugins over the old build.

### Check whether your archive bundles Qt

The archive filename is reused across releases. For example, **v0.9.14 targets Ubuntu 24.04 x86_64 and uses the system Qt packages listed in its own `README.md`**. On Ubuntu 22.04, even a successful `./start --app --check-launch` doesn't establish compatibility: opening a window can fail with `libglut.so.3.12` missing, and both KernelShark and that archive's decoder require newer glibc. Don't replace system libraries to make it work. Open the included `离线交互报告.html` in a browser, or use a compatible machine to generate HTML for your own trace.

To check your copy, run this from the extracted `FuncGraph-Desktop-Preview` directory:

```bash
test -s build/kernelshark/bin/qt.conf &&
test -s build/kernelshark/lib/libQt5Core.so.5 &&
test -s build/kernelshark/qt-plugins/platforms/libqxcb.so &&
printf '%s\n' 'Bundled Qt files present'
```

If the line appears, start with the supplied Qt rather than installing system Qt. This checks for files, not a working graphics runtime: run `./start` to try the demo. If it prints nothing, check that you extracted the whole archive and are in the right directory. An older or slim build may use system Qt; follow the `README.md` or `打开说明.md` included in that download. This check does not tell you whether the separate raw decoder is static.

### Tell the desktop viewer and static decoder apart

Run `file` from the same extracted directory. It does not launch either program or require a graphical session:

```bash
LC_ALL=C file -L -- build/kernelshark/bin/kernelshark build/kernelshark/bin/funcgraph-raw-decode
```

| Line | How to read it |
| --- | --- |
| `kernelshark` | Even the portable archive shows `dynamically linked`. Qt and the `.so` plugins ship alongside it. The trace libraries are statically linked into `libkshark.so.2`, which the desktop and plugins share. Opening a window still uses the host runtime and graphics stack. |
| `funcgraph-raw-decode` | `statically linked` means the decoder does not need host shared libraries, but it still needs compatible Linux x86_64. HTML conversion also needs Python 3. If it says `dynamically linked`, conversion can still require a matching glibc or other shared libraries, even without the GUI. |

If either line says `cannot open`, check the directory and extraction before drawing conclusions about linking. Recognizing the files does not prove that they run on this host. To test them, use `./start` for the GUI and the [HTML conversion command](#generate-html-without-starting-the-desktop) for the decoder.

### Verify the desktop download

Download `SHA256SUMS` and the desktop archive from the **same GitHub release**, and put them in the same directory. The archive has the same filename across releases, so don't reuse a checksum file from another version. Run this from the download directory; you do not need the wheel or source archives to check this one file:

```bash
(
  set -euo pipefail
  archive=FuncGraph-Desktop-Preview-linux-x86_64.tar.gz
  awk -v file="$archive" '$2 == file { entry = $0; count++ } END {
    if (count != 1) { print "Expected one SHA256SUMS entry for " file > "/dev/stderr"; exit 1 }
    print entry
  }' SHA256SUMS | sha256sum --check -
)
```

Continue to extraction only when this prints `FuncGraph-Desktop-Preview-linux-x86_64.tar.gz: OK` and exits successfully. If the check fails, confirm that both downloads came from the same release and download again if necessary. For an archive you built locally, use the matching `.tar.gz.sha256` file produced by the packager instead.

## One minute: open a demo and inspect a call

Run this in the download directory. The command creates a new directory and starts the app only after extraction succeeds. If `desktop-preview` already exists, set `install_dir` to a directory name that doesn't exist yet. Don't overwrite a previous version or a partial extraction. Run the other commands in this guide from the newly extracted `FuncGraph-Desktop-Preview` directory:

```bash
install_dir=desktop-preview
mkdir -- "$install_dir" &&
  tar -xzf FuncGraph-Desktop-Preview-linux-x86_64.tar.gz -C "$install_dir" &&
  cd -- "$install_dir/FuncGraph-Desktop-Preview" &&
  ./start
```

1. Select `read_value` in **FuncGraph Timeline**. Hover to read the complete name. If the slice is too narrow to click, zoom in or [open the call from Events](#inspect-a-call-without-clicking-its-slice).
2. Read about this invocation in **Selection Details**, then switch to **Call Tree** to see how it is nested. To check the underlying recording, return to the details and use **Events → Entry event** or **Return event**.
3. To view the same demo without running the desktop app, open `离线交互报告.html` from the archive directly in a browser. No local server is needed.

## Exercise 1: make Events follow the timeline

```bash
./start Demo/events-browsing.dat --no-preset
```

1. Open **Events**. In the time menu, choose **Follow visible timeline** unless the button already reads **Visible time**. You can also right-click the time ruler and choose **Follow timeline in Events** from another page.
2. Open **Tools → Go to time…**. Choose **Offset from trace start**, enter `320 ns` in **Time / Start** and `639 ns` in **End**, then click **Go**. With no other filters, the Events time menu shows **20 of 1,536 events** and bounds `1.000000320 s` to `1.000000639 s`. The count includes both entry and return events, not just calls.
3. Choose **Capture visible range**. The time button changes to **Timeline range**. Use **Go to time…** again with offsets `640 ns` and `959 ns`. The timeline moves, but Events keeps the original bounds and rows: the first event is still at `1.000000320 s`.
4. Choose **Follow visible timeline** again. The time menu now shows `1.000000640 s` to `1.000000959 s`, and the first event is at `1.000000640 s`. There are still **20 of 1,536 events**, but they are different rows. To verify that zooming also updates the list, keep the start at `640 ns` and use **Go to time…** with an end of `799 ns`. The menu now shows **10 of 1,536 events**.

For your own recording, hold `Ctrl` and scroll over the time ruler or plot to zoom; use `Shift` + scroll to pan. In **Visible time** mode, check **Start** and **End** in the time menu and **Time Stamp** in the table, not just the count. The count can stay the same while the rows change; the rows themselves can stay the same if no matching event crosses the boundary. Hover an Events row to see its time on the timeline without changing the selection or A/B markers. For a fixed interval, **Zoom timeline to this range** brings it back into view. **Back to view** returns to the prior viewport; **Undo scope** instead restores the previous Events filters and reading position.

| To do this | Choose in the Events time menu |
| --- | --- |
| See the events in the part of the timeline you're viewing | **Follow visible timeline** → **Visible time** |
| Keep one interval while looking somewhere else on the timeline | **Capture visible range** → **Timeline range**, or set both markers and choose **Use A/B interval** → **A/B range**. Moving A or B later doesn't update the captured range. |
| Remove only the time restriction | **All time**. Other filters still apply. |

**If the list doesn't look right:**

- **A recording also opens in All time or a fixed range:** **Start with visible time** is a preference for newly opened recordings, not a way to change the current Events scope. A restored session keeps its saved scope. To change it now, choose **Follow visible timeline**. **Move timeline** only controls the reverse direction: what happens to the timeline when you select an event.
- **The current window has no matching rows:** [Rule out time and other filters first](#check-why-the-events-table-is-empty). An empty table does not mean nothing was recorded.
- **The event is in another buffer:** When several streams are loaded, **All streams** does not restrict the recording source; other filters still apply. Pick the entry ending in `/ buffer-name` to check just that buffer. To generate HTML for it, reselect the buffer in **Tools → Analyze with FuncGraph → Trace buffer**; choosing a stream in Events does not change the report dialog's selection.
- **A selected event is shown in a preview, but not in the list:** The selection can stay outside the visible interval while you zoom or pan. Its table row reappears when the interval includes it again and the other filters match. Once the selected row is in scope, press `C` to scroll back to it. In a narrow table, use **Tools → Show all columns** to see additional fields.

### Check why the Events table is empty

**Try it:** Keep `Demo/events-browsing.dat` open. With no other filters and **Visible time** active, use **Go to time… → Offset from trace start** to open `653 ns` through `671 ns`, between two events. The table says **No matching events in the visible time window.** Choose **All time**: all **1,536** events return, but the timeline stays on the narrow window. Choose **Follow visible timeline** again to see the table empty out.

In your own recording, change one setting at a time to see what hid the row:

| What you see | Next step |
| --- | --- |
| An empty window in **Visible time** | If **Previous match** or **Next match** is available, use it to pan to a match without changing the zoom or filters. To check the entire recording, select **All time**; it removes only the time restriction. |
| The row is still missing in **All time** | Check the recording stream, CPU, event type and task separately. Use the arrow beside **Clear filters** (or **Undo scope**) to clear one filter. Clicking **Undo scope** itself restores the prior scope and reading position rather than clearing all filters. |
| The table stays empty after clearing Events filters, or says **Native filters hide all events.** | Check the main **Filter** menu. **Clear filters** in Events leaves native filters in place. If the row is still missing, [check the same buffer in the original recording](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.md#check-for-an-event-in-the-original-recording) before deciding to record again. |

### Browse events without moving the A/B markers

Use the same recording from Exercise 1. Choose **All time** so events outside the current view stay in the table, and uncheck **Move timeline**. If A/B are set, note their timestamps in **Marker A** and **Marker B** before trying the steps.

1. Zoom into an early part of the recording. Hover over different rows in **Events**: the hovered row is highlighted, and a time cursor appears only if the event is in the current timeline window. Hovering changes neither the selected event nor A/B.
2. Click a row, then use the arrow keys to browse. The selection changes, but the timeline view and A/B stay put. If **Move timeline** is enabled, selecting an event can instead move the view and the active marker.
3. Right-click a row outside the timeline window and choose **Show in timeline**. For a quick example, press `Ctrl+End` in the table and right-click the last event after zooming into the start of the recording. It locates that event at the current zoom without moving A/B or enabling **Move timeline**. Use **Back to view** to return to the previous viewport; this does not undo the Events selection. To have the list follow zooming again, choose **Follow visible timeline**.

### Filter and copy one event

```bash
./start --events-filter-demo
```

1. Open **Events** and choose **All time** to see the sample's two CPUs and two event types. On your own recording, you can keep **Visible time** or a fixed interval; you don't have to clear the time restriction first.
2. Right-click a `funcgraph_entry` event and choose **Filter Events → This CPU and event type**. The list keeps events of the clicked row's CPU and type. The time button, timeline viewport, and A/B markers stay put. If the action is missing, check that both the CPU and type can still narrow the list.
3. Right-click the row you want to check and choose **Copy event**. It copies that row, not the table, and you don't need to select it first. In the pasted text, check `Event #`, `Timestamp` (nanoseconds), and `Stream` to identify it. The copy includes the full `Info` text even when the table clips it. Check for sensitive fields before sharing.
4. Use **Undo filter** to restore the earlier filters and reading position. To undo capturing a time range on its own, use **Undo scope**. To remove just the time restriction, choose **All time**; this keeps CPU and event-type filters.

### Find a copied event again

In **Events**, click **Find events** or press `Ctrl+F`, then set the match mode to **full match**:

| What you copied | Search column | What to enter |
| --- | --- | --- |
| `Event #` from the same workspace with the same recordings loaded | **#** | Enter just the number. It is the original row number, not the row's position in the filtered table or a Text line number in HTML. |
| `Timestamp` | **Time Stamp** | Enter the number with `ns`, for example `1000222000 ns`. You can also enter the equivalent `1.000222000 s`. Without a unit, the input is read as seconds. |

Press `Enter` to search. Multiple events can share a timestamp; use **Prev** / **Next**, then check the **CPU**, event type, and **Stream**. If the set of loaded recordings has changed, don't assume the same row number identifies the same event. Uncheck **Move timeline** first if you want to check a row without moving the viewport or A/B markers.

If you see **No matches**, choose **All time** and search again, then check CPU, task, event-type, recording, and native filters. Exact lookups still respect the current filters. Try the timestamp above on [the wake-flow sample's `sched_waking` event](#find-a-copied-desktop-event-in-html): look for CPU 0, recording task `worker` (PID 43), and `pid=42` in the payload.

### Inspect a call without clicking its slice

Use the [event-filtering demo](#filter-and-copy-one-event) (`./start --events-filter-demo`). This recording has two `read_value` calls. Use a recorded endpoint to open the right one without relying on the slice label or width:

1. In **Events**, choose **All time**, clear any CPU or event-type filter from the previous exercise, and uncheck **Move timeline**. Use **Find events → Time Stamp** with **full match** to find `1000000310 ns`. Verify that it is the `funcgraph_exit` on CPU 1 for `worker` (PID 42).
2. Right-click that row and choose **Inspect call in FuncGraph** (or select it and click **Inspect**). **Selection Details** opens the `read_value` that lasted `209 ns`, not the later `200 ns` call with the same name. The selected event remains the CPU 1 return even though this call started on CPU 0. Inspect leaves the time window and A/B markers unchanged.
3. If you also want to see the slice, click **Locate** in **Selection Details**. It adjusts the viewport when needed. **Back to view** restores the previous viewport; **Back to Events** instead takes you back to the original row and search.

On your own recording, a missing entry or return can prevent inspection of a complete call. Check the original rows rather than choosing a nearby call with the same name. For an inline frame, start from the real callee's event: the inline frame itself has no Events row.

## Exercise 2: jump from an inline slice to source

```bash
./start --inline-demo
```

The demo selects `read_value` and shows its caller source. In **Source**, click **Inline tracks** (under **More** in a narrow pane). Like the HTML timeline, the inline slices are inserted above the real callee, outermost first. Select `prepare` or `decode` and check that the source pane jumps to the corresponding line. Inline slices are source context recovered from debug information, not extra recorded calls. If nested calls inherit one recorded return site, the shared context is drawn once; the recorded calls and their Events rows remain separate. A shared return site alone does not prove a tail call.

If your own trace shows a **Definition** but no **Call Site** inline chain, check the recorded return address and the preset's matching debug image. If the chain is already in **Call Site**, use **Inline tracks** to reveal it and check whether CPU or call-depth filters hide the recorded call. A slice without a label may simply be too narrow; hover or zoom in before looking for missing metadata.

The example uses bundled source and DWARF. In addition to the desktop runtime, it needs `addr2line` and `pyelftools` in the `python3` environment used by the launcher. It does not need your kernel image or preset. On Ubuntu 24.04:

```bash
sudo apt install binutils python3-pyelftools
```

### Compare the same recording in HTML

Run this from the extracted directory. If the output file already exists, choose another name. The report uses the bundled source and debug image; there is no need for a network connection or a desktop session.

```bash
python3 ./funcgraph.py --no-config --timeline --text-view --report-mode single \
    --fast --func-links --highlight-code --no-btf --base-url '' \
    --vmlinux Demo/Inline/inline-demo.elf --kernel-src Demo/Inline \
    --output desktop-inline-demo.html Demo/Inline/inline-demo.dat
```

1. In HTML **Timeline**, turn on **Inline**, enter `^read_value$` in **Find function**, and press Enter. Compare `prepare → decode` directly above `read_value` with the desktop's **Source → Inline tracks**. You may also see those frame names above `root`; don't count them as extra entries to `read_value`.
2. On the desktop, right-click the recorded `read_value` slice and choose **Original events → Entry event**. In HTML, click the first line number under **trace lines** to open **Text**. Both show an entry time of `1.000000101 s` (CPU 0, PID 42); HTML Find also has only one `read_value` match.

This demo does not cover shared return addresses or tail jumps. To distinguish that evidence, try the [HTML comparison exercise](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/examples.md#use-text-to-distinguish-a-shared-return-site-from-a-tail-jump).

### Check apparent duplicates against the recorded calls

If the same name seems to appear twice, or several nested calls open the same **Call Site**, compare the original events before counting calls:

1. Turn off **View → Inline frames** and look at the same interval. The dashed inline slices disappear; the recorded call slices stay. Use **Call Tree** to check how the recorded calls are nested.
2. Right-click each recorded slice and choose **Original events → Entry event**. In the same workspace, compare **Stream** and **Event #** in **Events** (or use [Copy event](#filter-and-copy-one-event)). Two different entries are two recorded calls, even if they have the same function name or timestamp.
3. Turn on **Inline frames** again. A nested chain can share one inline source context when its calls inherit the same return address; that does not merge their entry or return events. Check **Return address** in the call details when present. A shared return address alone is not proof that a tail jump executed.

The [HTML exercise with a shared return site](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/examples.md#use-text-to-distinguish-a-shared-return-site-from-a-tail-jump) shows how to verify the entries in **Text** and how to read an optional **tail jump (static)** badge separately.

## Exercise 3: open the same call in HTML

```bash
./start Demo/selection-filters.dat --no-preset
```

1. Press `Ctrl+K`, find PID `42`, and choose **Open FuncGraph Timeline**. Select a `child` slice and note its entry time and CPU. This sample has two `child` calls on different CPUs, so the name alone doesn't identify the selection.
2. Click **HTML report…** (or **View → HTML report…** if the toolbar button doesn't fit). Keep the preselected trace buffer and task, and leave **Open with selected call** checked. Keep **Open Timeline at: Current Timeline view** to open at the same time range. Choose **Output → Save as…** if you want to keep the HTML, then click **Generate Report**.
3. In the browser, the selected call's details open without a new search. With **Timeline + Text**, use **trace lines** to check its entry time and CPU against the row in KernelShark **Events**. [If a browser doesn't open, check the status bar for the file path](#save-and-check-the-html-you-will-share).

### If HTML does not show the selected slice

| What you see | How to recover the call |
| --- | --- |
| Details open with **The selected call is hidden by the Timeline display settings.** | The record is still in the HTML. Under **Timeline → Tools**, choose **All CPUs** or **All levels** as needed to clear inherited display limits. No need to regenerate. |
| Details open, but the entry is outside the visible time range | Opening the details doesn't change the range chosen in **Open Timeline at**. Zoom out in HTML, or generate again with **Fit report**. **Time filter** trims data; it isn't a zoom control. |
| The page says **Selected call not included** | The record was left out of this HTML. Return to KernelShark with the original task and **Trace buffer**. Set **Export CPU** to **All CPUs**, clear **Time filter** and **Function roots (regex)** under **Advanced options**, leave **Open with selected call** checked, and regenerate. Changing display filters in HTML can't restore an omitted call. |
| **Open with selected call** is disabled in the dialog | Reselect the original task and buffer, or select a call in the other task before generating. The dialog won't substitute a call of the same name. |

Try this with the sample: select the later `child` on CPU 1. In the report dialog, set **Export CPU** to **CPU 0** and enter `^child$` in **Advanced options → Function roots (regex)**. This exports only the `child` on CPU 0. HTML says **Selected call not included** rather than substituting it for the CPU 1 call. Widen the export as shown in the table, then verify the CPU 1 entry in **trace lines**. Use both restrictions for this exercise: **Export CPU** filters call trees, so picking only **CPU 0** can still keep a child on CPU 1 when the tree started on CPU 0.

### Keep a wait that spans CPUs in the HTML report

```bash
./start Demo/wake-flow.dat --no-preset
```

1. Press `Ctrl+K`, find PID `42`, and choose **Open FuncGraph Timeline**. Set the timeline's **CPU** to **CPU 0** and select the wakeup-to-resume phase in the **Off-CPU** lane. In **Related events**, the task switched out on CPU 0, but its wake-up and switch-in were recorded on CPU 1. The lane's CPU filter uses the switch-out CPU, so the wait is still visible on CPU 0.
2. Click **HTML report…**. Keep the task and buffer, and leave **Open with selected wait phase** checked. Temporarily set **Export CPU** to **CPU 0** to see the warning about the missing CPU records. Click **Use All CPUs** before generating; it clears the export restriction but keeps CPU 0 as the report's opening display filter. Leave **Advanced options → Time filter** blank to preserve the events outside the opening viewport as well.
3. Generate with **Timeline + Text**. The report opens on the same wait phase; the call or wait lanes initially use the inherited display CPU. Choose **Timeline → Tools → All CPUs** to show any lanes hidden only by display. If export filters actually removed an event, changing the display filter cannot recover it: return to KernelShark and regenerate with a wider export scope.

### Find a copied desktop event in HTML

Use the same `Demo/wake-flow.dat` recording. In **Events**, choose **All time** and clear any CPU, task, or event-type filter that hides `sched_waking`. Right-click the `sched_waking` row on CPU 0 and choose **Copy event**. The copied row shows `Timestamp: 1000222000 ns`. The recording task is `worker` (PID 43); `pid=42` in **Info** is the task being woken, not the event's recording PID.

From the extracted archive, generate an unfiltered report with Text included:

```bash
python3 ./funcgraph.py --no-config --timeline --report-mode single --output copied-event.html Demo/wake-flow.dat
```

1. Open `copied-event.html`. In **Timeline → Tools → Go to…**, choose **Recorded timestamp**, not **Offset from report origin**. Paste `1000222000 ns` into **Start / center**, enter `1000250000 ns` in **End (optional)** for the demo, and click **Go**. Keep the `ns` suffix: without it, this mode reads the number as seconds. The command zooms to the interval; it doesn't select an event.
2. Switch to **Text** and find `sched_waking:`. The matching line shows `1.000222000` seconds, CPU 0, `worker-43`, and `pid=42` in the payload. Match the timestamp, CPU, event type and payload, not the line number: KernelShark's `Event #` is not an HTML Text line number.

For your own recording, use the same file and buffer. Do not compare timestamps after applying a desktop time offset to one copy. If the HTML has no **Recorded timestamp** option, use **Text** to check the original rows rather than pasting the number as a report-origin offset. If the row is absent, check that Text and events are shown, and that generation did not filter it out. If conversion fails or the row is still missing, [check the original event rows without relying on HTML](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.md#check-for-an-event-in-the-original-recording).

## Open your own recording

```bash
./start "/path/to/trace.dat" --no-preset
```

Use an uncompressed trace-cmd container, or [extract a `.dat.gz` first](#open-a-gzip-compressed-recording). You can also open ftrace text with timestamps, CPU and task/PID columns by replacing the path with your text file. For timestamp-free ftrace text, uftrace directories, or JSONL, use the [HTML reporting workflow](https://github.com/pengdonglin137/FuncGraph#already-have-a-trace-generate-a-report-directly).

Press `Ctrl+K`, find a task or PID, and choose **Open FuncGraph Timeline**. If you have a CPU result selected, choose a task instead. Scheduling-only recordings show events and waits, but contain no function calls.

For source, use a [kernel preset](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark#kernel-preset--内核预设) with the matching image and source tree.

### Open a recording without changing directories

If your terminal is already in the recording's directory, call `start` by its full path. The recording path is relative to that terminal's working directory, not to the extracted archive:

```bash
"/path/to/FuncGraph-Desktop-Preview/start" --no-preset -- "trace with spaces.dat"
```

Replace both paths and keep the quotes. The `--` also lets you pass a filename that starts with `-`. This uses the archive you named, even if a different copy is registered. You don't need a wheel or registration, and you don't need to move the recording.

### Use an installed fgreport from any directory

You don't need to register anything to use `./start`. If you already have `fgreport` on `PATH`, you can select the extracted bundle for just this launch:

```bash
fgreport kernelshark --checkout "/path/to/FuncGraph-Desktop-Preview" \
    --no-preset -- "/path/to/trace.dat"
```

Point `--checkout` at the directory containing `start`, not at the archive or its `build/kernelshark` subdirectory. For this launch only, it overrides both the wheel's own desktop and any registered build, without changing the registration.

If the installed wheel already bundles KernelShark, `fgreport kernelshark TRACE.dat` uses the wheel's own runtime. Keep using `--checkout` to select this archive instead. For a wheel **without** its own desktop runtime, register this archive as the default by running this once from the extracted `FuncGraph-Desktop-Preview` directory:

```bash
./start --app --install-desktop
```

This points the **KernelShark (FuncGraph)** application menu entry at this bundle and records its absolute path for installed launchers without their own desktop runtime. It requires neither `sudo` nor a rebuild. Then run from any directory:

```bash
fgreport kernelshark "/path/to/trace.dat" --no-preset
```

#### Still opens the old version or fails after a move

First run `./start` from the new directory to make sure that bundle opens the demo. Then check how you normally launch it:

- **From a terminal:** Run `command -v fgreport` to check that the command comes from the environment you expect. If its wheel bundles an older KernelShark, re-registering won't change what the command opens without `--checkout`. Use the new bundle's `start`, pass `--checkout`, or upgrade the desktop wheel in that environment.
- **From the menu, or when the command relies on registration:** Extracting a new bundle or moving the old one doesn't update the saved path. Run `./start --app --install-desktop` again from the bundle you want to use. Switching back works the same way. There's no need to uninstall first. Use `fgreport kernelshark --uninstall-desktop` only to remove the menu entry **and clear the registration**; it does not delete the bundle or your recordings.

### Open a gzip-compressed recording

KernelShark cannot open `trace.dat.gz` directly. From `FuncGraph-Desktop-Preview`, replace the input path and run this to make an uncompressed copy without changing the original:

```bash
mkdir -- unpacked-trace &&
    gzip -dc -- "/path/to/trace.dat.gz" > unpacked-trace/trace.dat.part &&
    mv -- unpacked-trace/trace.dat.part unpacked-trace/trace.dat &&
    ./start "unpacked-trace/trace.dat" --no-preset
```

Make sure there's room for the uncompressed file. If `unpacked-trace` already exists, open the `.dat` you previously extracted or use a new directory name throughout the command. If `gzip` fails, the `.part` file is incomplete: don't open it. Check the download and available disk space before retrying. Keep the uncompressed `.dat` at the same path if you plan to [reopen a saved session](#resume-or-share-an-analysis).

### Generate HTML without starting the desktop

Haven't extracted the archive yet? [Verify the desktop download](#verify-the-desktop-download), then extract the entire archive into a new directory. If you use the extraction commands above, replace the last line, `./start`, with `pwd`. That prints your working directory without opening a window.

Extract the full archive on a compatible Linux host and run this from `FuncGraph-Desktop-Preview`. You need `python3` and a working bundled decoder, but no graphical session, Qt, compiler, or root access:

```bash
python3 ./funcgraph.py --no-config --timeline --report-mode single \
    --output desktop-sample.html Demo/trace.dat
```

Open the generated `desktop-sample.html` on a machine with a browser and find `read_value` in **Timeline**.

For your own recording, stay in the directory that holds it. You do not need to copy the `.dat` into the archive. Replace `/path/to/FuncGraph-Desktop-Preview` with the extracted path, replace the input filename, and choose an output filename that does not already exist:

```bash
python3 "/path/to/FuncGraph-Desktop-Preview/funcgraph.py" --no-config --timeline \
    --report-mode single --output "trace report.html" "saved recording.dat"
```

This example writes `trace report.html` in the current directory and leaves the recording unchanged. Copy only that HTML to a machine with a browser; the recipient does not need the desktop archive or a server.

If conversion reports missing shared libraries or `GLIBC_… not found`, first [check whether your archive has a static decoder](#tell-the-desktop-viewer-and-static-decoder-apart). With a dynamic decoder, convert on a compatible host or [use the universal wheel with local trace libraries on Ubuntu 22.04](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.md#convert-to-html-on-ubuntu-2204-without-the-desktop). You don't need Qt for command-line conversion.

## Resume or share an analysis

- **Resume your desktop workspace:** Choose **File → Sessions → Export Session** and save `workspace.json`. To reopen it, choose **Open Saved Session…** on the start page or under **File → Sessions**, or run `./start --session "/path/to/workspace.json"` from the extracted directory (do not also pass a `.dat`). To try this on the sample, capture an Events time range in [Exercise 1](#exercise-1-make-events-follow-the-timeline), save and close the workspace, then reopen it and check the timeline viewport and the Events start and end times.
- **Send a colleague a browser report:** [Save and check the HTML you will share](#save-and-check-the-html-you-will-share). To include filters or notes saved in the browser, also send the [Saved views JSON exported from that HTML](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/examples.md#hand-off-an-analysis-view). The recipient imports it into the same report and clicks the saved view name.

**Neither JSON contains the recording.** A browser Saved views JSON cannot replace the HTML or be opened in KernelShark. A desktop session JSON records the absolute path and modification time of each original `.dat`; moving the JSON and `.dat` together does not update those paths.

### Save and check the HTML you will share

1. In **HTML report…**, choose **Save as…** under **Output**, give the report a new filename, and click **Generate Report**. The default **Temporary preview** writes to a temporary directory, not a location meant for keeping the file. Keep **Timeline + Text** rather than **Timeline only (smaller)** if the recipient needs the original trace rows.
2. If no browser opens but the status bar says **Report saved at … (could not open browser)**, the HTML was written. Note the path in the message and open that file in a browser manually; no conversion is needed. If a dialog says generation or saving failed, open **Show Details** first. A file already at that location might be an older report.
3. Copy the `.html` you plan to send into another directory and open that copy directly. Check that the selected call opens, then follow **trace lines** and verify its entry time and CPU. If you're sharing a source excerpt, expand it in the copy too. The recipient needs only the HTML and a browser, not `fgview`, the original `.dat`, or a desktop session JSON. **Save As doesn't trim data:** neither the filename nor the starting viewport removes unrelated data. [Review the HTML and any attachments before sending](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/viewer.md#share-only-what-you-intend-to-send).

### Restore a recording referenced by a session

- **`Recording not found`:** Use the exact path in the error. Opening the JSON from a different directory doesn't change where KernelShark looks. Check every recording if the session used more than one.
- **`Recording changed since this session was saved`:** The modification time differs. An ordinary copy can do this even if the bytes are identical. A matching timestamp does not verify the recording's contents; check the original checksum or compare with the original before restoring a copy. Do not change timestamps to make a different recording pass the check.

If the path is vacant and its parent directory already exists and is writable, copy a **verified backup that still has the original modification time** into place. Replace both example paths. This command preserves timestamps and refuses to replace a file or symlink already at the session's path:

```bash
(
  set -eu
  backup='/path/to/verified-backup/trace.dat'
  saved='/path/from/the-error/trace.dat'
  if [ -e "$saved" ] || [ -L "$saved" ]; then
    printf 'Refusing to replace: %s\n' "$saved" >&2
    exit 1
  fi
  cp --preserve=timestamps --no-clobber --no-target-directory -- "$backup" "$saved"
)
```

Reopen the original `workspace.json` and confirm the saved Events range or A/B markers. If the required path isn't available on this machine, the backup lost its original timestamp, or you only have a different recording, open the `.dat` directly at its current path and export a **new** session after reapplying your settings. To share the investigation without recreating the desktop paths, send a browser report instead.

## If something does not start

### Read the installed fgreport error

If the error contains `Bundled KernelShark is unavailable`, the launcher stopped before reading your recording. Look for the reason after that phrase; you don't need to re-record or convert the `.dat`.

| Terminal says | What to do |
| --- | --- |
| `The Python wheel does not include KernelShark` | Download and extract the desktop archive if you don't have it, then use its `./start`. No need to reinstall the wheel to open a trace this way. |
| `its KernelShark runtime is incomplete` | The installed desktop files are missing or unusable. Use the archive's `./start` or pass [`--checkout`](#use-an-installed-fgreport-from-any-directory). Re-registering an archive won't override the incomplete wheel. [Check the wheel installation on its own](https://github.com/pengdonglin137/FuncGraph/blob/master/integrations/kernelshark/README.md#check-only-the-installed-desktop--只检查当前安装自带的桌面) before reinstalling. |
| `The registered checkout (…) is missing or incomplete` or `Cannot read registered KernelShark checkout:` | Use `./start` from the intact archive. To repair the saved path for the installed command, run `./start --app --install-desktop` from that archive. Use [`--checkout`](#use-an-installed-fgreport-from-any-directory) to bypass the saved path for one launch. |
| `Build it first:` | This launch selected a source checkout, not a release archive. Follow the build command in the error only if you intend to use that checkout. If you already have the archive, use its `./start` instead. |

If an older launcher gives only a generic hint, run `command -v fgreport` to identify which copy you're invoking, then [check whether your wheel contains the desktop files](https://github.com/pengdonglin137/FuncGraph/blob/master/integrations/kernelshark/README.md#check-which-wheel-you-have--核对-wheel-内容).

### Check the extracted archive

Run this from the extracted `FuncGraph-Desktop-Preview` directory as your regular user. It opens the demo only if the launcher check succeeds:

```bash
./start --app --check-launch &&
    ./start Demo/trace.dat --no-preset
```

1. `--check-launch` exits silently if it finds the executable and plugin and can access any explicitly selected config file. It does **not** parse the config, load Qt or the plugin, read the trace, or open a window.
2. The second command should open the bundled recording. If it fails, use the first error printed in the terminal to check the desktop setup. If it opens but your own recording does not, replace only `Demo/trace.dat` with your recording's quoted path. Relative paths start at your current directory.

| Symptom | Next step |
| --- | --- |
| `Bundled KernelShark is unavailable` from `./start` | Re-extract the full archive into a fresh directory; don't copy just `start` or `fgreport` out of it. If the error persists, [save a startup log](#save-a-startup-log). |
| `Permission denied` when running `./start`, or `Cannot start KernelShark: … Exec format error` | [Check the executable and its filesystem](#check-the-executable-and-its-filesystem) before changing any Qt settings. |
| `Cannot read config`, or an error parsing the config | Check the file selected by `--config` or `FG_CONFIG`. To rule out the default file too, [retry with a temporary config](#retry-without-your-config). `--no-preset` skips named preset selection, not the config file. |
| `could not connect to display` or `Failed to create context` | [Check X11 access and OpenGL separately](#check-x11-and-opengl-separately). If you only have a terminal, [convert the `.dat` without opening the GUI](#generate-html-without-starting-the-desktop). |
| `xcb` plugin found but could not be loaded, `GLIBC_… not found`, `GLIBCXX_… not found`, or a missing shared library | [Check what the executable and Qt plugins link to](#check-shared-libraries-without-opening-a-window). Start with the first named library or version error, not the last generic Qt message. |
| `Not a trace file` or `Cannot read trace` | Check the path and read permissions. Quote the path if it contains spaces. |
| `Not a binary trace-cmd recording` | For `.dat.gz`, [extract a copy before opening it](#open-a-gzip-compressed-recording). Otherwise, check that the file came from `trace-cmd record` or `fgcapture --raw`. Renaming it to `.dat` does not convert it. |

If the graphical session works but your shell sets custom Qt or library paths, retry the same demo without those overrides. This affects only the launched process:

```bash
env -u LD_LIBRARY_PATH -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH -u QT_QPA_PLATFORM \
    ./start Demo/trace.dat --no-preset
```

### Check the executable and its filesystem

Run these checks from the extracted `FuncGraph-Desktop-Preview` directory. They don't start the viewer or change permissions:

```bash
uname -sm
file -L -- build/kernelshark/bin/kernelshark
ls -l -- ./start build/kernelshark/bin/kernelshark
if command -v findmnt >/dev/null 2>&1; then
    findmnt -no TARGET,OPTIONS --target build/kernelshark/bin/kernelshark
fi
```

- **Wrong architecture or not an ELF executable:** The x86_64 archive's `kernelshark` should be an `x86-64` ELF executable, and the host should report `Linux x86_64`. This is the machine running the viewer, not necessarily the one that recorded the trace. If the file is damaged, [verify and extract the archive again](#verify-the-desktop-download). On a different architecture, use a compatible Linux x86_64 machine or [open an already generated HTML report](#before-you-start) in your browser. The archive's raw decoder is also built for x86_64.
- **No execute bits or a `noexec` mount:** Re-extract the verified archive into a new directory on a filesystem that permits execution, such as your home directory if it is mounted that way. Invoking `start` with Bash can get past a non-executable script, but cannot make the native binary runnable on a `noexec` filesystem. Don't use `sudo` or recursively change permissions. If `./start` runs but reports `Bundled KernelShark is unavailable` even though both files exist, check the native executable's permissions and mount too.

These checks do not test library loading or the display. Once the files are runnable, retry the bundled demo before replacing it with your own recording.

### Check shared libraries without opening a window

If the [bundled Qt files are present](#check-whether-your-archive-bundles-qt) but startup fails, run this inside the extracted `FuncGraph-Desktop-Preview` directory **on the machine that fails**. Use `ldd` only on a trusted, verified archive. Check the executable and both Qt plugins: a library needed only by a plugin won't appear when you check the executable alone.

```bash
for component in bin/kernelshark qt-plugins/platforms/libqxcb.so \
                 qt-plugins/xcbglintegrations/libqxcb-glx-integration.so; do
    path="build/kernelshark/$component"
    printf '\n%s\n' "$path"
    if [ ! -r "$path" ]; then
        printf 'Missing or unreadable bundle file: %s\n' "$path"
        continue
    fi
    env -u LD_LIBRARY_PATH -u LD_PRELOAD -u LD_AUDIT LC_ALL=C ldd "$path"
done
```

- **A bundled file is missing, or `libQt5Core.so.5` resolves outside the archive:** [Check the download and extract it again](#verify-the-desktop-download). In a Qt-bundled build, its path should lead to `build/kernelshark/lib/`. For an older build without bundled Qt, follow the guide that came with that download instead.
- **`libGL.so.1 => not found` or a missing `GLIBC_…` / `GLIBCXX_…` version:** The portable build still uses the host's graphics libraries and glibc/C++ runtime. Check the [supported host requirements](#before-you-start); use a compatible host or rebuild there rather than replacing system libraries or adding symlinks.
- **All three files list their dependencies without errors:** This does not test the display connection or create an OpenGL context. [Check both from the same terminal](#check-x11-and-opengl-separately).

### Check X11 and OpenGL separately

Run this in the **same terminal and as the same user** you use for `./start`. It needs `xdpyinfo` and `glxinfo` but doesn't launch KernelShark or read your recording. If a probe says `command not found`, that check is unavailable, not a graphics failure.

```bash
printf 'DISPLAY=%s\n' "${DISPLAY:-<unset>}"
xdpyinfo >/dev/null && printf '%s\n' 'X11 display is reachable.' && glxinfo -B
```

| What the probe shows | Next step |
| --- | --- |
| `DISPLAY=<unset>`, `unable to open display`, or an authorization error | X11 access was not verified. Open a terminal in your desktop session and retry without `sudo`. Don't guess a display number or relax X server access controls. On a headless machine, [generate HTML instead](#generate-html-without-starting-the-desktop). |
| `X11 display is reachable.`, then a GLX visual or context error | The display is reachable, but this GLX probe did not get a usable OpenGL context. Read the output, not just the exit status: `glxinfo` can print an error and still exit with `0`. Check the graphics environment before retrying; changing the trace won't help this probe. |
| `X11 display is reachable.`, followed by OpenGL renderer and version lines with no GLX errors | The probe worked in this terminal. It doesn't load the bundle's Qt plugins or test KernelShark itself. If the demo still fails, [save its startup log](#save-a-startup-log). |

### Save a startup log

If the window never opens, reproduce the error from a terminal with the bundled demo, not your own recording. This shows errors in the terminal and saves them to a new file under the path printed as `Startup log:`. The demo start adds Qt plugin diagnostics for this process only.

```bash
(
    set -eo pipefail
    log=$(mktemp "${TMPDIR:-/tmp}/funcgraph-startup.XXXXXX")
    printf 'Startup log: %s\n' "$log"
    (
        printf '%s\n' 'Checking launcher files'
        ./start --app --check-launch || exit "$?"
        printf '%s\n' 'Starting bundled demo'
        QT_DEBUG_PLUGINS=1 ./start Demo/trace.dat --no-preset
    ) 2>&1 | tee "$log"
)
```

If the log stops before `Starting bundled demo`, follow the launcher or config error, not the Qt advice. After that line, look for the first concrete failure: for example, a missing library named before a generic `xcb` error, or a failure to connect to the display. Close the demo normally if it opens. The log may contain local paths; review it before sharing.

### Retry without your config

From the bundle directory, use an empty config for this run without editing your own. The temporary file is removed after you close KernelShark:

```bash
(
    set -e
    temp_config=$(mktemp)
    trap 'rm -- "$temp_config"' EXIT
    ./start --config "$temp_config" --no-preset Demo/trace.dat
)
```

If the demo opens only with the empty config, inspect the config you normally use before retrying your recording. This check bypasses FuncGraph presets and defaults, not KernelShark's saved window settings.

### Once the viewer opens

| Symptom | Next step |
| --- | --- |
| `Ignoring incompatible FuncGraph plugin` or the FuncGraph tools are missing after mixing files from different builds | Extract a matching archive into a fresh directory. If you built it yourself, rebuild the GUI and the plugin together. |
| The ordinary demo opens but the inline demo lacks source | Check terminal errors, `addr2line`, and whether `python3` can import `pyelftools`. Make sure you extracted the whole `Demo/Inline` directory. |
| An inline slice looks like a duplicate call | [Check the original entry events](#check-apparent-duplicates-against-the-recorded-calls) instead of counting slice labels. |
| Selecting an Events row moves the timeline or a marker unexpectedly | [Turn off **Move timeline** and locate a row only when needed](#browse-events-without-moving-the-ab-markers). This does not turn off **Follow visible timeline**. |
| A copied event cannot be found | [Check the search column, time unit, and active filters](#find-a-copied-event-again). |
| HTML doesn't open the selected call, or the slice isn't visible | [Distinguish a hidden slice from an omitted call](#if-html-does-not-show-the-selected-slice). |
| Events has no matching rows, or the timeline shows no complete calls | [Check what was recorded for the task](#check-what-was-recorded-for-the-task). An empty list and an incomplete call are different symptoms. |

#### Check what was recorded for the task

1. **Rule out display filters.** In Events, use **All time** to remove only the time restriction and **All streams** (when available) to look across the loaded buffers. If the rows are still missing, [check the other Events filters](#exercise-1-make-events-follow-the-timeline). **Clear filters** in Events leaves native filters in place; check those separately in the main **Filter** menu.
2. **Look for function records for the task's PID and stream.** Open **Find events**, select the **Event** column and **contains**, then search for `funcgraph_entry` (or `fgraph_retaddr_entry`) and `funcgraph_exit` separately. Check the PID and stream of the matching rows, not just the task name. An entry without a matching return is not a complete call; even seeing both event types does not guarantee they pair. The task picker's **Function events only** means an entry was recorded, not that a complete call was reconstructed. If you see only scheduler events, you may still have off-CPU waits, but those events cannot produce function slices.
3. **Check coverage before recapturing.** Open **View → Recording coverage…** for the selected timeline task. It distinguishes complete calls and waits from records that could not be paired or decoded, and reports any known event loss. If no function records are visible after the filter checks, verify the capture's tracer, task and CPU filters, and buffer. Missing records are not proof that the function never ran.

To see the difference without recapturing, run `./start --empty-task-demo`: PID 7 has recorded entries but no complete call. Click **Try PID 42** to see a task with complete calls in the same recording. Without a graphical session, [check the original event rows by PID in the same demo](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.md#check-function-entries-returns-and-scheduler-switches-by-pid).

For more practice, press `?` in Events, Call Tree, or the timeline for shortcuts in that view. Use `Ctrl+Shift+P` to search for commands. See the [desktop integration reference](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark) for more controls, presets, and build options.

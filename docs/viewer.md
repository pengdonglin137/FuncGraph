# Local Report Viewer

[简体中文](viewer.cn.md) · [User guide](guide.en.md) · [Command-line reference](cli.md#fgview)

`fgview` opens an existing report over read-only HTTP on your own machine. It
does not convert a trace or change how the report renders. If you have a raw
trace rather than a report, [generate a report first](../README.md#already-have-a-trace-generate-a-report-directly).

| What you want to do | Start here |
| --- | --- |
| Open a report you received, but don't know its format | [Identify the HTML entry point](#identify-the-format-without-the-generation-log) and check whether you need the whole directory. |
| Choose an output format before converting | [Compare offline HTML, Sidecar and Auto](#choose-a-report-format). |
| Open a report stored on another machine | [Run the viewer remotely and forward a local port](#open-a-remote-sidecar-in-your-local-browser). |
| Send the report and your investigation context | [Share a complete copy and hand off Saved views](#share-a-report). |
| Fix `Sidecar data needs HTTP`, a 404, or a checksum mismatch | [Match the error to the recovery step](#troubleshooting). |
| Investigate slow loading or filtering | [Check what is slow before changing the output format](#diagnose-a-slow-report). |

## Usage

| What you have | How to open it |
| --- | --- |
| A self-contained `.html` file, including offline Windowed Text | Open the file directly in a browser. `fgview` is optional. |
| A sidecar directory with `index.html` and companion resources | Run `fgview REPORT_DIRECTORY --open`. Pass the **directory**, not its `index.html`. |
| A sidecar archive, such as `mixed.report.tar.gz` | [Verify and extract the trusted archive](examples.md#share-and-reopen-a-sidecar), then open the directory that **directly contains `index.html`**, not the archive or the outer extraction directory. |
| A directory generated in `auto` mode | `fgview REPORT_DIRECTORY --open` works for either result. If the generation summary says `single`, its `index.html` also works offline. |

For example, if the extracted entry point is `received-report/mixed.report/index.html`, install FuncGraph and run:

```bash
fgview "received-report/mixed.report" --open
```

Replace the quoted path with your report directory. From a source checkout, use `./fgview` and give the report path from that location.

- The first output line is the exact URL to open. It contains a fresh random path for this server instance.
- The listener binds only to `127.0.0.1`. The default port is chosen automatically; `--port 0` also requests an available port. There is no public-interface binding option.
- No browser launches unless you specify `--open`. If browser launching fails, the server keeps running and you can open the printed URL manually.
- Stop the server with Ctrl+C. Its URL stops working; a new run has a different random path.
- `--help` lists options and `--version` reports the installed FuncGraph version.

### Confirm conversion wrote a report

1. **Check the exit status and output path.** A successful `funcgraph` run prints `Generated interactive visualization:` followed by the path it wrote. A relative path starts from the directory where you ran the command, not the recording's directory. In `auto` mode, check `Report entry:` for the exact `index.html` path. Use the table above to choose between opening the HTML and running `fgview`.
2. **If writing failed, retry the same input.** `Timeline: … slices` is printed before the report is written. If you also see `Error writing output file`, [fix the destination](#when-the-output-path-is-rejected) and retry with a new output name; don't open an old report that happens to be there. You don't need to record again or change the decoder.
3. **Check the evidence separately.** An output path confirms that a report was written, not that it has every call or event you need. `Resolved 0 … functions` counts source annotations, not calls. If the report has no function slices, [check for scheduling data](guide.en.md#read-a-timeline-with-zero-function-slices) or [find where the expected data is missing](guide.en.md#find-where-the-data-is-missing).

### Identify the format without the generation log

If you only received one HTML file, or got a report directory without its generation log, check the HTML itself. Replace `received.html` with the actual path. For a report directory, check its `index.html`. This check reads the file without running it:

```bash
grep -Eo \
  -e '^[[:space:]]*<script type="application/json" id="(fgDataManifest|tlData|cmpData)"[ >]' \
  -e '^[[:space:]]*<div id="textViewport" role="region" aria-label="Trace text">' \
  -- "received.html"
```

Read the matches in this order, not the order they appear in the file:

| Marker found | How to open the report |
| --- | --- |
| `fgDataManifest`, even if `textViewport` also appears | This is a sidecar. Run `fgview "trace-report" --open` on the **complete directory**. If you received only `index.html` or are missing `data-…/`, ask for the full directory or an offline export. Renaming or serving just the HTML won't restore missing data. |
| No `fgDataManifest`, but `tlData` or `cmpData` | This HTML embeds Timeline or Compare, respectively. Open it directly in a browser. A Compare report does not necessarily include Timeline. |
| Only `textViewport` | A generated Text-only report can open directly in a browser. Check that the Text rows you need actually appear; the marker alone doesn't prove the file is complete. If you expected Timeline or Compare, [check which views were generated](guide.en.md#a-report-tab-is-missing). |
| No match or a read error | The check did not identify the format. Verify the path, or ask the sender how the report was generated. |

Do not use the presence of `data-…/` as the test. When `auto` switches back to a single file, it retains older resources for tabs that haven't reloaded. Before sending only an offline `index.html`, copy it out of the report directory and open that copy to check the views and evidence you plan to share. These markers do not verify integrity or make an untrusted file safe to open.

### Open an updated directory report

| What changed | What to do |
| --- | --- |
| You regenerated into the same managed `sidecar` or `auto` directory | Wait for generation to succeed, then reload the printed `fgview` URL. Keep the viewer running. A tab that hasn't reloaded still shows the previous report and uses its original resources. |
| You moved the report, extracted a new copy, or replaced the whole directory at the same path | Stop the old `fgview` with Ctrl+C, run `fgview NEW_REPORT_DIRECTORY --open`, and use the newly printed URL. The old viewer stays attached to the directory it opened; a refresh won't switch it to the replacement. |
| You want to send only the new report | Generate it in a fresh directory, check it, then [archive the whole fresh directory](examples.md#share-and-reopen-a-sidecar). Don't pack a reused directory: it can still include data from older reports. |

Don't delete old `data-…/` folders while someone is viewing that generation. To keep both versions separate or reclaim disk space, generate and verify the replacement in a fresh directory first. Close the old tabs and viewer before archiving or removing the old directory. [Export Saved views](examples.md#hand-off-an-analysis-view) before leaving the old report if you need to return to it later; a regenerated report with different data won't accept those views.

### Recover saved views after restarting the viewer

An empty **Saved views** list doesn't necessarily mean bookmarks were deleted. Browsers store settings separately by scheme, hostname and port. `fgview` picks an available port by default, so restarting can change the origin. The fresh random path does not affect browser storage.

1. Check the port in the previous URL. If you used `127.0.0.1:9000` and the port is free, run `fgview trace-report --port 9000` again. Open the **newly printed URL** rather than reusing the old random path. Keep `127.0.0.1` instead of switching to `localhost`.
2. In the same browser profile, open the same report and check **Timeline → Tools → Saved views…**. Click the view name to restore it. Reusing the port finds the previous browser storage; it doesn't restore a view automatically or make bookmarks work across different report data.
3. If you must switch ports, browsers, or from offline HTML to HTTP, use **Import / export → Export views** from the original page while the bookmarks are available, or use an existing JSON backup. Open the matching report at the new address, choose **Import views…**, then click the view name. Copying `index.html` or the report directory alone doesn't transfer the bookmarks.

If import reports `different report data`, reopen the matching report. If all you have is a trimmed report from the same recording, [find the call again by entry time and return value](examples.md#find-the-same-call-when-you-only-have-a-trimmed-report) rather than trying to import the old view.

If the views are also missing at the original origin, check whether you switched browser profiles, cleared site data, or regenerated the report with different data. If a tab still shows the views along with a storage warning, [export them before reloading that tab](#when-the-browser-cannot-store-saved-views).

### When the browser cannot store Saved views

If the dialog says **Browser storage is unavailable or full** (or **Browser storage is unavailable**), new changes only live in the current tab. Even if the dialog confirms a save, the changed list may not survive a reload; you may see only the previously stored views afterward.

1. **Before refreshing or closing the tab**, open **Timeline → Tools → Saved views… → Import / export → Export views**. Keep the downloaded JSON. It contains the entire list shown in this tab, including views the browser could not store.
2. Open the **matching report** and choose **Import / export → Import views…** in **Saved views**. Select the JSON, then **click the saved view name** to restore the call or range. Importing alone does not move the Timeline.
3. If the warning still appears after import, **keep the JSON**: the imported views are usable in that tab, but you will need to import them again after reloading. If the original tab is already gone and there is no export, reopening the same URL cannot recover changes that only lived in that tab.

### When another tab changed Saved views

**Saved views changed in another tab** means another tab changed this report's stored list. The save, remove, or import was refused; **existing saved views were not overwritten**. Don't clear site data or keep retrying in the stale tab.

1. **Before reloading, keep what you need.** If a save just failed, write down the name, note, and the call or range you want to restore. **Import / export → Export views** backs up the saved list in this tab. The download contains neither the view that failed to save nor newer changes from the other tab.
2. **Reload the report** and reopen **Timeline → Tools → Saved views…** to see the updated list. To save a new view, find the call or range again and re-enter its name and note. If you were removing or importing views, check the updated list before retrying.
3. Import the backup only if you want to recover entries from the old list. Import merges lists, so it can bring back a view another tab intentionally removed. You can [keep only the views you want to recover](examples.md#share-just-one-saved-view) first.

### Open a remote sidecar in your local browser

If the report is on a headless capture machine and your SSH account is authorized to forward ports, you can read it without copying the whole directory. Both `fgview` and the SSH listener stay on their respective loopback interfaces. For a self-contained `.html` file, simply copy it and open it locally instead.

1. On the remote machine, start the viewer from the report directory's parent (without `--open`). Leave it running and keep the full URL it prints:

   ```bash
   fgview trace-report --port 9000
   ```

2. In a separate terminal **on your local machine**, start forwarding. Replace `analyst@capture-host` with your normal SSH login and leave the command running:

   ```bash
   ssh -N -o ExitOnForwardFailure=yes -L 127.0.0.1:9000:127.0.0.1:9000 analyst@capture-host
   ```

3. Open the exact URL from step 1 in your local browser. Keep `127.0.0.1`, the port and the random path; do not substitute the capture machine's hostname.

**Use the same port on both sides.** `fgview` checks the host and port sent by the browser; a different port returns `403`. If `9000` is busy on either machine, choose another port that's free on both, restart the viewer and the forward, and use the new URL. Press Ctrl+C in both terminals when finished. If SSH forwarding isn't allowed, [check what you are sending](#share-only-what-you-intend-to-send) and copy the complete report directory instead of exposing the viewer to the network.

## Choose a report format

| What you need | What to generate | What you open or send |
| --- | --- | --- |
| One file that opens offline or is easy to send | Start with the default: `fgreport -o trace.html trace.txt`. It automatically uses Windowed Text for large eligible reports. | `trace.html` |
| Keep one file, but start with Windowed Text even for a smaller trace | [Explicit `single-windowed`](#offline-windowed-html). It reduces the number of Text rows rendered at once, not the amount of HTML read from disk. | `trace-windowed.html` |
| Load Text and source chunks from disk only when needed | [Explicit `sidecar`](#generate-a-sidecar-report). Choose this if you and your recipients can run the local viewer. | The entire `trace-report` directory; open with `fgview trace-report --open`. |
| Apply the same size rule to a batch of reports | [`auto` with a byte threshold](#automatic-selection-above-an-explicit-byte-threshold). Use a dedicated output directory even if the decision is `single`. | Use `fgview` on the directory. Only an `Automatic report mode: single` result also opens by double-clicking `index.html`. |

If the recipient cannot run `fgview`, choose offline HTML before sharing. Windowed Text is a way to read a report, not a requirement to use HTTP. For browser Find across the whole trace or printing, switch to **Full Text**.

## Diagnose a slow report

- **Scrolling or switching to Text is slow:** If you're in **Full Text** and the **Windowed Text** button is available, switch back. This keeps fewer rows mounted, but a self-contained HTML file still has to be read in full. Regenerate an old report as [`single-windowed`](#offline-windowed-html) if you need that option offline.
- **The whole HTML is slow to open, but you mainly use Timeline:** Try [sidecar](#generate-a-sidecar-report) so the browser can defer reading Text and source chunks. This changes when data loads, not which calls the report contains. It doesn't cap total browser memory or make a large Timeline dataset smaller. Serving an existing HTML with `fgview` doesn't turn it into a sidecar.
- **The chart opens, but applying a filter is slow:** [Check whether the filter is waiting, running, or failed](#if-filtering-is-slow) before regenerating the report. If you only need to jump to a function by name, use **Find function** instead.
- **You just need to find one interval or task:** First zoom in Timeline or use the [Text filter](guide.en.md#57-unified-filter). Reset the zoom or clear the filter to see the rest without regenerating.
- **Timeline itself is too heavy, or you only need a subset:** Keep the original trace and generate a separate, smaller-scope report. Clearing a browser filter cannot bring back calls omitted at generation time.

These are two independent choices. For ftrace text input, the first command omits Text without selecting a time range. The second keeps Text but selects call trees by their **root call's start time**, not by overlap:

```bash
funcgraph --no-config --timeline --no-text-view --output trace-timeline.html trace.txt
funcgraph --no-config --timeline --time-range +800us:+830us --output trace-interval.html trace.txt
```

The `+` offsets are from the first input timestamp, not from the current Timeline zoom. A tree that started before the interval can be omitted even if it overlaps, and a selected tree can extend past the end. See [the range and trimming walkthrough](examples.md#generate-a-smaller-report-from-a-range) and the [CLI reference](cli.md#funcgraph). The commands ignore your saved config for a repeatable comparison.

### If Text is slow to open

After selecting **Text**, use the status message to decide whether to wait, recover a file, or ask for a different report. A working Timeline does not prove that Text has loaded.

| What the report shows | What to do |
| --- | --- |
| **Text omitted** | The report was generated without trace rows, even if it has a **Text** button. Neither waiting nor reloading can add them. [Match the call in Timeline](examples.md#match-a-call-when-text-is-omitted), or [regenerate from the original recording with Text](guide.en.md#a-report-tab-is-missing) if you need the original rows. |
| **Loading Text rows** with row counts | The viewer is reading Text chunks. Let it finish, or click **Back to Timeline** if shown and reopen **Text** later. No need to regenerate just because the rows haven't appeared yet. |
| **Unable to open text** with `404`, `size mismatch`, or `checksum mismatch`, and a **Retry** button | [Check how the report was opened and recover the original resource](#recover-missing-or-damaged-sidecar-resources). If only `index.html` was passed to `fgview`, reopen the directory instead. Once the correct resource is available in the running viewer, click **Retry**; switching renderers does not restore missing files. |
| **Unable to open text** with a **Reload report** button | Text initialization failed. Use **Reload report** to reopen the page and start Text initialization over. If the error returns, keep the exact message for troubleshooting. |
| **This browser cannot decompress report data** | Use a browser with gzip support or [regenerate uncompressed windowed HTML](#if-the-browser-cannot-decompress-the-windowed-report). Simply dropping the `gzip` option may leave compression enabled by default. |
| **Preparing Text…** or **Preparing Text navigation…** | The browser is preparing the view or its navigation index. Choose **Back to Timeline** if shown and you only need the chart; you don't need to regenerate the report. |
| **Finishing Text layout…** when opening Full Text | The browser is about to lay out all the rows and may stop responding briefly. If you only need one line, you can [reopen it in Windowed Text](#windowed-text-or-full-text) without waiting to use the Text toolbar. |

### Keep Timeline and source without Text

Want to inspect call-site code in Timeline without the line-by-line **Text** view? Run both commands from the repository root. The sample JSONL already contains user-space call sites, so you don't need to record again or supply a kernel image:

```bash
fgreport -P -o timeline-positions.html samples/sample_mixed.jsonl -- \
    --no-config --no-text-view --user-src samples
fgreport -P -o timeline-source.html samples/sample_mixed.jsonl -- \
    --no-config --no-text-view --user-src samples --keep-source
```

In both reports, enter `^receive_frame$` in **Find function** and press Enter twice to select the second invocation (`2 / 2 calls`). Both show the recorded call site `demo_mixed.c:49`, but only `timeline-source.html` has an excerpt. Scroll down in the details to **User call site source** and expand it if collapsed. The `MSG_DONTWAIT` call is highlighted there. `--keep-source` retains source the generator can resolve and read; for your own recording, supply [matching debug and source files](guide.en.md#check-source-and-types).

Both reports show line numbers under **trace lines**, but can't open the original Text rows. If you need to search original events or verify individual rows, remove both `--no-text-view` and `--keep-source`, or use a [sidecar that loads Text on demand](#generate-a-sidecar-report). Omitting Text does not redact a report; [inspect what it contains](#share-only-what-you-intend-to-send) before sharing.

### If you see a line number but no source code

Select the call or inline slice in **Timeline**. A `file:line` in **Call stack** or the inline chain is a source position. **trace lines → line N** opens a recorded row in **Text**, not a line of source code. An embedded excerpt and a ↗ link to a source website are separate from both.

| What you see | What to do first |
| --- | --- |
| The Timeline tooltip says **Select the call to retry** | Click the slice instead of waiting over it. In the call details, expand **Call site source** if it's collapsed. If the panel still shows an error, follow the row below for **Source not loaded:**. |
| A source panel such as **Call site source** or **User call site source** is collapsed | Expand it. A sidecar can load the relevant source chunk here; you don't need to open Text first. |
| **Loading source…** | The browser is reading and verifying the source chunk. Let it finish; don't regenerate the report. |
| The source panel shows **Source not loaded:** followed by HTTP 404, a size mismatch, or a checksum mismatch | The report resource failed to load; this isn't an address-resolution failure. Give `fgview` the **complete directory** containing `index.html`. If files are missing or from different generations, extract a fresh copy of the complete report and reopen it rather than editing the manifest. For a temporary failure, click **Retry** in the same panel once the resource is available again; you don't need to find the call again. |
| An inline slice says **Source excerpt not included in this report**, or a source position appears with no panel and no loading error | There is no excerpt for that selection in this report. Use the inline chain's source links if available. To embed the code, regenerate from the same recording with [the matching source inputs](guide.en.md#check-source-and-types). If Text was omitted, also check whether `--keep-source` was set. Refreshing or switching viewers will not add missing code. |
| The excerpt opens, but the ↗ link leads to a 404 or different code | The linked source page is separate from the report. [Check the link revision or omit the external link](examples.md#fix-a-kernel-source-link-without-changing-the-excerpt). Restoring sidecar resources won't change that URL. |

**If you only received a report:** For a loading error, ask for a complete copy of the **same report generation**. For an excerpt that was never included, ask for a **new report that embeds it**, not another copy of the old one. Identify the call by function, task and entry timestamp (or **trace lines → line N** in the same report); for an inline slice, also name the inline frame and its `file:line`. Recipients don't need the original source tree to read an embedded excerpt. Opening the ↗ link requires access to its source website.

### If filtering is slow

In Timeline, **Find function** highlights and jumps to matching names within the active filter. It neither loads the Text filter index nor changes the applied filter. To change the filter, open **Tools → Filter calls** and choose **Apply**. Text shows matching rows; Timeline dims unmatched calls and limits call statistics to matches. **Unapplied changes** means you have only edited the query.

- **Loading full-trace filter index…:** A sidecar may need to load its filter index even if Timeline is already visible. The filter evaluates the whole report, not just the visible time window. The previous result remains in effect until the new query finishes. To stop it without losing that result, focus the filter field and press Esc. **Clear** removes the applied filter as well.
- **Filter not applied:** The previous result is still in effect. For an HTTP 404 or checksum error, [check the report directory and companion files](#troubleshooting) rather than editing the query. Once the files are available, use **Retry filter** in Timeline; after editing the query, use **Apply** instead. [Try the recovery steps on a disposable report](#practice-restore-a-missing-filter-index).

## Share A Report

- **Self-contained HTML:** send the file. The recipient needs only a browser.
- **Sidecar:** send the complete report directory as an archive with its checksum.
  The recipient verifies it, extracts it into a fresh directory, and starts their own `fgview`. Don't send the
  printed `127.0.0.1` URL; it only works on the machine running that server.
  See the [pack and reopen walkthrough](examples.md#share-and-reopen-a-sidecar).
- **To point to one trace record:** Include the [Text line number or `#L…` fragment](examples.md#share-a-text-line). The recipient appends it to their own address for the same report. If the report says `Text omitted`, [check what Timeline can still show](examples.md#match-a-call-when-text-is-omitted).
- **To send evidence without the report:** [Copy and review just the relevant Text rows](examples.md#copy-trace-rows-without-sending-the-report). Copy follows the current Text visibility, not the scrollbar position.
- **To share statistics without the report:** [Choose a statistics CSV](#choose-a-statistics-csv) for a selected interval or for all calls included at generation time.
- **To include a position and notes:** Also send the [Saved views JSON](examples.md#hand-off-an-analysis-view). The recipient opens the matching report, imports the views, and clicks a saved name to restore it. Sharing the HTML or directory alone does not include views saved in the browser. If the recipient uses another output format, see [handoff between offline HTML and sidecar](examples.md#hand-off-between-offline-html-and-sidecar).

When sharing from KernelShark, [save the HTML and check the copy](../integrations/kernelshark/preview-guide.en.md#save-and-check-the-html-you-will-share). **Export Session** produces a [desktop session JSON](../integrations/kernelshark/preview-guide.en.md#resume-or-share-an-analysis), not a Saved views file that the browser can import.

### Check the received report before relying on it

Open the **copy being shared**, not the original tab. If someone points you to a `#L…` line or a saved view, use the same report they used. A successful archive checksum confirms the transfer; a visible Timeline confirms the chart opened. Neither check tells you whether a particular Text row or source excerpt is included and readable.

| What you need to verify | What to check in the received copy |
| --- | --- |
| A saved position and filter | After importing the JSON, click the saved name and check the call or range and the filter results. If the view imports but doesn't move the Timeline, [check the restore error](examples.md#if-import-succeeds-but-the-view-does-not-restore). |
| An original event or return record | [Open the agreed Text line](examples.md#share-a-text-line) and check its timestamp, task and value. **Text omitted** in the header or **Text view is not included in this report** under the selected call's **Actions** means the report was generated without Text. Ask for a report with Text or a reviewed copy of the specific rows. Running `fgview` on the same files won't add them. |
| An embedded source excerpt | Select the agreed call and expand **Call site source** or **User call site source**. Verify the highlighted code, not just `file:line` in **Call stack**. If there's only a position and no loading error, [check how the report was generated](#if-you-see-a-line-number-but-no-source-code); the recipient doesn't need to install a source tree to read an embedded excerpt. |
| A Text or source panel that fails after Timeline opened | For HTTP 404, a size mismatch or a checksum mismatch, [check the copy or restore the matching resource](#recover-missing-or-damaged-sidecar-resources). Don't substitute resources from a different report. |

Try all three parts of a working report in the [sidecar handoff example](examples.md#share-and-reopen-a-sidecar): select the second `receive_frame`, check `MSG_DONTWAIT` in the source panel, then open Text line `1439`. If you're the sender, test the exact archive or HTML before sending it and tell the recipient which call or line to check.

#### Check a sidecar without a browser

On a headless machine, run this read-only check on the **extracted copy** before sharing or opening it. The archive checksum checks the transfer; this check reads the manifest referenced by `index.html` and verifies the size and SHA-256 of every resource it names. It ignores other `data-…/` directories left by older generations.

Replace `trace-report` with the directory that contains `index.html`. Use this with trusted, generated FuncGraph sidecars, not with standalone HTML. It needs only Python 3, not `fgview`.

```bash
python3 - "trace-report" <<'PY'
import hashlib
import json
from pathlib import Path
import re
import sys

def checked(directory, descriptor):
    path = directory
    for part in descriptor["file"].split("/"):
        if not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.-]*", part):
            raise ValueError(f"Invalid resource path: {descriptor['file']}")
        path = path / part
        if path.is_symlink():
            raise ValueError(f"Unexpected symbolic link: {path}")
    if not path.is_file():
        raise ValueError(f"Missing or non-regular file: {path}")
    digest, size = hashlib.sha256(), 0
    with path.open("rb") as resource:
        for block in iter(lambda: resource.read(1024 * 1024), b""):
            size += len(block)
            digest.update(block)
    if size != descriptor["bytes"] or digest.hexdigest() != descriptor["sha256"]:
        raise ValueError(f"Size or checksum mismatch: {path}")
    return path

try:
    root = Path(sys.argv[1])
    entry = root / "index.html"
    if entry.is_symlink() or not entry.is_file():
        raise ValueError(f"Missing or non-regular entry: {entry}")
    match = re.search(r'<script type="application/json" id="fgDataManifest">(.*?)</script>',
                      entry.read_text(encoding="utf-8"), re.S)
    if not match:
        raise ValueError("No sidecar descriptor in index.html; check the report format")
    descriptor = json.loads(match[1])
    manifest_path = checked(root, descriptor["manifest"])
    manifest = json.loads(manifest_path.read_bytes())
    if descriptor["version"] != 1 or manifest["version"] != 1 or manifest["report_id"] != descriptor["report_id"]:
        raise ValueError(f"Manifest identity or version mismatch: {manifest_path}")
    resources = manifest["resources"]
    for resource in resources.values():
        checked(manifest_path.parent, resource)
except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
    sys.exit(str(error))
print(f"Sidecar OK: {len(resources)} resources verified via {manifest_path}")
PY
```

If the check fails, note the named path and [recover a complete copy from the same generation](#recover-missing-or-damaged-sidecar-resources). This reads all referenced resource bytes, which can take time for large reports. `Sidecar OK` is not a safety check and does not prove that a particular Text line or source excerpt is included. In a trusted report, still [open the actual copy and verify the evidence](#check-the-received-report-before-relying-on-it).

### Share only what you intend to send

1. **Trim at generation time, not in the browser.** A browser filter only changes
   the view; the recipient can clear it. To leave unrelated calls out of the
   file, generate a new report from the original recording. In the
   [`recv-only.html` example](examples.md#choose-between-find-filter-and-trimming),
   `--graph` keeps the `recvfrom` call trees but leaves `sendto` out. This works
   with ftrace text and decoded trace-cmd input, not uftrace directories or
   JSONL. Don't send a filtered uftrace report if the hidden calls must stay private.
2. **Check the new report for sensitive data.** Trimming is not redaction.
   Retained calls can still carry arguments, return values, addresses, paths,
   and embedded source. For example, the `__sys_recvfrom` arguments still include
   `ubuf=0x4c7300` in the sample, even with `--no-text-view`. If those details
   must stay private, don't send the report as-is.
   Click **ⓘ** in the header: **Environment → Hostname** identifies the report generation machine,
   not necessarily the capture host. **Parameters** can reveal the recording path and generation options.
   Neither `--no-config` nor `--no-text-view` hides these fields.
3. **Check the exact files you're sending.** Generate a sidecar in a **fresh,
   dedicated directory** and archive that whole directory. A reused directory
   can still contain data from older reports. [List the archive contents](examples.md#share-and-reopen-a-sidecar)
   and look for extra `data-…/` directories or unrelated files. If you also export Saved views,
   review all names, notes, searches, and filters in the JSON separately: it
   includes all saved views for that report, not just the current view. You can
   [prepare a one-view JSON in a separate profile](examples.md#share-just-one-saved-view) without deleting your originals. Keep
   the original trace and debug files separately for regeneration.

### Choose a statistics CSV

| If you need… | Use… | Check before sending |
| --- | --- | --- |
| Totals for a selected interval | **Timeline → Tools → Select range**, then **Export CSV** in the range summary. This uses the selected tracks and applied call filter; it does not export p99. [CPU and depth display settings don't narrow this CSV](examples.md#why-a-one-cpu-display-can-export-other-calls). | `scope` can include a task name and PID, and `filter` contains the applied expression itself. Review both along with the function names. A recipient with the same report can [locate the interval from the CSV boundaries](examples.md#return-to-an-exported-time-range). |
| Per-function counts or p99 across all calls included at generation time | [Command-line `--export`](#share-per-function-statistics-only). Neither selecting a time range nor filtering in the browser changes this CSV. | Check that the input and generation options include only the data you intended to summarize, and review the exported names and measurements. |
| Per-function deltas between two recordings | **Compare → Export CSV** includes every matching row, not just the current page. It does not include percentiles. For p50 or p99, [export each input separately](examples.md#when-a-zero-delta-hides-a-change-in-the-median). | Note which inputs are Base and Current, the `changed only` and function filter settings, and whether tracing overhead was subtracted. Zero deltas don't imply identical distributions. |

#### Share per-function statistics only

If the recipient only needs call counts or p99, don't send the HTML. This command creates two files;
choose unused output filenames in your private working directory:

```bash
funcgraph --no-config --timeline --no-text-view \
    --export functions-to-share.csv --output private-review.html trace.txt
```

Replace `trace.txt` with your recording. Review and send only `functions-to-share.csv`, not `private-review.html`.
The `.csv` export contains per-function names, call counts, timing statistics, and error counts. It also labels
address spaces when the report distinguishes user and kernel calls. It does not have fields for the HTML's hostname,
input path, or call arguments. Function names and measurements may still be sensitive; review every column before sending.
Before comparing p99, [check timing evidence in JSON and the original rows](examples.md#check-duration-evidence-before-comparing-csvs) locally. Don't substitute the full `.json` export for the CSV you're sending: it can include the recording path, task names, PIDs, and more detailed analysis records. If the recipient needs timing evidence, say separately whether you found estimated durations, missing boundaries, or lost-event markers. If you haven't checked, say so.

## File And Directory Modes

**File mode** serves only the selected HTML file. Siblings are not accessible, even if their names are known. This is appropriate for current self-contained reports and does not expose the surrounding source/work directory.

**Directory mode** requires `index.html` and serves ordinary non-hidden files below the selected directory, including nested JSON resources. It has no directory listing. Use a dedicated report directory: this mode is not a manifest-only allowlist and must not point at an entire source/work directory containing other private files. Sidecar bundles use this mode so relative fetches work.

## Generate A Sidecar Report

```bash
funcgraph trace.txt --timeline --report-mode sidecar --enable-fold --filter --output trace-report
fgview trace-report --open
```

Text and binary raw inputs use the same output mode; converting a raw recording still requires the [raw decoder](raw-input.md#optional-dependencies). Sidecar requires `--timeline`, an HTTP URL, and a dedicated output directory, not a filename. The offline default never creates a sidecar directory.

### Offline windowed HTML

By default, offline reports with Timeline and at least 75,000 Text rows after
CLI filtering use gzip-windowed HTML. Smaller reports, Text-only reports and
reports without Text keep the ordinary format. This default also applies to
`fgreport`; it does not drop Text because the raw input has more than 150,000
lines. An explicit `--report-mode` overrides the default. Use `--report-mode single`
for eager Full Text (add `--text` with `fgreport` to keep it above the legacy
150,000 plain-text input line cutoff), or `--windowed-compression none` to keep
the automatic windowed layout when the viewing browser does not support gzip decompression.

```bash
funcgraph trace.txt --timeline --report-mode single-windowed --enable-fold --filter --output trace-windowed.html
```

Open or share the HTML file directly; no server or companion folder is needed.
It starts in Timeline and only mounts up to 160 trace rows when you enter Text.
The complete filter index and source chunks travel inside the HTML. Choose
**Full Text** for whole-document browser Find or printing. The mode requires
`--timeline` and a Text view; `fgreport --report-mode single-windowed --open`
also defaults to `.html`. The embedded index and escaping can make the file
larger. `--windowed-compression gzip` compresses the embedded Text index, Text
chunks, and sources, which the browser decompresses on demand using gzip
`DecompressionStream`. The entire HTML is still read up front. If you want to
load only the data for the active view from disk, use a sidecar.

#### If the browser cannot decompress the windowed report

If Timeline opens but Text or source shows **This browser cannot decompress report data**, use a browser with gzip `DecompressionStream` or ask the report author to turn off compression explicitly:

```bash
funcgraph trace.txt --timeline --report-mode single-windowed --windowed-compression none \
    --enable-fold --filter --output trace-compatible.html
```

Keep the original input, filters, and source options; change only compression and write to a new file. Don't just remove `--windowed-compression gzip`: at 75,000 Text rows after filtering, gzip is still the default. The new report still opens as one offline HTML file with Windowed Text. No new capture is needed.

### Automatic selection above an explicit byte threshold

```bash
# Example threshold: 64 MiB, not a built-in or universally recommended default.
funcgraph trace.txt --timeline --report-mode auto --sidecar-threshold 67108864 --output trace-report
fgview trace-report --open
# The wrapper chooses trace.report and keeps Text available, including above 150k lines.
fgreport --report-mode auto --sidecar-threshold 67108864 --open trace.txt
```

Auto mode also requires `--timeline` and a dedicated output **directory**, regardless of its decision. It counts the complete hypothetical single HTML's uncompressed UTF-8 bytes, including Text, embedded sources, view data and scripts. Only a strict `>` selects sidecar: equal or smaller stays a self-contained `index.html` that opens offline. The threshold is a nonnegative integer byte count; `0` forces sidecar for any nonempty report. There is **no default threshold**, and auto mode without one fails before processing. Trace line counts, compressed file sizes and shell sizes do not select the mode. This avoids treating equally long traces with different embedded-source sizes as equivalent.

The CLI prints the actual mode, full HTML byte count, threshold and entry path; sidecar decisions also print a shell-safe `fgview` command. `fgview` works for either decision. `fgreport --open` in a directory mode runs the loopback viewer in the foreground until Ctrl+C, not a `file://` directory URL. Both options can be stored in INI defaults/presets or with `fgreport init NAME --report-mode auto --sidecar-threshold BYTES`. Explicit `--report-mode single` overrides configured auto mode and writes the ordinary HTML file. Explicit `single-windowed`, `sidecar` and `auto` preserve Text by default.

Generation still renders the full report once and stages the filter index even for a below-threshold decision, then discards that index for single output. It needs temporary disk space for the full HTML plus index and, above threshold, the extracted resources; it does not skip parsing or symbol resolution. Updating a managed directory may switch in either direction without moving its entry path. Old sidecar resources remain available to already-open pages even after a switch back to single; do not interpret those historical directories as evidence that the current entry uses sidecar. Fresh single decisions publish only `index.html` and the hidden ownership marker. The same publication protections described below apply to both decisions.

### When the output path is rejected

Check `--report-mode` before changing or deleting anything. `single` and `single-windowed` write an HTML **file**; `sidecar` and `auto` write a report **directory**, even if `auto` later prints `Automatic report mode: single`.

| Error | What to do |
| --- | --- |
| `output directory … does not exist` or `is not writable` | Check the **parent** of `--output`. Create a missing parent or choose a location you can write to as your usual user. |
| `report destination is not a regular file` | In a file mode, use a filename such as `reports/trace-v2.html`, not the report directory. |
| `sidecar output is not a directory` or `sidecar output must not be a symlink` | In a directory mode, choose a new directory path, not an existing HTML file or a symlink. |
| `refusing to overwrite an unmanaged non-empty directory`, `unrecognized sidecar report marker`, or `managed sidecar output requires a regular index.html` | Use a new dedicated directory. If this was a copied report, extract the full archive into a fresh directory, including the hidden `.funcgraph-sidecar` marker. Do not create the marker by hand or delete unrelated files to force an update. |
| `No space left on device` | Choose a destination on a filesystem with enough room. Generation stages files beside the destination; an update can need space for both the new files and the old report. |

For example, to keep a previous report intact and generate a new sidecar from the same recording, choose an unused `reports/trace-v2`:

```bash
mkdir -p reports
funcgraph --no-config --timeline --report-mode sidecar --output reports/trace-v2 trace.txt
```

Open the new directory with `fgview reports/trace-v2 --open`. Check the new report before archiving the previous one; if you archive it, keep the whole directory.

### Windowed Text or Full Text

Use **Windowed Text** to browse large traces or use the report's own filters
without mounting all rows. Use **Full Text** for the browser's whole-document
Find, Select All and printing; allow time for all Text rows to load and render.
On chunked sidecars, append `?text=windowed` or `?text=full` to the printed URL
to choose the initial Text renderer. Neither changes the output mode or the
`auto` byte threshold. New chunked sidecars default to
[Windowed Text](performance-text-window.md) at 65,536 records or 64 MiB of
rendered Text HTML.

**Looking for an event outside the current window?** Use **Text → Filter** to match records across the report. Don't infer absence from browser Find. For example, [filter by wakeup event name](examples.md#find-wakeups-by-event-name), then check the target PID in the event payload.

**Open the same line without mounting Full Text.** If the viewer address ends
in `index.html#L8500`, change it to `index.html?text=windowed#L8500`. Keep the
rest of the address, including the viewer's random path. Put the query
**before** `#L8500`. If the URL already has a query, replace its `text` value
or add `&text=windowed` before the `#`. Open that address in a new tab if the
Text toolbar isn't responding. A supported report opens Text at the same line
with the **Full Text** button available. It still needs the Text index and
the target line's chunk, but it doesn't need to load all row chunks to open
the link.

### Sidecar loading

External resources of at least 1 MiB use up to two lazily started SHA-256 Workers,
transferring original buffers rather than copying them. Size/checksum validation
still precedes decoding and caching. `fgview` adds only `worker-src blob:` to its
CSP; network access stays same-origin, and remote Workers remain blocked.
Missing Worker support, startup failure or a five-second startup timeout falls
back to complete main-thread verification. A running Worker failure rejects the
active pool jobs; Retry uses the main thread. Idle Workers are reused and queued
requests reserve the least-loaded Worker, including while it starts. Canceling
an isolated checksum job terminates only its Worker, without canceling another
subscriber, resource's job or reserved request. The Worker limit is not a bound
on queued resources or total memory; see [pool measurements](performance-checksum-workers.md).
Text prefetches only the next network chunk and still mounts after complete
preparation. This is not viewport windowing; see [delivery measurements and
limits](performance-text-delivery.md).

- First Timeline loads its complete model but does not fetch Text, Compare or source bodies and creates no per-record Text DOM. The compact trace-line → source-ID index remains embedded. Source HTML is stored in `source-<first-id>.json` chunks of up to 64 source records; expanding a Text source or an open Timeline call-site panel fetches only its chunk. A closed call-site panel waits until opened. Resolved hover locations use the compact Timeline positions without fetching source HTML; older/unknown positions can load the relevant source chunk.
- Source chunks use the same byte-count/SHA-256 verification and shared requests as other resources. Pending panels show **Loading source…**, failures show **Retry** without partial code, and collapsing, replacing/closing a detail or leaving a view cancels its consumer and ignores stale results. Leaving a view with an open pending panel restarts it on reentry. Other consumers sharing that chunk can finish. Newly generated sidecar reports retain source resources in an LRU cache of **at most 8 chunks and 16 MiB of verified UTF-8 JSON bytes in total**. Actual reads and load hits refresh recency; readiness probes do not. The least recently read chunks are evicted as needed without removing displayed code, and subsequent use downloads and verifies them again. A chunk larger than 16 MiB can still be viewed in full but is not retained in the resource cache and does not displace other chunks. Chain/flat controls remain synchronized. This budget is not a bound on JS heap, concurrent requests or complete-report memory: a large source record is not split, and populated DOM and complete models can still accumulate. Single-file output and auto decisions at/below the threshold retain the full embedded source pool and offline behavior. Regenerate older reports to use this policy.
- Timeline unified filtering fetches `text-index.json` on first use, evaluates all trace rows without creating Text DOM, and shares the Text expression/graph semantics. Progress is cancellable with Escape or Clear; a newer query supersedes the previous one. Errors retain the previous result and offer **Retry filter**. The complete index is cached until Text mounts; downloading/parsing it and graph preparation still use main-thread memory and time.
- First Text entry, a trace-line jump or `#L<number>` starts Text preparation with the chosen renderer. New sidecars above 4,096 original records (including headers) use `text-<first>.html` resources of up to 4,096 records, downloading and verifying them as needed. Windowed mode loads the complete index and only the required chunks; full mode reads every chunk without constructing a monolithic HTML string. Small/older reports keep their complete `text.html`. A separate Text HTML-resource LRU retains at most 4 chunks and 16 MiB of verified UTF-8 bytes; actual reads refresh recency, and oversized chunks load without retention. This is not a limit on concurrent requests, JS heap or complete-report memory.
- Text accumulates all detached rows and metadata before mounting, with loading/preparation progress and back/tab/Escape cancellation. Cancellation discards unmounted nodes, never exposing partial rows. Chunked reentry reuses retained resources but refetches evicted chunks; the older single-resource path retains its complete-HTML cache behavior. Before the complete mount, **Finishing Text layout…** gets a paint opportunity; final initialization/layout remains synchronous and can block. The active filter is reapplied before use, and index/Text HTML-resource caches are released on success. The complete Text DOM stays resident, without viewport windowing or a DOM bound; total opening time is not necessarily shorter. Saved Text preferences and hash anchors open Text directly. Older sidecars without an index retain full-Text filtering.
- Fetch/integrity and detached Text parsing failures expose Retry; Escape/back cancels pending view loading/preparation without allowing late data to activate it. A failure during final Text initialization instead offers **Reload report**, avoiding reuse of partially initialized listeners/state. Regenerate existing reports to use the new preparation behavior.
- Filtering shares a complete record model across indexed and mounted Text. Deferred Text reuses an already prepared index model, or snapshots every authored row while detached; it does not fetch the index just to prepare Text. Row snapshot/validation and complete fold metadata yield during preparation, with the usual status and cancellation controls. Only the complete model is published with the final mount, so the first fold reuses it; metadata failures before mounting can Retry, and cancellation discards partial work while verified HTML follows the resource cache policy above. Embedded Text keeps lazy synchronous preparation. Generated fold summaries are not trace input, and task/duration reordering does not change stable metadata. Releasing the `fgData` input caches does not release this logical model: its rows and the full DOM remain resident. This moves work into visible preparation, not off the main thread; total readiness can increase, and initialization/native layout can still block. Navigation/display are not virtualized. Regenerate reports to use this behavior and the working `sort:asc` / `sort:desc` directives.
- New chunked Text enables browser-managed offscreen layout skipping only with support for `content-visibility: auto`, intrinsic block sizes and `:has()`. All authored rows remain mounted and all analysis stays complete. Offscreen block extents estimate nonempty, empty and source-expandable rows using the report's existing font and padding; filtering, folding and reordering refresh these extents without geometry reads. Previously visited blocks discard browser-remembered sizes after content or responsive breakpoint changes, avoiding stale blank space. These are not pixel-exact height guarantees across font fallbacks, and horizontal extent can grow as longer rows become relevant. Selected/focused blocks and open source panels retain normal layout, avoiding hidden focus targets or lost source height. Far jumps use immediate scrolling rather than animating across skipped blocks; nearby navigation stays smooth. Stale delayed anchor scrolling cannot override a newer keyboard target or another view. Printing and unsupported browsers use full layout. Browser style/layout memory can still accumulate as blocks are visited: this is not bounded DOM/model memory or a virtual list.
- `--no-text-view` still omits Text and never creates a Text resource; `--keep-source` retains its existing source-resolution semantics.
- Mounted Text also shares non-DOM fold membership/counts/visibility. Filtering and clearing keep collapsed ancestors closed; unfolding respects rejected rows and only restores visible saved source panels. Ordinary folding uses preindexed exact member ranges rather than scanning the full trace to find members. Bulk folding projects only the union of scopes whose state actually changed, once per row, without enclosing unrelated interleaved tasks. The range index adds preparation and retained-memory costs; depth controls and full-DOM layout retain global work. This folding index is separate from the network chunking above and does not provide windowed rendering; regenerate older reports to use it.
- Text navigation indexes complete numeric line identities and source-expandability capabilities, not DOM nodes. Deferred preparation captures these facts before mounting and publishes only the complete index; cancellation/reentry follows the resource cache policy above. Small visibility changes update count trees incrementally; nearest/wrapped and endpoint targets use rank lookup without refreshing whole-trace candidate lists after a local fold. Large batches defer one linear rebuild instead of updating trees for every row. Reordering still commits complete presentation permutations while retaining selection identity. Initial preparation, full filtering/reordering, source expansion, native focus/scroll and full layout retain global or DOM work. This is not windowed rendering or bounded memory; see the [Text navigation measurements and limits](performance-text-navigation.md).

The bundle contains `index.html`, a hidden ownership marker and immutable `data-<report-id>/` resources (manifest, Timeline, optional Compare and complete Text, plus source chunks). Every resource has exact UTF-8 bytes and SHA-256 metadata. Share/archive the **whole directory**, not only index.html.

For the measured 72,176-line trace, median complete Timeline readiness drops from 1.87s to 0.34s and sampled renderer RSS from 758 to 202 MiB, while the first complete Text mount still costs 8.46s in one observation. These are local measurements, not guarantees; methodology, limitations and the repeatable benchmark are in [design §8.7](design.md#87-显式-sidecar-的首次-timeline2026-11-10).

Publication stages a complete bundle beside the destination. New/empty directories publish only after successful rendering and syncing; unmanaged nonempty directories, file targets and output symlinks are refused. Updates to marked bundles publish new versioned resources before atomically replacing index.html, preserving the old entry on failure. Old resource directories are intentionally retained for already-open pages, so repeated updates consume disk space; for cleanup, close old viewers/pages and remove the old bundle directory before regenerating, or publish to a new dedicated directory.

The viewer fixes the selected root through an open directory handle. Symlinks below that root, traversal paths, hidden paths, FIFOs and other non-regular files are not served. Selecting a path that is itself a symlink explicitly selects its resolved target. Platforms must support directory-relative, no-follow file access; unsupported platforms fail clearly instead of falling back to an unrestricted server.

## Horizontal Text Reading

New reports isolate horizontal Text scrolling from the header, tabs and toolbar. Long arguments, symbols, paths and source remain complete rather than truncating trace data to fit the screen. Touch swipes, horizontal mouse/trackpad scrolling and `h` / `l` (including uppercase) move only the body; input fields do not intercept these letters. Vertical scrolling stays on the page, without introducing a nested vertical list. Line anchors, vertical keyboard navigation and view roundtrips retain the horizontal reading position; filtering away content or widening the window can still clamp it to the actual range.

Chunked sidecar reports continue skipping offscreen layout and remember laid-out blocks' inline sizes, so jumping away from an unusually wide row does not reset horizontal reading merely because that row is skipped. Longer unvisited rows may still extend the horizontal range. Existing content/responsive-size invalidation remains in place. This does not reduce DOM, model or loaded-record counts and is not bounded memory or windowing. Both single-file and sidecar reports use this layout; regenerate older reports. Implementation, measurements and limits: [horizontal Text reading](performance-text-viewport.md).

New reports share root-level delegates for line-number copying and source-row clicks/double-clicks instead of binding these handlers to every trace row. Keyboard, touch, native source links, folding and text selection keep their existing behavior; reordering and view switches do not rebind rows. Regenerate older reports to benefit. This reduces interaction overhead but retains the complete DOM/model; [measurements and limits](performance-text-interactions.md) do not claim completed windowing.

## Security And Loading

Only GET and HEAD are supported. Requests require a valid loopback Host and the random path; explicit cross-origin requests are rejected. The viewer does not enable CORS or offer upload, editing, deletion or shell endpoints. Responses disable caching and MIME sniffing, restrict cross-origin use and apply a Content Security Policy compatible with the generated report's inline scripts/styles and same-origin fetches.

Use trusted reports. Their JavaScript still runs in the browser; the viewer is not an HTML sanitizer or a security sandbox. The random URL is not multi-user authentication, and local users who obtain it can read the selected resources. Do not treat it as a public report-sharing service.

Startup does not parse or eagerly read Timeline, Text or source resources. Files stream in chunks of at most 1 MiB; HEAD does not read the body. This bounds the viewer's transfer buffer, not the browser's memory. Report integrity checks, cancellation and retry remain the responsibility of `fgData`; ordinary reports still contain all their data.

## Troubleshooting

### Tell startup errors from page and panel 404s

| Where the error appears | What to do |
| --- | --- |
| `fgview` reports an error in the terminal without printing a URL | Check the path you passed. For an extracted sidecar, select the directory that directly contains `index.html`. Pass a single file only for a self-contained HTML report. |
| The whole browser page says `Report resource not found.` and no report appears | Copy the complete URL from the terminal where `fgview` is **currently running**, including the port and random path. Don't use just `127.0.0.1:PORT` or an old bookmark. If the browser can't connect, check that the viewer is still running. |
| The report opens, but a panel says `Unable to load … (HTTP 404)` | If you passed `index.html`, stop the viewer with Ctrl+C, restart it with the **report directory**, and open the new URL. Changing the URL alone won't make a file-only server serve sibling resources. If you already passed the directory, [check the resource named in the error](#recover-missing-or-damaged-sidecar-resources). |

- **Timeline opens, but Text or an excerpt isn't available**: [check whether the data was included or failed to load](#check-the-received-report-before-relying-on-it).
- **Sidecar data needs HTTP**: run `fgview REPORT_DIRECTORY --open` on the directory containing `index.html`. Use the printed HTTP URL rather than double-clicking `index.html`.
- **Report resource size mismatch / checksum mismatch**: the file received by the browser does not match the report's manifest. Follow the recovery steps below to open a complete copy.
- **403**: use the printed URL, not a custom hostname or another origin. For [SSH forwarding](#open-a-remote-sidecar-in-your-local-browser), also check that both ports match.
- **Port in use**: for local viewing, omit `--port` or use `--port 0` to choose a free port. With SSH forwarding, explicitly choose the same free port on both machines.
- **Still seeing the old report after replacing its directory**: [restart `fgview` and open its new URL](#open-an-updated-directory-report). The server doesn't follow a replacement directory at the same path.
- **Unsupported safe file access**: use a platform with directory-relative no-follow access. There is no unsafe fallback. Self-contained HTML can still be opened offline without the viewer.

### Recover missing or damaged sidecar resources

1. If your copy is incomplete, a checksum fails, or you aren't sure which generation the files came from, [verify the shared archive](examples.md#share-and-reopen-a-sidecar). After verification, extract it into a **fresh directory** instead of overwriting the old one, then run `fgview /path/to/fresh-report --open`. If you don't have a complete archive, ask the sender for a new copy or regenerate the report from the original trace.
2. If only one resource is temporarily unavailable, start with the filename in the error. For example, `Unable to load text-4096.html (HTTP 404)` names a Text chunk, not `text.html`. If the report directory contains several `data-…/` folders, open the browser developer tools' **Network** panel and retry the load. Look for `data-…/text-4096.html` in the failed request URL. An open tab may still be reading an older generation, so don't assume the newest folder is the right one.
3. Restore a file in place only if you have the original from the same generation and can put it back at its **original relative path**. Click **Retry** in the affected panel, **Retry filter** for a manually applied filter, or the saved name for a [failed Saved views restore](examples.md#if-import-succeeds-but-the-view-does-not-restore). The browser fetches and verifies the resource again without reopening the report. If you're unsure which generation the file belongs to, use a fresh complete copy as in step 1.

Do not mix `index.html` and `data-…` from different generations or edit the manifest to bypass verification.

#### Practice: restore a missing filter index

Run this in Bash from the repository root. Move the index only in this fresh, disposable report, not in a report someone is using:

```bash
work=$(mktemp -d) &&
  fgreport -P --report-mode sidecar -o "$work/filter-retry.report" \
    samples/sample_io.txt -- --no-config &&
  index=("$work/filter-retry.report"/data-*/text-index.json) &&
  mv -- "${index[0]}" "${index[0]}.bak" &&
  printf 'Report: %s\n' "$work/filter-retry.report"
```

1. In a second terminal, run `fgview "/path/to/filter-retry.report" --open`, replacing the quoted path with the full path printed after `Report:`. In **Timeline → Find function**, enter `^__x64_sys_recvfrom$` and press Enter. You still see **1 / 2 calls**. Timeline can find calls even if its shared filter index cannot be read.
2. Open **Tools → Filter calls** and apply `func:^__x64_sys_recvfrom$`. **Filter not applied** with `Unable to load text-index.json (HTTP 404)` means the filter could not run, not that it found zero matches. Leave the query as it is.
3. Leave the browser tab and `fgview` running. In the first terminal, put the original index back:

   ```bash
   mv -- "${index[0]}.bak" "${index[0]}"
   ```

4. Click **Retry filter** on the same page. **2 of 485 calls** confirms that the same query now applies without a reload. Stop `fgview` with Ctrl+C in its terminal when finished. If this happens on a real report and you only have a same-named index from another generation, [reopen a complete copy from the original generation](#recover-missing-or-damaged-sidecar-resources) instead of substituting that file.

中文：[本地报告查看器](viewer.cn.md)。Sidecar work remains tracked in the [loading plan](plans/2026-11-10-sidecar-lazy-loading.md).

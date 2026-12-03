# Local Report Viewer

`fgview` opens an existing report over read-only HTTP on your own machine. It
does not convert a trace or change how the report renders. If you have a raw
trace rather than a report, [generate a report first](../README.md#already-have-a-trace-generate-a-report-directly).

## Usage

| What you have | How to open it |
| --- | --- |
| A self-contained `.html` file, including offline Windowed Text | Open the file directly in a browser. `fgview` is optional. |
| A sidecar directory with `index.html` and companion resources | Run `fgview REPORT_DIRECTORY --open`. Pass the **directory**, not its `index.html`. |
| A directory generated in `auto` mode | `fgview REPORT_DIRECTORY --open` works for either result. If the generation summary says `single`, its `index.html` also works offline. |

After installing FuncGraph, choose one of these commands. Here `trace-report`
is the directory containing `index.html`:

```bash
fgview trace.html
fgview trace-report --open
fgview trace-report --port 9000
```

From the source checkout, use `./fgview trace.html` or `python3 -m fglib.viewer trace.html`.

- The first output line is the exact URL to open. It contains a fresh random path for this server instance.
- The listener binds only to `127.0.0.1`. The default port is chosen automatically; `--port 0` also requests an available port. There is no public-interface binding option.
- No browser launches unless you specify `--open`. If browser launching fails, the server keeps running and you can open the printed URL manually.
- Stop the server with Ctrl+C. Its URL stops working; a new run has a different random path.
- `--help` lists options and `--version` reports the installed FuncGraph version.

Browser preferences belong to the HTTP origin. Use the same explicit `--port` and hostname across runs if you want to reuse saved view/fold/filter settings; an automatically selected port may change that origin. HTTP preferences are separate from `file://` preferences. The random path itself does not change the origin.

## Share A Report

- **Self-contained HTML:** send the file. The recipient needs only a browser.
- **Sidecar:** send the complete report directory, preferably as one archive.
  The recipient extracts it and starts their own `fgview`. Don't send the
  printed `127.0.0.1` URL; it only works on the machine running that server.
  See the [pack and reopen walkthrough](examples.md#share-and-reopen-a-sidecar).

Check recorded arguments, addresses, paths and embedded source before sending
either format. Filtering the display does not remove hidden records from the
report. For sidecars, generate into a **fresh dedicated directory** before
sharing; reused directories can retain resources from older reports. Keep
the original trace and debug files separately for regeneration.

## File And Directory Modes

**File mode** serves only the selected HTML file. Siblings are not accessible, even if their names are known. This is appropriate for current self-contained reports and does not expose the surrounding source/work directory.

**Directory mode** requires `index.html` and serves ordinary non-hidden files below the selected directory, including nested JSON resources. It has no directory listing. Use a dedicated report directory: this mode is not a manifest-only allowlist and must not point at an entire source/work directory containing other private files. Sidecar bundles use this mode so relative fetches work.

## Generate A Sidecar Report

```bash
funcgraph trace.txt --timeline --report-mode sidecar --enable-fold --filter --output trace-report
fgview trace-report --open
```

Text and binary raw inputs use the same output mode; raw input still requires its optional native dependencies. Sidecar requires `--timeline`, an HTTP URL, and a dedicated output directory, not a filename. The offline default never creates a sidecar directory.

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
larger. Add `--windowed-compression gzip` to either command to compress the
embedded Text index, Text chunks, and sources. They are decompressed on demand
using the browser's gzip `DecompressionStream`; omit the flag for browsers
without it. The entire HTML is still read up front. If you want to load only
the data for the active view from disk, use a sidecar.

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

### Windowed Text or Full Text

Use **Windowed Text** to browse large traces or use the report's own filters
without mounting all rows. Use **Full Text** for the browser's whole-document
Find, Select All and printing; allow time for all Text rows to load and render.
On chunked sidecars, append `?text=windowed` or `?text=full` to the printed URL
to choose the initial Text renderer. Neither changes the output mode or the
`auto` byte threshold. New chunked sidecars default to
[Windowed Text](performance-text-window.md) at 65,536 records or 64 MiB of
rendered Text HTML.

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

- **Sidecar data needs HTTP**: run `fgview REPORT_DIRECTORY` on the dedicated directory containing `index.html`, then use its printed HTTP URL rather than `file://`.
- **404**: check that the resource exists, is a regular non-hidden file and does not traverse a symlink. File mode intentionally refuses sibling resources; use directory mode for a complete external-resource bundle.
- **403**: use the printed URL, not a custom hostname or another origin. The viewer intentionally rejects those requests.
- **Port in use**: omit `--port` or use `--port 0` to choose a free port.
- **Missing index.html**: directory mode does not browse folders. Select a single HTML file or the correct dedicated report directory.
- **Unsupported safe file access**: use a platform with directory-relative no-follow access. There is no unsafe fallback. Self-contained HTML can still be opened offline without the viewer.

中文：[本地报告查看器](viewer.cn.md)。Sidecar work remains tracked in the [loading plan](plans/2026-11-10-sidecar-lazy-loading.md).

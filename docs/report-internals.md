# Report behavior and implementation notes

[简体中文](report-internals.cn.md) · [User guide](guide.en.md) · [Report formats and troubleshooting](viewer.md)

Use these notes to troubleshoot differences in older reports or learn the rendering and performance limits of large reports.

## Large report preparation and delivery

To keep source analysis without Text rows, use `--timeline --no-text-view --keep-source --vmlinux vmlinux --kernel-src /path/to/linux`. The ordinary lightweight `--no-text-view` behavior stays unchanged. The opt-in retains the complete resolved source pool, inline chains and original trace-line IDs, but not the per-line Text DOM; Text jumps still report that the view was omitted. The source panel has its own **Source: chain/flat** button, accessible by click, Enter or Space without collapsing the panel; it stays synchronized with the Text toolbar. Source resolution can increase generation time and report size. This remains an embedded, offline-compatible report, not asynchronous source chunk loading, Text virtualization or automatic sidecar output.

When keeping Text, leave the report on **Timeline** or **Compare** before reopening it. The saved tab is read early enough to suppress Text rendering before trace lines are parsed; the theme is restored then too, and initialization does not focus hidden text rows. Text and source content remain available for filtering, folding and navigation when switching back. A `#Lnumber` link takes precedence and opens Text; `--no-text-view` reports still default to Timeline.

When the embedded **Timeline JSON is at least 1 MiB**, the first opening also uses **staged preparation**. A status announces reading data, preparing columns, building inline/untraced frames, indexing tracks and drawing. This threshold concerns JSON characters, not the HTML file size or trace line count. Small reports and already initialized timelines keep their synchronous path.

![Cancellable Timeline preparation](img/tl_loading.png)

The screenshot pauses the real sample's first preparation stage; it does not depict an already usable Timeline. **Back to Text** or **Escape** returns to the previous Text scroll position and focuses its tab. Switching to Text or Compare also cancels pending preparation; reopening starts fresh rather than reusing an incomplete model. Alt-clicking a Text line waits for completion before selecting it, and a canceled request cannot later switch the view back. Preparation failures show a safe error message and the same return button. Native buttons support Enter/Space, including before Timeline shortcuts are installed.

Preparation stays on the **main thread**. New reports cooperatively batch inline/untraced-frame scans, deep expansion, column copies and filling, and track grouping/sorting. Rows already ordered by time/original identity are not resorted; long unordered rows use chunk sorting and merging. Batching does not drop calls, alter synthetic frames or publish a partial canvas; cancellation still rebuilds from complete original data. The cooperative 8 ms work budget is not a hard limit: JSON parsing, allocation, individual native operations, style/layout and garbage collection can still block. Painting the status and allowing cancellation do **not** mean the canvas is ready; finer batching can increase total preparation time. This mechanism neither determines whether Text is windowed nor puts a bound on memory. Regenerate older reports to use this behavior; see the [Timeline preparation measurements](performance-timeline-preparation.md) for reproduction and comparisons.

CPU run collection, stable sorting, clipping, column filling and interrupt-root scans are now batched too. Equal-start ordering, nested interrupts and complete CPU data are preserved; these stages can be canceled and reopened. This improves uninterrupted-work and cancellation behavior, but unordered long histories can take longer overall; it does not guarantee faster opening. See [CPU preparation measurements and trade-offs](performance-cpu-preparation.md).

Default single-file generation streams UTF-8 sections and atomically publishes after rendering; failures preserve the previous file. Its output must be a regular file (not `/dev/null`, a FIFO or a directory); the destination directory must be writable. Existing file permissions/output symlinks are preserved. The legacy `generate_html()` string API remains available. Explicit `--report-mode sidecar` instead publishes a dedicated directory with deferred Text delivery. Optional `--timeline --report-mode auto --sidecar-threshold BYTES --output DIRECTORY` selects sidecar only when the complete uncompressed UTF-8 HTML strictly exceeds the explicit byte threshold; otherwise that directory contains an offline `index.html`. This format-selection threshold has no default and is independent of the Text renderer. The CLI reports its decision; `fgview DIRECTORY` opens either result, and `fgreport --open` serves directory modes until Ctrl+C. See the [viewer guide](viewer.md) for configuration, safe updates and temporary disk requirements. Generation still resolves the complete trace; see the [generation measurements](design.md#83-分段写出的生成阶段内存2026-11-10), including near-unchanged peak RSS with kernel symbols.

## Renderer and interaction details

Timeline's Tools and compact Notes panels adapt to short windows, opening upward
when needed and scrolling internally so the final actions remain reachable.
They paint above sticky view tabs without adding controls or changing trace
data. Reopening Tools keeps its reading position and focuses a currently visible
control, or the panel itself when only explanatory text is visible. Arrow,
Home/End and paging keys in the panel do not move the underlying Timeline;
inputs and selects retain native keyboard behavior. Regenerate old HTML; see
[menu placement and validation boundaries](toolbar-overlays.md).

Timeline Help fits the visible viewport in both normal and full-screen mode,
even after scrolling in a short window. It scrolls internally and closes
without changing the selection, time range or reading position. Regenerate
older reports; see [short-window full-screen validation](fullscreen-short-viewports.md).

Compact Find also keeps its input and navigation buttons separate from Full
screen, wrapping existing action groups instead of overlapping touch targets.
Counts remain exact and search semantics are unchanged. See
[search toolbar layout](search-toolbar.md); regenerate older HTML to update it.

The Text / Timeline tabs (and Compare when enabled) stay at the top while
scrolling, with Text controls directly below them. Switching views retains
Text's vertical/horizontal reading position and Timeline's selection, time
range and filter; trace-line links still navigate to the requested record.
Regenerate older HTML reports to receive these changes.
See [view round-trip behavior and performance limits](performance-view-roundtrip.md).

Switching back to Timeline after opening source in Text retains the source panels
and reading position without unloading Text. Selected passages are suspended while
Text is hidden and restored on return. Empty native caret ranges are cleared to
avoid repeated browser scans of hidden Text delaying slice highlights and tooltips;
editable controls retain their editing selection.

When trace events are present, **Events: shown / hidden** in the Text toolbar (under **More** on phones) hides
tracepoint and task-switch hint rows, not calls, loss warnings or recorded data.
The choice persists; explicitly jumping to a hidden event shows events again.
Full Text updates event rows without reprocessing unrelated open source panels.
In single-file reports, toggling events does not construct the complete
analysis/folding model if it has not been prepared yet.
In windowed Text, event toggles also preserve a pending filter and reuse its
complete matches. Cancellation, an order change or Full Text handoff cannot be
overwritten by an old event-refresh retry; see [filter interaction details](windowed-filter-transactions.md#event-visibility-while-filtering).
Focused buttons retain native Enter/Space activation; links, form controls and
editable content keep their normal keyboard behavior rather than running Text
row-navigation shortcuts. Regenerate older reports to receive these fixes.
See [event visibility verification and performance limits](performance-text-events.md).
Large single-file Text reuses exact browser-measured shown/hidden widths instead
of measuring every chunk again on each toggle. Filter, fold or layout changes
still require fresh measurements; long content is not clipped. See
[native-width measurements and limits](performance-text-event-widths.md).

When filtering is enabled and the report has named events, choose **Event type**
in the Text toolbar (under **More** on phones). Browse event types by count, check
one or more types and click **Apply**. Selected types match with OR and can be
combined with CPU, PID and other conditions. Reopen the picker to change the
selection or uncheck all types to remove it. Applying a selection reveals hidden events.
Counts cover all named event rows in the report, regardless of display filters,
folding or scroll position. Task-switch hint rows are not counted as extra events.
This is the shared Text/Timeline line filter, not the event visibility toggle.
Clear it to restore the full call view.

Single-file reports with at least 4,096 rows briefly show **Preparing trace text…**
on initial Text startup instead of repeatedly painting partial Text during parsing.
All original rows remain; this does not automatically enable windowing or bound
memory. See [large single-file startup behavior and limits](performance-text-startup.md).

Text keyboard navigation, `#L<n>` anchors and Timeline → Text jumps now share a
latest-request-wins path. Leaving Text or pressing Escape cancels a pending jump;
late loads and delayed scrolling cannot pull focus back. Mounted rows still
respond synchronously in the full renderer. New chunked sidecars default to
**Windowed Text** at 65,536 records or 64 MiB of rendered Text HTML. Smaller
chunked sidecars can opt in via **Windowed Text** or `?text=windowed`; use
**Full Text** or `?text=full` for whole-document browser operations. The same
toolbar button toggles between **Full Text** and **Windowed Text**, keeping your
filter, order, and reading position.
Windowed filters keep the last complete result and pending feedback through
sorting and remote-block validation. Cancellation stops subsequent rebuilding;
late replies cannot replace the old window, and failure permits Apply to retry.
Matching and row-preparation progress appear in the existing Text status notice;
cancellation clears stale feedback without adding toolbar controls.
See [filter preparation and cancellation](windowed-filter-transactions.md).
It mounts at most 160 trace rows while retaining complete filter/fold/order metadata.
In task order, a caption below the toolbar preserves the viewport's current task
across eviction and horizontal scrolling. Its count covers the complete task group,
not filtered hits; time and duration order do not show this caption.
Use **Full Text** for whole-document browser operations. See [windowed usage and
limits](performance-text-window.md) and [the underlying row-access contract](performance-text-rows.md);
regenerate older reports for the new renderer and presentation index.

Windowed Text now reuses an unchanged complete duration order and navigation
index when rebuilding after folds or filters. Scroll feedback cannot cancel
an in-progress rebuild. Large-model work and scattered HTML parsing still cost
time; see the [two-size interaction comparison](performance-text-rebuild.md).

A complete duration order waiting for HTML blocks can also survive Events
refreshes or row-loading retries. One extra prepared order is retained per
renderer, keyed by exact complete-plan identity and direction; interrupted
sorts are not reused. This saves duplicate sorting, not full-model work or
memory. See [prepared-order reuse and limits](performance-text-prepared-ranking.md).

Rebuilds also reuse original record ordinals in task/duration orders and compute
heights alongside visible rows. Unfiltered folds reuse prepared scope ranges
with a temporary one-byte-per-record mask, fixing entry visibility only inside
those ranges; filtered reports keep the selective ancestor predicate. Complete
fold semantics, original IDs and source pairing remain unchanged. Ordinal arrays
still add up to eight bytes per record, separately from the mask. No mask is
allocated without a matching enabled scope; full-model work can still block.
See [fold-range measurements](performance-text-fold-visibility.md) and the
[earlier ordinal comparison](performance-text-geometry.md).

Navigation visibility is now updated once per windowed rebuild, with complete
binary-mask validation before any change. Unchanged entries skip Set/Map work;
local mounted-row updates and complete order checks remain. The private cache
and temporary input each add one byte per record, separately from fold masks
and ordinal arrays. See [navigation measurements and limits](performance-text-navigation-visibility.md).
This does not eliminate cold reads or synchronous full-model work.

On a duration-order cache miss above 16,384 records, windowed Text sorts stable
numeric-position batches and yields between them. The previous window remains
until a complete order is ready. A new rebuild, leaving Text, a width change or
Full Text cancels outdated ranking; returning at the same width resumes the
requested order. Failed preparation offers Retry; failed Full Text allows either
retry. Small inputs and non-finite durations retain native sorting. Temporary
typed buffers total `16 × N` bytes, excluding outputs; this is not a total-memory
bound. Other full-model and scattered DOM work can still block. See
[cooperative sorting and measurements](performance-text-cooperative-ranking.md).

Windowed rebuilds also avoid per-row temporary entry pairs and a redundant task
boundary index, retaining full identity, permutation and source checks. Hidden
task/gap semantics remain unchanged. No new option or total-memory bound is
introduced; see [allocation measurements and limits](performance-text-rebuild-allocation.md).

Scattered window rows now share one verified read per HTML network resource,
avoiding repeated download, checksum and decoding after small-cache eviction.
Display order and full paint-block validation are unchanged; no new option is
needed. See [grouped window reads and remaining costs](performance-text-block-locality.md).

The offscreen-layout and complete-delivery notes below describe the **default
complete renderer**. The explicit windowed renderer above follows a separate
mounting path; their initial loading scope and DOM size are not interchangeable.

New chunked sidecar Text uses browser-managed offscreen layout skipping when `content-visibility`, intrinsic block sizes and `:has()` are supported. Complete rows and analysis remain available; selected/focused blocks and expanded source panels retain normal layout, while filtering, folding and reordering refresh offscreen extent estimates. Previously visited blocks discard remembered sizes after content or narrow/wide breakpoint changes, avoiding stale blank space. Far jumps in this mode are immediate to avoid smooth-scroll targets drifting during layout changes; nearby navigation stays smooth. Unsupported browsers and printing use full layout. Horizontal extent can grow when longer rows become relevant. This reduces avoidable offscreen rendering, not the number of DOM/model records or a guaranteed memory limit; regenerate older reports to use it.

Complete inline Text with **4,096 or more rows**, including headers/comments, now automatically uses the same browser offscreen-rendering mechanism to reduce repeated Timeline → Text repainting. Text-only reports benefit too, without new options. Inline mode additionally measures each block's real trace-row width in a batch, retaining the horizontal extent of long rows not yet visited rather than sizing from visible blocks alone. Filtering, folding, reordering and narrow/wide font changes refresh these cached widths; ordinary view round trips do not remeasure them, and expanded source retains normal layout. Initial preparation and size refreshes can still be expensive. Complete DOM, arguments, sources, selections, find and print remain available: this is neither on-demand downloading nor windowing, and it does not change single/sidecar output-selection thresholds. See [measurements and reproduction](performance-view-roundtrip.md).

New large sidecar Text reports (more than 4,096 original records, including headers) use network resources of up to 4,096 records instead of downloading a monolithic `text.html` before preparation. Each chunk preserves complete rows/source placeholders and original order, with verification, loading progress, cancellation and retry. A separate HTML-resource cache retains at most 4 chunks and 16 MiB of verified UTF-8 bytes; oversized chunks load without being cached. Cancellation discards detached nodes; reentry reuses retained chunks but must refetch evicted ones. **All records still prepare before a complete mount: this is not viewport windowing or a bound on DOM/model memory.** Small/older sidecars keep their complete `text.html`; single output and auto at/below its byte threshold do not use these external chunks. Regenerate older reports to use this delivery.

Sidecar resources of at least 1 MiB use up to two lazily started, reusable Workers for SHA-256 verification. Original byte buffers transfer back before main-thread decoding. Unsupported browsers retain full main-thread verification; a running Worker failure rejects active pool jobs and never caches unverified data, and Retry uses the main thread. The pool size is not a bound on queued resources or total memory. Text prefetches only the next chunk, overlapping download/verification with current-block parsing rather than loading every resource at once. Default single output, auto thresholds and complete analysis scope remain unchanged. See [parallel checksum measurements](performance-checksum-workers.md) and the earlier [Text delivery measurements](performance-text-delivery.md). Regenerate older reports to use this delivery.

**Raw capture files:** binary trace-cmd containers are auto-detected: `funcgraph trace.dat --timeline --output trace.html`. Native dependencies, pinned submodules, buffer selection and limitations are documented in [Binary raw input](raw-input.md); bare trace_pipe_raw pages are not supported.

Report loading: ordinary reports remain self-contained and work offline. Use `funcgraph TRACE --timeline --report-mode sidecar --output REPORT_DIRECTORY` and `fgview REPORT_DIRECTORY` to defer Text and source loading. Timeline opens without Text rows; Compare loads on demand. Unified filtering reads a complete Text index without mounting the Text DOM. When Text first opens, windowed mode uses the complete index and loads only the rows it needs. Full mode prepares all rows in detached batches; final layout can still block and the complete DOM stays mounted. Saved Text preferences and line anchors override the initial Timeline view. Sidecar source bodies load on demand in verified chunks of up to 64 records, with progress, retry and cancellation. The source cache retains up to 8 chunks and 16 MiB of verified UTF-8 JSON bytes, not a complete-report memory bound. Compact resolved hover positions need no source-body request. Single-file sources remain embedded. Optional `--report-mode auto --sidecar-threshold BYTES` selects sidecar strictly above the explicit complete-HTML byte threshold. See the [viewer guide](viewer.md) for sharing, updates and error recovery.

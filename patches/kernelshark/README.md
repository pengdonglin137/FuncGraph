# KernelShark 补丁

`third_party/kernelshark` 固定为上游 KernelShark 2.2.1（`adbd1f326e655f6ef0c7c866580e8b13750446ab`），不在子模块内修改或提交。这里的 `series` 定义按顺序应用的补丁；构建只修改 `build/` 中的源码副本。

| 补丁 | 用途 |
| --- | --- |
| `0001-load-sibling-funcgraph-plugin.patch` | 仓库版 KernelShark 启动时加载相邻的 FuncGraph 插件；系统安装版不受影响，仍可用 `-p` 手动加载插件。 |
| `0002-expose-trace-view-bridge.patch` | 暴露已加载的事件行、A/B 标记和加载通知，允许调用树定位精确事件而不移动标记。调用树逻辑仍由插件维护。 |
| `0003-task-track-extension.patch` | 在原生主图为所选任务预留可变高度的子轨道；提供上下文菜单、绘制和精确行选择通知。普通重绘不再重复发送 A/B 变化通知。 |
| `0004-timeline-keyboard-navigation.patch` | 主图聚焦时支持 WASD、聚焦区间和全图适配；键盘缩放跟随鼠标指向的时间点，鼠标经过主图时不抢走搜索框的焦点。 |
| `0005-tabbed-trace-details.patch` | 让原始事件和插件的调用树共用一个可折叠的底部标签面板，保留全宽时间轴。 |
| `0006-share-timeline-keys-with-event-table.patch` | 选中事件后仍可使用时间轴快捷键，不抢搜索框焦点，方向键和 Home 继续操作事件表。 |
| `0007-reveal-task-extension-lane.patch` | 搜索结果不在当前可见的深度时，滚动时间轴到对应调用层。 |
| `0008-keep-time-ruler-above-scrolling-tracks.patch` | 将时间标尺移到滚动区外，在浏览深层调用时保持可见。 |
| `0009-preserve-trace-details-splitter-space.patch` | 主图不再按轨道内容限制最大高度，收起再展开时按窗口可用空间恢复详情面板。 |
| `0010-keep-time-ruler-labels-readable.patch` | 刻度对齐整时间，随缩放调整精度，按实际文字宽度避让。 |
| `0011-reveal-task-extension-without-rendering.patch` | 按轨道布局定位展开的任务和搜索命中的调用层，不为滚动同步重建图形。 |
| `0012-rebind-timeline-model-on-data-reload.patch` | 重新加载事件后，将直方图绑定到新的事件行，再刷新轨道。 |
| `0013-extend-event-context-menu.patch` | 允许插件按原始事件行扩展事件表的右键菜单。 |
| `0014-use-nanosecond-timeline-zoom.patch` | 放大时按整数分桶逐步缩小到 1 ns/像素；聚焦极短区间时不再预留过宽的边距。 |
| `0015-share-selection-fit-with-event-table.patch` | 让时间轴和事件表的 `F` 都先交给插件定位选中区间，无活动区间时继续使用 A/B。 |
| `0016-indicate-maximum-timeline-zoom.patch` | 时间标尺在放大上限显示 `Max · 1 ns/px`，不占用轨道高度。 |
| `0017-keep-event-hover-responsive.patch` | 悬停同一原始事件时复用摘要，避免在鼠标事件内触发重绘；工具栏显示不下的内容可通过提示查看全文。 |
| `0018-bound-timeline-bin-search.patch` | 缩放和平移时先在上一分桶的事件附近查找，缩小二分搜索范围；超出探测上限时仍用全范围二分。 |
| `0019-preserve-timeline-bin-boundaries.patch` | 保留时间窗首尾处的事件；平移时复用未变化的分桶，并重算归属变化的末桶。空窗口不会把范围外事件计入可见计数。 |
| `0020-distinguish-visibility-from-row-changes.patch` | 区分原生筛选和事件行变更。筛选时保留仍可见的事件选中项，重载或修改时钟偏移时通知插件更新。 |
| `0021-avoid-event-table-content-fit-on-resize.patch` | 事件表尺寸变化时不重新扫描单元格内容，宽度变化只调整 `Info` 列的填充空间。 |
| `0022-preview-filtered-original-events.patch` | Events 在不更改筛选的情况下预览被隐藏的目标事件，并在其恢复可见时重新选中原始行。 |
| `0023-refresh-event-visibility-without-rebuilding-table.patch` | 原生筛选只刷新 Events 的可见行，不重建表格或重新测量列宽；保留搜索条件，废弃旧可见行上的搜索结果。 |
| `0024-run-events-search-in-bounded-batches.patch` | Events 分批搜索，不阻塞界面或从工作线程访问 Qt 模型；支持暂停、继续，以及筛选或重载时取消搜索。 |
| `0025-adapt-events-search-layout-to-window-width.patch` | Events 搜索栏在窄窗口换成两行，查询、导航和进度控件不需要通过溢出菜单访问。 |
| `0026-unify-events-timeline-follow-navigation.patch` | 键盘选行与鼠标、搜索共用跟随开关；右键可单次定位且保留 A/B；跟随视口内的事件无需重置时间模型。 |
| `0027-return-to-details-after-viewing-original-events.patch` | 从详情查看原始事件后，Events 页签旁提供返回入口，保留原来的详情内容与阅读位置。 |
| `0028-copy-exact-events-after-filtering.patch` | 修复筛选后双击单元格可能打开错误事件的问题；通过快捷键、行菜单或隐藏事件预览复制准确的事件字段。 |
| `0029-return-to-raw-event-after-inspection.patch` | 从 Events 反查调用或等待后，可返回原始事件行；行被筛选隐藏时预览，不移动时间轴或标记。 |
| `0030-bound-tall-timeline-framebuffer.patch` | 超高时间轴用逻辑画布保留全部滚动范围，OpenGL 只分配视口大小的缓冲区，同步原生轨道和 FuncGraph 的绘制及命中坐标。 |
| `0031-filter-events-by-recorded-cpu.patch` | Events 提供独立 CPU 下拉筛选，使用原始行映射保留精确选择和隐藏行预览。 |
| `0032-filter-events-by-recorded-type.patch` | Events 下拉框只列记录中实际出现的事件类型，并可与 CPU 和原生筛选叠加。 |
| `0033-reveal-events-hidden-by-local-filters.patch` | 隐藏事件预览说明筛选原因，并可只清除挡住该行的 Events 本地筛选。 |
| `0034-use-flat-events-row-mapping.patch` | Events 只为可见事件建立顺序行映射；没有筛选时直接使用原始行号，切换筛选保留阅读位置。 |
| `0035-avoid-rebuilding-unchanged-filter-indexes.patch` | 原生筛选只检查已启用的过滤条件；若轨道可见性不变，则复用 CPU 索引。仅可见性变化时也复用任务索引。 |
| `0036-index-native-cpu-collections-in-one-pass.patch` | 多 CPU 记录共用一次扫描来分组候选行，再按原算法生成每个 CPU 的索引区间；不改变轨道事件和行号。 |
| `0037-refresh-only-cpus-with-visibility-changes.patch` | 原生筛选和清除筛选只重建轨道可见性实际变化的 CPU 索引；其他 CPU 和记录复用现有索引。 |
| `0038-open-recent-traces-from-start-page.patch` | 空窗口提供打开文件和最近记录；已有记录时可从 File 菜单切换，不自动载入历史记录。 |
| `0039-collapse-cpu-tracks-without-filtering.patch` | 折叠独立的 CPU 轨道，不改变筛选或已选 CPU；同步任务轨道、标记和滚动坐标。 |
| `0040-finish-trace-loading-on-reader-notification.patch` | 打开、追加和恢复会话由后台读取完成通知驱动；仅慢读取显示进度，追加失败保留已有数据。 |
| `0041-bound-events-initial-column-fit.patch` | Events 初始列宽每列只测量最多 96 行，保留表头双击的手动适配精度。 |
| `0042-recognize-trace-cmd-files-by-signature.patch` | 按文件头识别 trace-cmd；允许打开 `.data` 或无后缀的真实记录，不再假定所有 `.dat` 都是内核追踪。 |
| `0043-extend-events-toolbar.patch` | 允许插件在 Events 工具区添加操作，并按窗口宽度调整布局。 |
| `0048-open-traces-by-drag-and-drop.patch` | 从文件管理器把单份本地记录拖入窗口，沿用正常打开和失败保护，只读取、不移动原文件。 |
| `0049-guard-session-restore-when-recordings-are-unavailable.patch` | 恢复会话前在后台检查引用的记录。文件缺失、不可读或修改时间变化时，保留当前分析和会话配置。 |
| `0050-reuse-events-filter-projections.patch` | Events 有界缓存近期筛选的行映射，叠加条件时复用兼容候选集；记录或原生可见性变化时清空缓存。 |
| `0051-compact-dense-events-row-mappings.patch` | 用带分块计数的位图存储宽筛选结果，稀疏结果仍用行号；保留双向映射、阅读位置和有界缓存。 |
| `0052-specialize-first-events-type-filter.patch` | 单独筛选一种记录事件且原生未隐藏任何行时，直接比较事件键，不在打开记录时额外建索引。 |
| `0053-wrap-timeline-marker-controls-in-narrow-windows.patch` | 用实际控件宽度决定时间轴工具栏是否换行，窄窗保留 A/B、时间戳和差值。 |
| `0054-keep-events-search-field-readable-in-narrow-windows.patch` | Events 搜索栏按宽度将筛选、查找和结果分组排布，保留输入框宽度、焦点和搜索进度。 |
| `0055-render-only-nearby-cpu-tracks.patch` | 多 CPU 时间轴只生成视口附近的 CPU 轨道，完整保留轨道位置、滚动范围和 A/B 锚点。 |
| `0056-resize-timeline-after-layout.patch` | 由 Qt 布局确定时间轴视口尺寸，合并中间的视口调整，避免 OpenGL 缓冲区重复分配。 |
| `0057-add-keyboard-return-between-trace-details-pages.patch` | 在 Events 和详情区用 `Alt+Left` 触发现有返回操作；打开原始事件后将焦点交给 Events 表格。 |
| `0058-restore-last-session-from-start-page.patch` | 启动页可恢复上次会话；关闭未打开记录的窗口不会覆盖已有会话。 |
| `0059-expose-session-extension-state.patch` | 随会话保存和恢复插件状态；先恢复轨道布局，再恢复时间窗口，避免中间布局扩大已保存的范围。 |
| `0060-restore-session-plots-and-filters-in-one-pass.patch` | 绑定记录前应用已保存的轨道和 Events 筛选；首次绘制准备好轨道后再放置 A/B 的轨道标记。 |
| `0061-restore-cpu-track-visibility.patch` | 恢复会话时保留 CPU 轨道的折叠状态；没有此设置的旧会话默认展开。 |
| `0062-notify-plugins-before-appending-trace-rows.patch` | 在追加的事件行正式替换视图前通知插件，以便保留原流中的详情和筛选。 |
| `0063-merge-recorded-cpu-entries-with-a-heap.patch` | 用最小堆合并有事件的 CPU，不再为每条事件扫描所有 CPU；同时间戳按 CPU 编号排列。 |
| `0064-add-explicit-start-page-and-session-launch.patch` | 允许启动器直接进入启动页或恢复上次会话；没有已保存的会话时留在启动页。 |
| `0065-wrap-events-actions-and-marker-delta-independently.patch` | 窄窗下将 A/B 差值和 Events 的跟随、检查操作单独换行，避免撑宽整个工作区。 |
| `0066-keep-timeline-task-plot-transient.patch` | Timeline 临时显示选中任务，不改变手动添加的轨道或会话轨道配置；有界复用近期的预览数据索引，重载时清空。 |
| `0067-reuse-viewport-sized-funcgraph-surface.patch` | 打开 FuncGraph Timeline 时，OpenGL 缓冲区跟随视口而非轨道高度；切换任务或深度时不再重建缓冲区。 |
| `0068-keep-trace-details-back-available-across-workspace.patch` | 有可返回的详情页或事件时，焦点留在 Timeline 或 Find 也可以用 `Alt+←` 返回。 |
| `0069-open-saved-session-from-start-page.patch` | 启动页可直接打开已保存的会话，分开排列记录与会话操作，并统一会话选择框的名称。 |
| `0070-separate-recent-trace-names-from-directories.patch` | 启动页的最近记录分两行显示文件名和目录，悬停可查看完整路径。 |
| `0071-expand-trace-details-without-losing-timeline.patch` | 一键临时扩大详情区，保留时间轴及普通分隔比例。 |
| `0072-share-pointer-and-navigation-row-on-medium-windows.patch` | 中等宽度时指针读数与平移、缩放同排；事件摘要可省略，悬停仍可查看全文。 |
| `0073-fit-time-ruler-ticks-to-their-displayed-precision.patch` | 按实际显示精度选择不重叠的标尺刻度，平移时保持整刻度基准。 |
| `0082-defer-unused-interval-end-events.patch` | 原生区间轨道在当前窗口没有匹配起点时，不扫描或排序终点。 |
| `0083-skip-scheduler-layers-without-task-starts.patch` | 原生调度插件读入时记录有唤醒或抢占起点的任务，绘制时跳过不可能出现的区间；索引达到上限后沿用完整扫描。 |

更新补丁时，在独立开发检出上以锁定提交为基线，用 `git format-patch` 导出，按顺序更新 `series`，再执行：

```bash
bash integrations/kernelshark/build.sh check
bash integrations/kernelshark/build.sh
```

升级上游时，同时更新子模块 gitlink、`third_party/versions.json`、此处基线和插件的 ABI 检查。随后重新验证构建、**Tools → FuncGraph Timeline**、**Tools → FuncGraph Call Tree** 和 **Tools → Analyze with FuncGraph**。与上游无关的界面集成代码仍放在 `integrations/kernelshark/`，不必做成上游补丁。

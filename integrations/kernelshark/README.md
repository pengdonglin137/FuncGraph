# Analyze with FuncGraph from KernelShark / 从 KernelShark 打开 FuncGraph

Open a `trace.dat` in the bundled KernelShark to inspect function calls beside its CPU/task plots and event list. Use the separate browser report for wait-chain analysis, source links, and portable HTML.

在仓库版 KernelShark 里直接看调用树，和 CPU／任务图、事件列表联动。需要等待链、源码链接或离线分享时，再生成浏览器报告。两个入口都读同一份 `trace.dat`，不需要转换。

## Build the bundled UI / 构建仓库自带的界面

KernelShark 2.2.1 is an optional pinned Git submodule. The build copies the pinned sources into `build/` and keeps the compiled UI and plugin there. It does not run `sudo`, install system files, or add Qt to FuncGraph's Python package. KernelShark keeps its upstream licenses in `third_party/kernelshark/LICENSES`.

The plugin defaults to an optimized `Release` build. For debugging, configure the plugin explicitly with `-DCMAKE_BUILD_TYPE=Debug`. 插件默认以 `Release` 构建；需要调试时，可以在配置插件时显式指定 `-DCMAKE_BUILD_TYPE=Debug`。

上游改动和 uftrace 一样独立维护：构建时按 [`patches/kernelshark/series`](../../patches/kernelshark/series) 把补丁应用到源码副本。运行 `bash integrations/kernelshark/build.sh check` 可以只检查补丁，不编译 Qt。参见[补丁维护说明](../../patches/kernelshark/README.md)。

Ubuntu 示例：先安装[原生解码库](../../docs/raw-input.cn.md#可选依赖)，再安装 KernelShark 的桌面构建依赖。若原生库装在私有路径，构建和运行时需保留对应的 `PKG_CONFIG_PATH`、`LD_LIBRARY_PATH`。

```bash
sudo apt-get install cmake libjson-c-dev freeglut3-dev libxmu-dev libxi-dev qtbase5-dev fonts-freefont-ttf
git submodule update --init third_party/kernelshark
bash integrations/kernelshark/build.sh
bash integrations/kernelshark/run.sh
```

在图形桌面环境中，不传文件即可打开界面，再通过 **File → Open Trace File**（`Ctrl+O`）选择记录。若当前目录有 `trace.dat`，KernelShark 会按上游默认行为直接加载它。也可以用 `bash integrations/kernelshark/run.sh /path/to/trace.dat` 在启动时打开指定文件。

Run the launcher in a graphical session. With no file argument, the desktop window opens and you can select a trace with **File → Open Trace File** (`Ctrl+O`). KernelShark loads `trace.dat` automatically if it exists in the current directory. Pass a path to open a specific trace at startup.

## Native Timeline / 原生时间轴

Open a trace-cmd recording in the repository build. Right-click a task track (or a task's event on a CPU track) and choose **Expand FuncGraph Timeline**. Alternatively use **Tools → FuncGraph Timeline** and select a task in the toolbar. Choose an entry CPU and how many call levels to show; the CPU filter applies to switch-out CPU for waits. Expand one task at a time, and use the same menu to collapse it.

在仓库版打开 trace-cmd 记录后，右击任务轨道，或 CPU 轨道上该任务的事件，选择 **Expand FuncGraph Timeline**。也可以从 **Tools → FuncGraph Timeline** 打开，再用工具栏下拉列表选择任务、CPU 和深度。一次展开一个任务；函数按入口 CPU 筛选，等待段按切出 CPU 筛选。

**Call depth** defaults to **All levels** and shows the number of available call levels for the selected task. Scroll down to see deeper lanes, or choose a smaller number for a compact view. **Call depth** 默认显示全部可用层级，并标出当前任务的层数。向下滚动可看更深的调用，也可主动选择较少层数，让时间轴更紧凑。

打开 **Task** 下拉框后，可输入任务名的一部分或精确 PID。勾选 **Function events only** 可暂时隐藏没有函数入口事件的任务；查看纯调度记录时请取消勾选。用鼠标单击结果，或用方向键与 `Enter` 确认；`Esc` 关闭且不切换任务。

Open **Task** to search by a substring of the task name or an exact PID. **Function events only** hides tasks without recorded function entry events; uncheck it for scheduling-only traces. Click a result or use the arrow keys and `Enter`. `Esc` closes the picker without switching tasks.

**Color** defaults to **Context**, using the HTML Timeline’s light palette for recorded task (blue), SoftIRQ (green), HardIRQ (orange), and NMI (purple) contexts. You can instead color by **Function** or entry **CPU**. An individual call keeps its color when you zoom; gray groups represent multiple calls too close to draw separately.

**Color** 默认按 **Context** 上色，沿用 HTML 时间轴的浅色配色：任务上下文用蓝色，SoftIRQ 用绿色，HardIRQ 用橙色，NMI 用紫色。也可改按函数名（**Function**）或入口 **CPU** 上色。缩放不改变单条调用的颜色；灰块表示当前尺度下无法分开绘制的一组调用。

Gray groups count the calls under the current CPU filter. Hover to see the count. Click to zoom in, or choose a call from the list if zooming cannot split the group. 灰块的计数遵循当前 CPU 筛选。悬停查看计数，单击放大；若再放大也无法拆分，单击会列出组内调用供选择。

时间轴最多放大到每个逻辑像素 1 ns。函数名优先显示在切片内；窄切片可以借用同一轨道的空白显示名称，无需先放大到上限。空位不足时尽量显示名称开头和省略号。标签不会拉宽切片或扩大点击范围。悬停或打开详情可查看全名和耗时。

The timeline zooms to 1 ns per logical pixel. Names go inside slices when they fit. Narrow slices can use nearby space at any scale, with an ellipsis when only a prefix fits. Labels do not widen slices or their hit areas. Hover or open Selection Details to read the full name and duration.

- **单击**函数切片或等待段，同步原始事件与匹配的调用，并更新 **Selection Details**。详情面板已展开时自动切到该标签；已收起时保持收起。**双击**放大该段。展开、缩放和定位都不移动已有的 A/B 标记。
- **Off-CPU** 区分阻塞、抢占或其他可运行等待；有观测到唤醒时，另标出唤醒后到重新上 CPU 的一段。多个阶段挤在同一像素时显示灰块：单击放大，到达上限后可从菜单选择阶段，不会跳到其他阶段的事件。只有记录了匹配的 `sched_blocked_reason` 才显示阻塞位置和 I/O wait；缺失就是未知。纯调度记录仍能看等待段，不需要 `function_graph`。
- 原生轨道宽度按事件时间戳绘制，表示经过时间（可包含等待），不是 CPU 自身耗时。首次发现任务时分批扫描整份记录；之后切换到未缓存的任务，只扫描可能含有相关调用、调度或丢失事件的范围。工具栏显示进度；只绘制完整的调用和等待区间，数据缺失时提示 **partial data**。源码交叉浏览、跨记录对比和分享仍使用 HTML 报告。

Click a function slice or a wait to select the recorded event and matching call and update **Selection Details**. The tab opens if the details panel is already expanded; a collapsed panel stays collapsed. Double-click to zoom. A/B markers stay put. A scheduling-only trace can show off-CPU intervals without function calls; blocked location and I/O wait require matching `sched_blocked_reason` evidence. After discovering tasks across the whole recording, the view skips unrelated ranges when indexing an uncached task. It shows complete intervals only.

If wait phases share a pixel, the gray pixel zooms in on click. At maximum zoom it opens a menu to pick the exact phase and its original event.

右击单个函数切片或等待段，可显式打开 **Selection Details**（即使详情区已收起），或选择 **Fit this interval** 放大该段。用 **Original events** 直接跳到记录中的入口、返回或调度事件；缺失的事件不会出现在菜单中。函数切片还可复制全名。打开菜单本身不改变选择或 A/B 标记。

Right-click an individual slice to explicitly open **Selection Details**, fit the interval, or jump to a recorded event via **Original events**. Function slices also let you copy the full name. Opening the menu does not select the slice or move A/B markers.

首次展开任务时分批建立索引。切回某个任务会恢复该任务的 CPU、深度、纵向滚动位置和上次检查的函数或等待段，不改动水平时间范围、原始事件选择、A/B 标记或详情面板的开合。调用和等待索引最多缓存三个非当前任务，估算上限 64 MiB；索引被淘汰后返回该任务，查看位置仍会在重新索引后恢复。切换任务时还会复用同一记录中已验证的调度切换 PID，避免重复读取无关切换；缓存满后仍会读取后续事件。重载记录会清空这些状态。

The first visit indexes a task in batches. Returning restores that task's CPU and depth filters, vertical scroll position, and last inspected call or wait. It leaves the horizontal viewport, event list selection, A/B markers, and panel visibility unchanged. The cache holds up to three inactive task indexes within an estimated 64 MiB; view state survives index eviction. Reloading the trace clears both.

指针在轨道或标尺上移动时，竖向参考线跟随指针，标尺显示该像素列起点的时间（纳秒精度），不吸附到附近事件。拖选或移出绘图区后隐藏，不改变 A/B 标记。 The pointer guide spans the tracks, and the ruler shows the start time of the pointed-at column in nanosecond precision, without snapping to nearby events or changing A/B.

时间标尺固定在轨道顶部。缩放时自动调整刻度间隔和显示精度，拖动时间轴时，同一刻度随时间移动。在标尺上用 `W` / `S`，可以鼠标所在时间为中心缩放。 The time ruler stays visible above the scrolling tracks, adjusts tick spacing and precision as you zoom, and can anchor keyboard zoom.

**查找函数**：展开任务后，点工具栏的 **Find calls** 或按 `Ctrl+F`。输入函数名的一部分即可查找当前任务、入口 CPU 和深度范围内的完整调用，不限于屏幕上的时间范围。用 **Next** / **Previous**（输入框内 `Enter` / `Shift+Enter`）逐条定位，`Esc` 关闭查找。跳转会滚到对应调用层并更新详情，不移动 A/B 标记。

**Find calls** (`Ctrl+F`) searches complete calls by case-insensitive function name within the selected task, entry CPU, and depth, including calls outside the viewport. Use **Next** / **Previous** or `Enter` / `Shift+Enter` in the search field to jump to a call without moving A/B; `Esc` closes the search.

窄窗口仍可直接选择任务和 CPU，也保留 **Find calls**。调用深度和配色收进 **View** 菜单；调回宽窗口时恢复独立下拉框，不改变当前筛选或查找。状态文字被省略时，可悬停查看全文。

### Trace Details / 详情面板

The timeline stays full-width. **Events**, **Call Tree**, and **Selection Details** share one resizable panel below it. Use **Hide details** for more tracks; click a tab to reopen the panel. **Tools → FuncGraph Call Tree** also opens the **Call Tree** tab.

时间轴始终保持全宽。底部 **Events**（原始事件）、**Call Tree**（调用树）和 **Selection Details**（选中调用或等待的详情）共用一个可调高度的面板。点 **Hide details** 收起，点标签重新展开。也可以通过 **Tools → FuncGraph Call Tree** 直接进入调用树。

默认给时间轴保留约三分之二的可用高度。拖动横向分隔条调整比例；收起再展开会恢复原高度，若收起期间缩放了窗口则按原比例恢复。 By default the timeline gets about two-thirds of the available height. Drag the divider to change it; reopening details restores the previous height or its share if the window was resized while collapsed.

收起详情后仍可选中切片或等待段；重新打开 **Selection Details** 时才加载最后选中的详情。 You can still select slices and waits while the panel is collapsed. **Selection Details** loads only the latest selection when reopened.

切片或等待段滚出视野后，点 **Selection Details → Locate** 可回到对应轨道。只在需要时缩放，并将键盘焦点交还时间轴；保留详情阅读位置、原始事件选中项和 A/B 标记。

如果目标被筛选隐藏，详情会注明被排除的 CPU 或调用深度。**Locate** 不改筛选；需要立即查看时，点 **Show on timeline**，只调整挡住目标的筛选。 Use **Locate** to return to the inspected call or wait without changing filters. If the target is filtered out, **Selection Details** identifies the excluded CPU or depth. **Show on timeline** adjusts only the blocking filters and preserves the current details, event selection, and A/B markers.

从事件表反查时，在函数入口或返回事件上右键，选择 **Inspect call in FuncGraph**。它会展开对应任务的时间轴并打开该次调用的详情；切片超出当前视口或太窄时自动调整时间范围，已清楚可见时不改变缩放。操作保留原始事件、A/B 标记和筛选。若入口或返回缺失，状态栏会提示没有完整调用。 In **Events**, right-click a function entry or return and choose **Inspect call in FuncGraph**. It opens the task timeline and details, fitting the slice only if it is off-screen or too narrow. It selects the exact event you clicked and leaves A/B and filters unchanged. Unpaired events report that no complete call was recorded.

选中函数后，标题显示函数名和执行上下文（如任务或 IRQ）。顶部摘要固定显示耗时、可复制的原始返回值、CPU、调用深度和任务／PID；切换标签或滚动参数时仍然可见。宽窗口中，左栏的 **Arguments** 列出参数名和采集值，**Context & Timing** 显示父调用、返回地址和精确时间，**Call Stack** 显示已记录的调用链。右栏默认更宽，可同时对照 **Function Source** 或 **Caller Source**，带行号、语法高亮和整行定位标记。滚动代码时，源码位置固定在顶部，可点 **Copy** 复制位置。宽窗口可拖动栏间分隔线；窄窗口自动合为一组全宽标签。通过 **Original events** 菜单可打开入口或返回事件，不移动 A/B 标记。

The function name and execution context sit above a summary of elapsed time, selectable raw return value, CPU, depth, and task/PID. The summary stays visible when switching tabs or scrolling. In a wide window, **Arguments** separates parameter names from captured values. Parent, return address, and timing are in **Context & Timing**; recorded frames are in **Call Stack**. The wider right pane shows **Function Source** or **Caller Source** with line numbers, syntax coloring, and full-line highlighting. The resolved location stays above the scrolling code; use **Copy** to copy it. Drag the divider to resize the panes; narrow windows use one full-width tab group. Use **Original events** to reveal the entry or return record without moving A/B.

如果当前预设能确定参数数量，多采集的寄存器槽默认折叠；点击 **Extra slots (not parameters)** 可查看原始值。 When the preset identifies the parameter count, surplus captured slots are collapsed by default; click **Extra slots (not parameters)** to inspect their raw values.

参数值保留十六进制原值；BTF 无法对应的槽位才标为 `argN`，超出已解析形参数量的槽位单列。经过时间来自事件时间戳，与追踪器记录的耗时分别显示。 Argument values are kept in hexadecimal. Unresolved slots use `argN`; slots beyond the resolved parameter count are listed separately. Event elapsed time and tracer-reported duration are shown separately.

在 **Context & Timing** 或 **Call Stack** 中，点有链接的父调用或栈帧可直接查看该次调用，并同步时间轴和原始事件选中项。调用栈会滚动到选中帧；用标题旁的返回箭头回到上一条调用。CPU 和深度筛选保持不变；若目标切片被隐藏，仍可查看详情，状态栏会提示。未完整记录的帧只显示名称，不提供跳转。

切换宽窄布局时，详情记住上次浏览的窗格，包括源码和等待的 **Related events**，即使焦点已回到时间轴也一样。调用栈只在查看新调用时自动定位；来回切换标签或收起详情，不会打断手动滚动后的阅读位置。

Click a linked parent or frame in **Context & Timing** or **Call Stack** to inspect that invocation and select it in the timeline and event list. The stack scrolls to the selected frame. Use the back arrow next to the title to return to the call you were inspecting. CPU and depth filters stay unchanged; the status bar indicates when they hide the target slice. Incomplete frames are shown without a link.

选中等待段后，**Wait summary** 显示总离 CPU 时长、已记录的阻塞位置及 I/O wait。有唤醒记录时，按实际用时绘制「切出到唤醒」「唤醒到切入」两段比例条，沿用时间轴配色。**Related events** 按事件、时间和 CPU 分列，点击事件名可跳到原始记录。宽屏可拖动分隔线调整两栏，窄屏切换全宽标签。缺失的事件标为未记录，不推测原因或阶段。

For an off-CPU interval, **Wait summary** shows elapsed time, recorded blocked location and I/O-wait status. An observed wake-up adds a proportional phase bar using the timeline colors. **Related events** aligns event names, timestamps, and CPUs; click a recorded event to open it in **Events**. Drag the divider to resize both panes in wide windows. Narrow windows use full-width tabs.

也可以在 **Events** 中右键点击阻塞原因、唤醒或 `sched_switch` 事件，选择 **Inspect wait in FuncGraph**。唤醒事件定位被唤醒的任务；`sched_switch` 子菜单区分切出和切入的 PID。必要时调整时间范围以显示对应阶段，而非只跳到事件时间。反查保留点中的原始事件和 A/B 标记；没有完整配对时会提示。 In **Events**, right-click a blocked-reason, wake-up, or `sched_switch` event and choose **Inspect wait in FuncGraph**. Wake-up follows the target task, not the waker. For `sched_switch`, choose the outgoing or incoming PID. The view fits the relevant phase if needed, keeps the clicked event and A/B markers, and reports when there is no complete recorded interval.

### Kernel preset / 内核预设

Use the same kernel build as the recording. Create a preset with `fgreport init`, then use it at launch or choose **Preset** in **Selection Details** when inspecting a function:

```bash
./fgreport init my-kernel --vmlinux /path/to/vmlinux --kernel-src /path/to/linux
bash integrations/kernelshark/run.sh --preset my-kernel /path/to/trace.dat
```

The picker updates source locations (function and recorded return site), the BTF prototype, and available argument names for the selected slice without changing the trace selection, viewport, or A/B markers. Lookup runs in the background; captured values remain available if metadata cannot be resolved. Native lookup uses `vmlinux`, BTF and source settings, not HTML-specific filters or render options. **Analyze with FuncGraph** starts with the same preset choice and lets you override it.

请为记录选择同一次内核构建对应的 `vmlinux`。可以在启动时选择，也可以在 **Selection Details** 查看函数时通过 **Preset** 切换；当前切片的函数源码位置、返回地址源码位置、BTF 原型和可用的参数名会后台更新，不改动选中事件、视口或 A/B 标记。元数据无法解析时，仍可查看原始字段。HTML 专用的过滤和显示选项不会应用到原生视图。打开 **Analyze with FuncGraph** 时会带入当前选择，也可为该次导出单独修改。

返回最近查看过的调用时，已解析的源码和原型可直接显示，不必等待另一项查询完成。修改配置或重新打开 trace 会清空界面中的预览缓存。 Recently resolved previews can reopen without waiting for another lookup. Changing the config or opening a trace invalidates the GUI preview cache.

连续查看同一预设的多个函数时，会复用符号索引和 `addr2line` 进程。解析器空闲后会自动退出以释放调试信息占用的内存；已解析的预览仍可直接显示。切换预设或修改配置会重新初始化。 Consecutive lookups reuse a symbol index and `addr2line` process for the active preset. The process exits when idle to free debug-data memory; cached previews remain available. Changing the preset or config starts a new session.

**Configured default** follows `FG_PRESET` or the `[fgreport]` default. **No preset** (or `run.sh --no-preset`) skips the named preset but still uses `[default]`. To use a different config file, pass `run.sh --config FILE`. **Configured default** 遵循 `FG_PRESET` 或 `[fgreport]` 默认值；**No preset**（或 `run.sh --no-preset`）只跳过命名预设，仍读取 `[default]`。如需指定其他配置文件，使用 `run.sh --config FILE`。

### Timeline Shortcuts / 时间轴快捷键

The shortcuts work in the graph and after selecting a row in **Events**, even with no expanded FuncGraph track. In **Events**, the arrow keys and `Home` still navigate the event list (use `A`/`D` and `0` for the timeline). Search fields and menus keep their normal keyboard behavior.

聚焦主图或点选 **Events** 中的一行后都能用快捷键，不必再点回时间轴。在事件表中方向键和 `Home` 保留表格导航功能，可用 `A`/`D` 平移时间轴、`0` 回到全图。搜索框和菜单不受影响。

| Keys | Action / 用途 |
| --- | --- |
| `W` / `+` / `=` · `S` / `-` | Zoom at the pointer, or at the center if it is outside the plot · 以鼠标指向的时间点放大／缩小；鼠标不在绘图区时用视口中心。 |
| `A` / `←` · `D` / `→` | Pan left / right · 向左 / 右平移；可长按。 |
| `F` | Fit the inspected FuncGraph slice or wait phase and reveal its lane; otherwise fit A–B · 聚焦当前检查的切片或等待阶段并滚动到对应轨道；没有活动选区时放大 A–B 区间。 |
| `0` / `Home` | Fit the entire trace · 显示全图。 |
| `?` | Show **Help → Timeline Shortcuts** · 查看快捷键。 |

平移、缩放和回到全图都不会移动 A/B 标记。原有的 `Ctrl+A`、`Ctrl+B` 仍用于切换活动标记。

从详情跳到同一次调用的入口、返回，或同一等待阶段的原始事件后，可直接在 **Events** 里按 `F`，无需切回时间轴。选择无关事件后，`F` 恢复为聚焦 A–B；如果活动切片被筛选隐藏，则提示原因，不改变视口。 From the related original event in **Events**, `F` still fits the inspected call or phase without stealing table focus. An unrelated event restores A–B fit.

时间轴最细可放大到 **1 ns / 逻辑像素**，到达上限时标尺左侧会显示 **Max · 1 ns/px**。双击切片或选中后按 `F`，可直接聚焦到该次调用。即使到达上限，极短的调用也可能只有几像素宽；在切片上悬停或单击打开详情即可读取全名和耗时。

灰色块表示多个调用挤在同一个像素里。单击通常会继续放大；如果调用的时间戳完全相同，或者已经放到最细，单击会列出块内的调用。列表显示函数名、耗时和 CPU；选中后直接查看该次调用的详情，不改变时间范围或 A/B 标记。

## Native call tree / 原生调用树

1. 在仓库版 KernelShark 打开含 `function_graph` 事件的 `.dat`，选择 **Tools → FuncGraph Call Tree**。不需要启动 `fgreport` 或浏览器。
2. 默认跟随时间轴的可见范围。设置 A、B 两个标记后只分析标记之间的区间，顺序不限；缩放不会改变 A/B 分析范围。
3. 用 **Selected task** 或 **Selected CPU** 跟随当前活动标记对应的 PID 或 CPU，也可用 **All tasks** 查看整个区间。选中函数入口或退出事件时，面板定位该调用。
4. 在调用树双击函数，或点击 **Go to entry**／**Go to return**，会滚动到对应时间和事件行，不会移动 A/B。若事件列表的过滤器隐藏了该行，先清除相应过滤器。
5. 选中完整调用后，点 **Inspect call** 可直接打开对应任务的时间轴和 **Selection Details**。切片已清楚可见时保留时间范围；切片太小或未完整显示时自动缩放。不会改动 A/B、CPU 或深度筛选。

The Call Tree tab follows the viewport, or the A/B interval when both markers are set. Choose the active marker’s task, its CPU, or all tasks. Selecting a call’s entry/exit highlights it in the tree; double-click a call or choose **Go to entry** / **Go to return** to navigate without moving the markers.

Select a complete call and choose **Inspect call** to show that invocation on the task timeline and in **Selection Details**. It zooms only if the slice is too small or not fully in view, and leaves A/B and the CPU/depth filters unchanged.

CPU scope matches the CPU at call entry; a return on another CPU can still match. The view scans at most 50,000 rows in the selected interval, plus bounded context on each side, and shows at most 5,000 calls. It flags partial results or incomplete calls instead of inventing a return. Narrow the range for more detail. A scheduling-only trace has no call tree.

已展开对应任务的 FuncGraph 时间轴后，**Selected task** 会复用完整任务索引，可显示早于可见范围进入、但在范围内仍未结束的父调用。平移后若范围内的事件不变，保留调用树的展开状态。 In **Selected task** scope, a ready FuncGraph timeline index can recover enclosing calls that started before the visible range. Panning without changing the included events keeps the tree expanded as before.

CPU 筛选按函数入口所在 CPU 判断，退出可能发生在另一个 CPU。面板最多扫描选区内 50,000 行，并在两边读取有限上下文，最多显示 5,000 个调用；遇到截断或缺失会提示。只采集调度事件的记录不会产生调用树。

维护者可用含嵌套函数调用的记录，以及含 `sched_blocked_reason` 的纯调度记录，复跑调用树和时间轴联动测试（把示例中的文件名换成实际路径）：

```bash
ks="$PWD/build/kernelshark-upstream/current"
cmake -S integrations/kernelshark -B "$ks/plugin" -DFG_KERNELSHARK_SMOKE=ON
cmake --build "$ks/plugin"
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/sched.dat").write_bytes(container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/trace-function-graph.dat" "$PWD/build/sched.dat"
```

可用跨度足够缩放的记录，将第二份记录参数换成 `--event-table-keys`，单独验证点击事件后的键盘操作和搜索框输入。

验证纳秒缩放和窄切片标签（在 12 ns/px 时也可借用空位、靠右时放在左侧、选中后突出显示）：分别用 `container(repeated_child=True, child_duration=6)` 和 `container(repeated_child=True, child_duration=48, child_name='child_with_a_long_kernel_symbol')` 生成记录，把第二份记录参数换成 `--zoom-precision`。用 `container(repeated_child=True, child_duration=6, child_name='child_with_a_long_kernel_symbol', child_spacing=96)` 和 `--cramped-labels` 验证空隙不足时省略长名、不遮盖相邻切片、悬停仍显示全名。

用前述 48 ns 样本和 `--cursor-time` 验证指针读数、标尺两端避让，以及平移、缩放、拖选和重载后的行为。可设置 `QT_SCALE_FACTOR=1.25` 检查高 DPI，或用 `FG_TIMELINE_SCREENSHOT=/path/to/cursor.png` 保存截图。

验证不可再分开的调用：生成 `container(repeated_child=True, tied_child_calls=15)`，使用 `--tied-calls` 验证分页、CPU 筛选和准确的事件跳转。

用上面生成的 `build/sched.dat` 作为第一份记录，第二个参数用 `--wait-details=recorded`，可单独验证等待详情和原始事件跳转。验证缺失原因时，去掉 `blocked_reason=True` 生成样本，再用 `--wait-details=missing`。

验证等待阶段共用像素时不会误跳转：生成 `container(sched=True, sched_only=True, blocked_reason=True)`，使用 `--wait-pixel`。再用 `wake_at_switch_out=True` 生成同时间戳样本，用同一选项验证缩放上限处的阶段菜单。

验证密集 Off-CPU 轨道：生成 `container(sched=True, sched_only=True, dense_wait_pages=12000)` 并使用 `--dense-waits`。样本含 120 万条调度事件，测试验证缩放后的阶段计数、CPU 筛选和选中高亮，并报告 Off-CPU 栅格绘制的 p50 和 p90（不含打开记录、建立索引、更新时间模型或 OpenGL 合成）。

同一个含阻塞原因的调度样本可用 `--inspect-wait` 验证 Events 反查及切出／切入 PID。 Use `--inspect-wait` with that scheduling-only fixture to verify event-to-wait navigation and the switch-out/in PID choices.

验证函数查找时，用 `container(repeated_child=True)` 生成样本并传入 `--find-calls`。
同一份样本可用 `--compact-toolbar` 验证 640 逻辑像素下的任务、CPU、显示选项和查找控件。
同一份样本也可用 `--time-ruler` 验证滚动、缩放和窗口尺寸变化后的标尺对齐。

验证事件表反查时，用 `container(retaddr=True, interleaved_task=True, sched=True, warmup_pages=1)` 生成样本并传入 `--inspect-event`。
同一个样本也可用 `--inspect-tree` 验证从调用树打开切片、自动缩放和保留筛选。 Use `--inspect-tree` with the same fixture to test navigation, selective zoom and filter preservation from the call tree.

验证密集调用的索引、绘制性能和交互。`Indexed stream` 统计从展开任务到轨道可用的时间（不含打开记录）；`Paint` 只统计函数轨道绘制，不含整个窗口合成；`Hover gap` 测量在两个切片行之间判定未命中的时间，不含等待提示出现的延迟：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-calls.dat").write_bytes(container(args=False, dense_pages=14000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-calls.dat" --dense-calls
```

在生成命令中加入 `dense_interleaved=True` 可复测两个任务交错时的索引速度。同一测试还会验证聚合计数只包含所选任务，以及点击切片能打开准确的原始记录。 Add `dense_interleaved=True` to benchmark two interleaved tasks. The same check verifies per-task group counts and exact event selection on a slice click.

用 `--deep-paint` 测量 48 层密集轨道的同视口重绘，以及平移或缩放后的首帧。报告将时间模型更新与绘制、`grabFramebuffer()` 读回分开计时；设 `FG_DEEP_PAINT_NATIVE_ONLY=1` 可在计时样本中跳过 FuncGraph 图层，作为原生轨道对照。测试还验证重复重绘像素一致、滚动后能点击新露出的轨道、按住鼠标滚动时不会误触发缩放。 Use `--deep-paint` to measure repeated redraws and the first frame after a pan or zoom. It reports model update and paint plus framebuffer readback separately. Set `FG_DEEP_PAINT_NATIVE_ONLY=1` to omit the FuncGraph overlay during timed samples only.

可设 `FG_DEEP_PAINT_FRAME=/path/to/frame.png` 导出同一视口的首帧，逐像素比较不同版本的绘制结果。

在同一 48 层样本上改用 `--pointer-hover`，可测量鼠标停在同一事件及横扫原生事件轨道时的事件处理耗时；不含屏幕绘制与呈现。 Use `--pointer-hover` with the same 48-level fixture to measure event handling while hovering on one native event and while sweeping across native events. It does not measure frame presentation.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-deep-paint.dat").write_bytes(container(args=False, dense_pages=14000, dense_depth=48))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-deep-paint.dat" --deep-paint
```

用 `--dense-search` 测量从输入到结果就绪（含输入防抖）、以及从点击 **Next** 到原始事件选中的时间。测试覆盖无匹配、稀疏匹配和密集匹配，并检查当前任务的精确计数、时间顺序和 A/B 标记。 Run `--dense-search` to measure results-ready latency (including typing debounce) and the first jump to a raw event for absent, sparse, and common names.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-search.dat").write_bytes(container(args=False, dense_pages=14000, dense_interleaved=True, dense_sparse=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-search.dat" --dense-search
```

用 `--dense-tree` 验证缩小到大记录末段时，调用树仍能找到跨范围父调用，并测量刷新和返回事件选中的时间。 Use `--dense-tree` to verify enclosing calls and measure range refresh and return selection near the end of a dense trace.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-tree.dat").write_bytes(container(args=False, dense_pages=14000, dense_tree=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-tree.dat" --dense-tree
```

验证深层时间轴时，可用首条事件所属任务有 31 个完整调用层级的记录，并把第二份记录参数换成 `--all-levels=31`。
用 `container(repeated_child=True)` 生成的同类记录可运行 `--stack-reading`，验证窄屏详情中的筛选提示、显式调整筛选后返回深层切片，以及保留调用栈阅读位置和原始事件选中项。

验证详情和事件跳转时，可生成带返回地址、参数和返回值的嵌套调用样本。其中穿插另一个任务的事件，验证索引跳过无关事件后仍能精确配对：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/function-details.dat").write_bytes(container(retaddr=True, dynamic_args=True, interleaved_task=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/function-details.dat" --function-details=recorded
```

The test resizes the viewport just after a slice click and verifies that the original event is still selected. Use `--function-details=preset` with the same fixture to also test switching presets, source highlighting, and retaining the selected call when the layout changes. 测试会在点击切片后立即调整视口高度，验证仍能选中对应原始事件。用同一个样本加 `--function-details=preset` 还可验证切换预设、源码高亮，以及在宽窄布局切换时保留选中调用。

Test task switching, view restoration after cache eviction, and invalidation on reload / 验证任务切换、索引淘汰后恢复查看位置，以及重载时清除状态：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/task-revisit.dat").write_bytes(container(interleaved_task=True, extra_graph_tasks=4, sched=True, blocked_reason=True, gap_wait=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/task-revisit.dat" --task-revisit
```

用同一份记录加 `--task-picker` 可验证任务查找、仅函数事件筛选及鼠标和键盘选择。 Use `--task-picker` with the same fixture to check search, function-event filtering, and mouse and keyboard selection.

用 `container(extra_graph_tasks=50000)` 生成多任务样本，再用 `--large-catalog` 测量列表就绪时间、UI 心跳最长间隔以及任务下拉框打开、筛选和清除搜索的耗时。同时验证选中任务的滚动定位、精确 PID 查找、收起后恢复和重载。 Use `--large-catalog` with the same many-task fixture to measure catalog readiness, the longest UI heartbeat gap, and picker open and filter costs.

For a real recording, use `--task-revisit=PID` with a function-graph task that fits in the cache. It reports the median time to restore the task index and the median time to present the first frame with its lanes. 对真实记录使用 `--task-revisit=PID`，可分别测量缓存恢复和首帧显示的耗时中位数；所选任务的索引需能驻留在缓存中。

`--task-first-switch=PID` 测量第一次切换到指定任务的索引和显示耗时，不含文件打开及首次任务发现。验证稀疏区间之间的等待配对，用 `container(gap_wait=True, sched=True, blocked_reason=True, sched_only=True, sched_scale=1000)` 和 `--wait-details=gapped`；改用 `container(gap_wait=True, sched=True, blocked_reason=True, lost=2)` 和 `--wait-details=gapped-lost`，验证丢失事件打断调用与等待配对。

给上述仅调度样本增加 `sched_noise_pages=13000`，可在前面加入 65 万次无关的调度切换。用 `--task-first-switch=42` 测量切换耗时，用 `--wait-details=gapped` 验证调度缓存满后仍能配对末尾的阻塞和唤醒事件。

Test discovery and rendering beyond the former two-million-row cutoff / 验证能定位并渲染原来 200 万条限制之后的任务：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/function-details-late.dat").write_bytes(container(args=False, warmup_pages=15000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/function-details-late.dat" --late-task
```

## Use an existing KernelShark installation / 使用已有的 KernelShark

This optional plugin targets **KernelShark 2.2.1 / Qt 5.15**. Use the configured source tree that matches the running KernelShark and the directory containing its shared libraries. If you have a fresh checkout of the `kernelshark-v2.2.1` tag, configure it first (`cmake -S "$KS_SRC" -B /path/to/kshark-build`); this generates `src/KsCmakeDef.hpp`. See the KernelShark source tree for its build dependencies. Other versions, including Qt 6 builds, are not tested or supported by this build configuration.

原生调用树依赖仓库版的界面补丁。未应用补丁的 KernelShark 仍可使用下方的浏览器报告入口。插件需要与运行中的 KernelShark 匹配的 **2.2.1 源码和共享库**，以及 Qt 5.15 开发环境。先配置 KernelShark 源码以生成头文件，再从 FuncGraph 根目录构建插件：

```bash
KS_SRC=/path/to/configured/kernel-shark
KS_LIBS=/usr/local/lib64  # adjust if your libraries are installed elsewhere
cmake -S integrations/kernelshark -B build/kernelshark-plugin \
  -DKERNELSHARK_SOURCE="$KS_SRC" -DKERNELSHARK_LIBRARY_DIR="$KS_LIBS"
cmake --build build/kernelshark-plugin
```

## Use / 使用

Install FuncGraph and its [raw decoder dependencies](../../docs/raw-input.md#optional-dependencies), or use `fgreport` from this checkout:

```bash
FUNCGRAPH_FGREPORT="$PWD/fgreport" \
  kernelshark -p "$PWD/build/kernelshark-plugin/plugin-funcgraph.so" -i /path/to/sched.dat
```

Choose **Tools → Analyze with FuncGraph**. Select a trace, then optionally select CPU and task (PID) from dropdowns. To narrow the report further, enter a time range (e.g. `+2ms:+10ms`, relative to the first trace timestamp) or a function-root regex (e.g. `^vfs_read$`). You can name a preset, skip preset selection, or browse for a matching `vmlinux`. Skipping preset selection does not disable configuration defaults.

If a trace has multiple non-empty buffers, choose one under **Trace buffer**. The main buffer is selected by default if it has records; otherwise a named buffer is selected. CPU and task choices follow the selected buffer. Buffers are not merged.

Click **Generate Report** to open the offline HTML report in your browser. Filters apply before report generation; the trace file and KernelShark view are not changed. KernelShark’s current filters and markers are not carried over. The status bar shows the report’s temporary path; copy it elsewhere to keep it. For other options, such as output mode or destination, use `fgreport` directly.

点击 **Tools → Analyze with FuncGraph**，选中要分析的记录，就可以用下拉框选择 CPU 和任务（PID）。还可填写时间范围（如 `+2ms:+10ms`，相对首条时间戳）、函数根正则（如 `^vfs_read$`），指定预设或浏览选择 `vmlinux`。勾选 **Do not select a preset** 只跳过预设选择，不会忽略配置默认值。

如果文件有多个非空缓冲区，用 **Trace buffer** 选择要分析的一个。主缓冲区有记录时默认选主缓冲区，否则会选中一个命名缓冲区。CPU 和任务下拉列表随之更新，不会混合多个缓冲区的数据。

点击 **Generate Report** 后，浏览器会打开离线 HTML 报告。这里的筛选在生成报告前应用；不会继承 KernelShark 当前视图的筛选或标记，也不会修改原始记录。状态栏显示临时报告路径，要长期保留请复制到别处。其他参数（如输出模式和目标路径）仍可直接用 `fgreport`。参见[二进制采集与解码依赖](../../docs/raw-input.cn.md)。

用 `-DFG_KERNELSHARK_SMOKE=ON` 构建的 `report-smoke` 可验证菜单选中的缓冲区和实际 HTML 输出。最后一个必填参数是预期默认缓冲区名（主缓冲区用 `-`）；可再传一个缓冲区名测试手动切换：

```bash
ks="$PWD/build/kernelshark-upstream/current"
xvfb-run -a "$ks/plugin/report-smoke" "$ks/plugin/plugin-funcgraph.so" "$PWD/fgreport" /path/to/trace.dat my-instance
```

# Analyze with FuncGraph from KernelShark / 从 KernelShark 打开 FuncGraph

Open a `trace.dat` in the bundled KernelShark to inspect function calls and jump to source beside its CPU/task plots and event list. Use the separate browser report for wait-chain analysis and portable HTML.

在仓库版 KernelShark 里直接看调用树、跳转源码，和 CPU／任务图、事件列表联动。需要等待链或离线分享时，再生成浏览器报告。两个入口都读同一份 `trace.dat`，不需要转换。

## Start KernelShark / 启动 KernelShark

After the [one-time build](#build-the-bundled-ui--构建仓库自带的界面), run these commands from the FuncGraph checkout in a graphical session:

在图形桌面环境中，[构建一次](#build-the-bundled-ui--构建仓库自带的界面)后，从 FuncGraph 仓库运行：

```bash
./fgreport kernelshark /path/to/trace.dat
./fgreport kernelshark -p my-kernel /path/to/trace.dat
./fgreport kernelshark
./fgreport kernelshark --restore-last-session
./fgreport kernelshark --session /path/to/workspace.json
```

This opens the native UI without generating HTML or requiring `sudo`. With no path, the start page lets you choose a recent recording, open a file (`Ctrl+O`), or restore a session. To open a local recording directly, pass `trace.dat` explicitly. Use `--restore-last-session` to skip the start page and reopen the workspace; if there is no saved session, the start page stays open.

启动不生成 HTML，也不需要 `sudo`。不传文件时进入启动页，可选最近的记录、按 `Ctrl+O` 打开文件，或恢复上次会话。要直接打开当前目录的文件，请显式传入 `trace.dat`。想跳过启动页直接恢复工作区，传 `--restore-last-session`；没有保存过会话时仍可从启动页选文件。

**From any directory:** if `fgreport` is installed on your `PATH`, [register the checkout once](#application-menu--应用菜单), then run `fgreport kernelshark trace.dat` without `./` or `--checkout`. The trace path is relative to your current directory. To use a different build without changing the registration, pass `--checkout /path/to/FuncGraph`. You can also call the checkout's `fgreport` by its absolute path without registering.

**从任意目录启动**：如果 `PATH` 里已有 `fgreport`，[注册一次仓库](#application-menu--应用菜单)后，直接运行 `fgreport kernelshark trace.dat`，无需 `./` 或 `--checkout`。记录的相对路径按当前目录查找。临时切换到另一份构建可传 `--checkout /path/to/FuncGraph`，不会改动注册；也可不注册，直接用仓库中 `fgreport` 的绝对路径启动。

Use **File → Sessions → Export Session** to name a workspace. To reopen it, choose **Open Saved Session…** on the start page or under **File → Sessions**, or pass `--session FILE` at launch. A session refers to the original trace files rather than storing their data.

用 **File → Sessions → Export Session** 保存命名工作区。下次可在启动页或 **File → Sessions** 中点击 **Open Saved Session…** 重新打开，也可以启动时传入 `--session FILE`。会话引用原始记录，不包含记录数据。

### Capture and open / 采集后直接打开

To record locally and inspect immediately, run this from the same checkout as your desktop user:

如果是在本机采集并马上分析，可以用桌面用户从同一仓库运行：

```bash
./fgcapture --raw --open-kernelshark -d 2 -o sched.dat
```

Do not add `sudo` in front. The command checks the KernelShark build and any explicit config path before requesting elevation. If the check fails, fix the reported problem or omit `--open-kernelshark` to record only. Only capture needs elevation, including any command after `--`. On success, KernelShark opens as your desktop user and uses your usual preset. The recording stays on disk; this does not generate HTML.

不要在命令前加 `sudo`。命令会先检查 KernelShark 是否已构建、显式指定的配置文件是否可读。若检查失败，可按提示修复，或去掉 `--open-kernelshark` 只采集。只有采集会提权，包括 `--` 后指定的命令；采集成功后，KernelShark 以桌面用户身份打开，沿用该用户的预设。记录保留在磁盘上，不生成 HTML。

### Application menu / 应用菜单

After installing the [build dependencies](#build-the-bundled-ui--构建仓库自带的界面), run this once from the checkout as your desktop user (no `sudo`). It initializes the pinned KernelShark submodule if needed, builds the UI, then adds it to the application menu.

安装[构建依赖](#build-the-bundled-ui--构建仓库自带的界面)后，用当前桌面用户在仓库运行一次，不需要 `sudo`。命令会按需初始化锁定的 KernelShark 子模块，构建界面，成功后再添加应用菜单入口。

```bash
bash integrations/kernelshark/build.sh build-desktop
```

If you have already built the UI, register or update the menu entry without rebuilding. / 如果已构建界面，可直接注册或更新菜单入口，无需重新编译：

```bash
./fgreport kernelshark --install-desktop
```

- **Reopen a recording:** search for **KernelShark (FuncGraph)** in the application menu. The newest entry in **Recent traces** has keyboard focus. Press `Enter` to open it, use `↑` / `↓` to pick another, or double-click any recording. With no history, **Open Trace File…** has focus; `Ctrl+O` always opens the file chooser. The list shows each recording's directory below its name; hover for the full path.
- **Resume analysis:** on the start page, use **Restore Last Session** or **Open Saved Session…**. On desktops that show app actions, right-click **KernelShark (FuncGraph)** to restore the last session directly.
- **Open a file you already have:** in the file manager, right-click it and choose **Open With → KernelShark (FuncGraph)**. This needs `update-mime-database` and `update-desktop-database` (`shared-mime-info` and `desktop-file-utils` on Debian/Ubuntu); without them the application menu still works.

- **回看记录**：在应用菜单搜索 **KernelShark (FuncGraph)**。启动页默认聚焦 **Recent traces** 的最新记录，按 `Enter` 打开，或用 `↑` / `↓` 选另一条；也可双击。没有历史时焦点在 **Open Trace File…**，也可随时按 `Ctrl+O` 选文件。记录名下方显示目录，悬停可看完整路径。
- **继续分析**：在启动页点击 **Restore Last Session**，或用 **Open Saved Session…** 选择已保存的会话。如果桌面支持应用快捷操作，右键 **KernelShark (FuncGraph)** 可直接恢复上次会话。
- **打开手头的文件**：在文件管理器右键选择 **打开方式 → KernelShark (FuncGraph)**。需要 `update-mime-database` 和 `update-desktop-database`（Debian/Ubuntu 上对应 `shared-mime-info` 和 `desktop-file-utils`）；缺少时仍可从应用菜单启动。

Setup only affects your account. It recognizes trace-cmd recordings by their file signature, not by suffix, and does not change generic `.dat` associations or write default application preferences. It also makes this checkout the default for an installed `fgreport kernelshark`. Add `-p NAME` when registering to pin a preset for the shortcut only. Register again after moving the checkout. Use `fgreport kernelshark --uninstall-desktop` (or the checkout's `./fgreport`) to remove the desktop entries and forget the checkout.

设置只对当前用户生效。识别依据是 trace-cmd 文件头，不是扩展名；不会接管普通 `.dat`，也不会写入默认应用设置。已安装的 `fgreport kernelshark` 也会默认使用这个仓库。注册时加 `-p NAME` 仅为桌面快捷方式固定预设。移动仓库后请重新注册。运行 `fgreport kernelshark --uninstall-desktop`（或仓库的 `./fgreport`）可移除桌面入口并清除仓库注册。

**Restore Last Session** on the start page reopens the recordings with the saved timeline range, A/B markers and Events view. It appears when a saved session is available and does not load anything until you choose it. Closing an empty window leaves the last session intact. You can also use **File → Sessions → Restore Last Session**.

有已保存的会话时，启动页会显示 **Restore Last Session**。点击后恢复上次的记录、时间范围、A/B 标记和 Events 视图，不会自动读取。关闭空窗口不会覆盖上次会话。也可以用 **File → Sessions → Restore Last Session**。

The session also remembers whether CPU tracks were collapsed, the expanded **FuncGraph Timeline** task, its CPU and call depth filters, the inspected call or wait, and the active details tab. **Call Stack** and **Direct Calls** resume on the same page and at the same scroll position. Restoring the inspection does not replace the saved Events selection or change the time range. You can close the window before FuncGraph finishes indexing without losing the saved inspection. Older sessions without FuncGraph state restore only the native workspace.

会话也会记住 CPU 轨道是否已折叠、展开的 **FuncGraph Timeline** 任务、CPU 和调用深度筛选、正在检查的调用或等待，以及当时打开的详情子页。**Call Stack** 和 **Direct Calls** 会回到上次的页码和滚动位置。恢复详情不会改变原来的 Events 选中行或时间范围。即使 FuncGraph 尚未完成索引就关闭窗口，也不会丢失已经保存的详情。没有 FuncGraph 状态的旧会话仍可恢复原生工作区。

Use **File → Open Recent** to reopen a recording without restoring analysis state. It remembers up to eight successfully opened paths. Missing files are removed when selected; **Clear Recent Traces** clears the list without deleting recordings or the saved session.

**File → Open Recent** 只重开记录，不恢复分析状态，最多记住八个成功打开的路径。点到已不存在的文件会移除条目；**Clear Recent Traces** 只清列表，不会删除记录或已保存的会话。

You can also drag one local trace-cmd recording from the file manager onto the start page or the timeline. This opens the recording instead of appending it, and never moves the original file. Use **File → Append Trace File** if you want to keep both recordings in the same workspace.

也可以从文件管理器把一份本地 trace-cmd 记录拖到启动页或时间轴。拖放会打开这份记录，不会追加，也不会移动原文件。想在同一工作区保留两份记录，请用 **File → Append Trace File**。

Opening, appending, and restoring a session read in the background. Fast reads skip the progress dialog; slower ones show an indeterminate indicator while the current workspace is protected from edits.

If a new recording cannot be read or has no events, the current workspace stays open. Appending keeps the current timeline range, Events filters, and original selections even when timestamps coincide across files. **File → Sessions** also saves and restores the exact A/B events and Events reading position, along with the CPU and event-type filters.

After appending, **FuncGraph Timeline** reindexes the selected task and restores its CPU and call depth filters, inspected call or wait, details tab, and **Call Stack** and **Direct Calls** reading positions. If **Events** was in front, it stays there. **Original events** and the links under **Related events** still point to the original recording.

A session references recordings on disk; it does not contain their data. If a referenced file is missing, unreadable, or has a different modification time, KernelShark identifies the file and keeps the current workspace open.

打开、追加和恢复会话都在后台读取。小记录不闪进度框；读取较慢时显示等待指示，并暂时锁定工作区，避免在数据切换时误操作。

打开另一份记录时，先检查文件缓冲区和事件。文件无法打开或不含事件时，保留当前时间窗、A/B 标记和 Events 筛选，不必重新找回分析位置。

追加记录时也保留这些状态和选中的原事件。若多份记录有相同时间戳，A/B 和选中行仍指向原记录中的事件；追加失败不会重建当前视图。

追加后，**FuncGraph Timeline** 重新索引当前任务，恢复其 CPU 和调用深度筛选、正在查看的调用或等待、详情子页，以及 **Call Stack** 和 **Direct Calls** 的阅读位置。如果当时在查看 **Events**，不会切走。**Original events** 和 **Related events** 中的链接仍指向原记录。

通过 **File → Sessions** 保存和恢复会话时，会保留 A/B 所指的原始事件、Events 的选中项和滚动位置，以及 CPU 和事件类型筛选。

会话只保存记录文件的引用，不包含记录数据。恢复时如果文件找不到、不可读，或修改时间已变，KernelShark 会指出受影响的文件，并保留当前工作区。

## Build the bundled UI / 构建仓库自带的界面

KernelShark 2.2.1 is an optional pinned Git submodule. The build copies the pinned sources into `build/` and keeps the compiled UI and plugin there. It does not run `sudo`, install system files, or add Qt to FuncGraph's Python package. KernelShark keeps its upstream licenses in `third_party/kernelshark/LICENSES`.

The plugin defaults to an optimized `Release` build. For debugging, configure the plugin explicitly with `-DCMAKE_BUILD_TYPE=Debug`. 插件默认以 `Release` 构建；需要调试时，可以在配置插件时显式指定 `-DCMAKE_BUILD_TYPE=Debug`。

上游改动和 uftrace 一样独立维护：构建时按 [`patches/kernelshark/series`](../../patches/kernelshark/series) 把补丁应用到源码副本。运行 `bash integrations/kernelshark/build.sh check` 可以只检查补丁，不编译 Qt。参见[补丁维护说明](../../patches/kernelshark/README.md)。

Ubuntu 示例：先安装[原生解码库](../../docs/raw-input.cn.md#可选依赖)，再安装 KernelShark 的桌面构建依赖。若原生库装在私有路径，构建时按解码库的说明设置 `PKG_CONFIG_PATH`，并保留私有库目录供构建后的界面使用。

建议使用 [`third_party/build.sh`](../../third_party/build.sh) 构建的解码库。它修复了部分截断记录打开失败时的崩溃，并避免 **Events → Info** 扫描同一 CPU 的相邻记录时反复回读同一页。已安装的系统库不会被替换。

Build the private decoder with `third_party/build.sh` to make sequential **Info** searches faster without replacing system libraries.

```bash
sudo apt-get install cmake libjson-c-dev freeglut3-dev libxmu-dev libxi-dev qtbase5-dev fonts-freefont-ttf
```

To build and register the application in one step, use [Application menu](#application-menu--应用菜单). To build without adding a desktop entry, use the commands below. / 构建并注册菜单请用[应用菜单](#application-menu--应用菜单)的一步命令；只构建、不修改菜单则运行：

```bash
git submodule update --init third_party/kernelshark
bash integrations/kernelshark/build.sh
```

## Native Timeline / 原生时间轴

Use **Collapse CPUs** in the timeline toolbar or **Plots → Collapse CPUs** to make room for task tracks and the FuncGraph timeline. This hides standalone CPU plots only, not events, and keeps your time window, A/B markers, and chosen CPU plots. **Expand CPUs** restores them. If there are no task plots yet, add one from an event's right-click menu in **Events**.

CPU 轨道太多时，用时间轴工具栏的 **Collapse CPUs**（也可从 **Plots** 菜单进入）给任务和 FuncGraph 腾出空间。它只隐藏独立 CPU 轨道，不过滤事件，也不改变时间窗、A/B 或已选 CPU；点击 **Expand CPUs** 即可恢复。还没加任务轨道时，可从 **Events** 的事件右键菜单添加。

Open a trace-cmd recording in the repository build, then click **FuncGraph** in the timeline toolbar. You can also focus the button with `Tab` and press `Space`. Press it again to collapse the function and wait lanes without closing the recording. To expand a specific task directly, right-click its track or an event on a CPU track and choose **Expand FuncGraph Timeline**. The **Tools → FuncGraph Timeline** menu remains available.

在仓库版打开 trace-cmd 记录后，点击时间轴工具栏的 **FuncGraph**；也可以用 `Tab` 聚焦按钮，再按 `Space`。再次点击可收起函数和等待轨道，不会关闭记录。要直接展开特定任务，可右击任务轨道或 CPU 轨道上的事件，选择 **Expand FuncGraph Timeline**。原有的 **Tools → FuncGraph Timeline** 菜单仍可使用。

If the selected task has no plot, Timeline shows a temporary one. Switching tasks or closing Timeline removes only that preview. To keep a task visible while exploring others, right-click the preview's task label and choose **Keep task plot**. Kept plots behave like manually added plots and are saved in sessions.

如果所选任务还没有轨道，Timeline 会临时显示一条；切换任务或关闭 Timeline 时，只移除这条预览。想在查看其他任务时仍保留它，可右击预览的任务名，选择 **Keep task plot**。保留的轨道与手动添加的轨道一样，会写入会话。

When opening from the toolbar or **Tools**, the timeline starts with the task from the selected function or scheduling event in **Events**, without selecting a slice or fitting its interval. Wake-up and blocked-reason events use the affected task; `sched_switch` prefers the outgoing task. Use **Inspect** instead to jump to the exact interval or choose the incoming task. With no relevant event selected, the timeline follows the active A/B marker if set; otherwise it prefers the earliest task with a recorded function entry followed by a return event. Only complete calls become slices. Use the **Task**, **CPU**, and **Call depth** controls to narrow the lanes; the CPU filter uses the entry CPU for calls and the switch-out CPU for waits.

从工具栏或 **Tools** 打开时，优先沿用 **Events** 选中的函数或调度事件所对应的任务，不自动选中切片或缩放到该区间。唤醒和阻塞原因事件按受影响的任务定位；`sched_switch` 优先用切出任务。要跳到具体区间或选择切入任务，请使用 **Inspect**。未选中相关事件时，优先沿用已设置的活动 A/B 标记；否则选用最早有函数入口、且之后有返回事件的任务。时间轴仍只为完整调用绘制切片。可按 **Task**、**CPU** 和 **Call depth** 筛选，函数按入口 CPU，等待段按切出 CPU。

**Call depth** defaults to **All levels** and shows the number of available call levels for the selected task. Scroll down to see deeper lanes, or choose a smaller number for a compact view. **Call depth** 默认显示全部可用层级，并标出当前任务的层数。向下滚动可看更深的调用，也可主动选择较少层数，让时间轴更紧凑。

Timeline keeps every level scrollable on a viewport-sized OpenGL surface. Switching tasks or changing the depth updates the scrollable content without reallocating the surface. 时间轴的 OpenGL 缓冲区只跟随视口大小。切换任务或调整深度时，滚动范围仍按实际轨道高度更新，不用重建缓冲区。

打开 **Task** 下拉框后，可输入任务名的一部分或精确 PID。勾选 **Function events only** 可暂时隐藏没有函数入口事件的任务；查看纯调度记录时请取消勾选。用鼠标单击结果，或用方向键与 `Enter` 确认；`Esc` 关闭且不切换任务。

Open **Task** to search by a substring of the task name or an exact PID. **Function events only** hides tasks without recorded function entry events; uncheck it for scheduling-only traces. Click a result or use the arrow keys and `Enter`. `Esc` closes the picker without switching tasks.

If multiple streams contain tasks, use **All streams** to narrow the list by recording or buffer. When an exact PID is present in multiple streams, the current task stays highlighted if it still matches; press `Enter` to confirm, or choose the other stream explicitly.

多个流含有任务时，可用 **All streams** 下拉框按记录或缓冲区缩小范围。精确搜索的 PID 在多个流中出现时，若当前任务仍匹配，默认高亮当前任务；可按 `Enter` 确认，或显式选择另一流。

If finding tasks or preparing the selected task takes longer than a moment, a progress banner appears above the timeline controls without covering the tracks. **Cancel** stops preparation and closes the FuncGraph timeline without closing the recording or moving the A/B markers. If the task has no complete calls or off-CPU waits, a notice explains why no lanes were added. You can still use the native tracks or choose another task.

查找任务或准备所选任务耗时较长时，时间轴工具栏上方会显示进度，不遮挡已有轨道。点击 **Cancel** 会停止准备并收起 FuncGraph 时间轴，不会关闭记录或移动 A/B 标记。如果任务没有完整的函数调用或离 CPU 等待，提示会说明为什么没有添加轨道。期间仍可操作原生轨道或切换任务。

**Color** defaults to **Context**, using the HTML Timeline’s light palette for recorded task (blue), SoftIRQ (green), HardIRQ (orange), and NMI (purple) contexts. You can instead color by **Function** or entry **CPU**. An individual call keeps its color when you zoom; gray groups represent multiple calls too close to draw separately.

**Color** 默认按 **Context** 上色，沿用 HTML 时间轴的浅色配色：任务上下文用蓝色，SoftIRQ 用绿色，HardIRQ 用橙色，NMI 用紫色。也可改按函数名（**Function**）或入口 **CPU** 上色。缩放不改变单条调用的颜色；灰块表示当前尺度下无法分开绘制的一组调用。

Gray groups count the calls under the current CPU filter. Hover to see the count. Click to zoom in, or choose a call from the list if zooming cannot split the group. 灰块的计数遵循当前 CPU 筛选。悬停查看计数，单击放大；若再放大也无法拆分，单击会列出组内调用供选择。

时间轴最多放大到每个逻辑像素 1 ns。函数名优先显示在切片内；窄切片可以借用同一轨道的空白显示名称，无需先放大到上限。空位不足时尽量显示名称开头和省略号。标签不会拉宽切片或扩大点击范围。悬停或打开详情可查看全名和耗时。

The timeline zooms to 1 ns per logical pixel. Names go inside slices when they fit. Narrow slices can use nearby space at any scale, with an ellipsis when only a prefix fits. Labels do not widen slices or their hit areas. Hover or open Selection Details to read the full name and duration.

切片标签不显示 `.isra.N`、`.constprop.N`、`.llvm.*` 等已知编译器后缀。悬停、复制函数名和源码解析仍使用记录中的原始符号。

- **单击**函数切片或等待段，同步原始事件与匹配的调用，并更新 **Selection Details**。详情面板已展开时自动切到该标签；已收起时保持收起。**双击**放大该段。展开、缩放和定位都不移动已有的 A/B 标记。
- **Off-CPU** 区分阻塞、抢占或其他可运行等待；有观测到唤醒时，另标出唤醒后到重新上 CPU 的一段。多个阶段挤在同一像素时显示灰块：单击放大，到达上限后可从菜单选择阶段，不会跳到其他阶段的事件。只有记录了匹配的 `sched_blocked_reason` 才显示阻塞位置和 I/O wait；缺失就是未知。纯调度记录仍能看等待段，不需要 `function_graph`。
- 原生轨道宽度按事件时间戳绘制，表示经过时间（可包含等待），不是 CPU 自身耗时。首次发现任务时分批扫描整份记录；之后切换到未缓存的任务，只扫描可能含有相关调用、调度或丢失事件的范围。工具栏显示进度；只绘制完整的调用和等待区间，数据缺失时提示 **partial data**。源码交叉浏览、跨记录对比和分享仍使用 HTML 报告。

Click a function slice or a wait to select the recorded event and matching call and update **Selection Details**. The tab opens if the details panel is already expanded; a collapsed panel stays collapsed. Double-click to zoom. A/B markers stay put. A scheduling-only trace can show off-CPU intervals without function calls; blocked location and I/O wait require matching `sched_blocked_reason` evidence. After discovering tasks across the whole recording, the view skips unrelated ranges when indexing an uncached task. It shows complete intervals only.

Native filters that only change event visibility keep the FuncGraph lanes, inspection, and task filters in place. **Events** keeps manual column widths and any selection that is still visible. The search settings stay in place; press Enter to search the new visible rows. To filter the FuncGraph lanes themselves, use their **CPU** and **Call depth** controls. 原生筛选仅改变事件可见性时，FuncGraph 保留轨道、详情和任务筛选；**Events** 保留手调列宽和仍可见的选中行。搜索条件不变，按 Enter 在新的可见行中重新查找。要筛选 FuncGraph 轨道本身，请使用工具栏的 **CPU** 和 **Call depth**。

**Events** samples column widths when opening a trace so long records can appear sooner. Double-click a column divider to fit that column with a larger sample, or drag it to set the width directly. **Events** 打开记录时抽样估算列宽；若某列太窄，可双击表头分隔线用更多行重新适配，也可直接拖动分隔线。

**Events → All CPUs** lists the CPUs recorded in the trace. Select one to show its events without changing the timeline or A/B. It combines with existing event filters; selecting **All CPUs** again clears only the CPU filter. If the selected event is hidden, its exact original row remains available in the preview. **Events → All CPUs** 下拉框按记录中的 CPU 筛选，不改变时间轴或 A/B。它可以与现有事件筛选叠加，选回 **All CPUs** 只清除 CPU 筛选；被隐藏的选中事件仍可在预览中查看。

Use **All events** beside **All CPUs** to pick a recorded event type, for example `sched/sched_switch`. The two dropdowns combine: **CPU 3** and `sched/sched_switch` show only switches on CPU 3 in the table. Select **All events** to clear the type while retaining the CPU. 在 **All CPUs** 旁边的 **All events** 中可选择记录里的事件类型，例如 `sched/sched_switch`。两个筛选可以同时使用：选择 **CPU 3** 和 `sched/sched_switch` 只显示 CPU 3 上的调度切换；选回 **All events** 保留 CPU 筛选。

Switching back to a recent filter combination can reuse its row mapping. When a compatible result is cached, adding another filter checks only its matching rows. Events rebuilds the mappings when native visibility or the trace rows change. 切回最近用过的筛选组合时可复用行映射；已有可复用结果时，叠加筛选只检查其中的候选行。原生筛选或记录行发生变化后会重新计算。

When no event is selected, changing a filter keeps the top event in view or starts at the next matching event. 没有选中事件时，切换筛选保留表格顶部的阅读位置；若该行被隐藏，则从下一条可见事件开始显示。

**Events** searches only visible rows. You can still navigate the timeline while it searches. Use **Pause** and **Resume** to continue from the same row, or edit the query to stop the current search. Changing filters or reloading the trace also cancels the search. As the window narrows, results move to a separate row. If more room is needed, the CPU and event-type filters move above the search field so the query stays readable. **Events** 只搜索可见行，期间仍可操作时间轴。可用暂停和继续从原处接着查；修改搜索条件、切换筛选或重载记录会停止本次搜索。窗口变窄时，结果控件先换行；再缩窄时，CPU 和事件类型移到查找条件上方，给输入框留出空间。

Turn off **Follow in timeline** to browse by mouse, keyboard, or search without moving the timeline or A/B markers. To locate one event without re-enabling automatic following, right-click it and choose **Show in timeline**. This brings the event into view at the current zoom and keeps both markers. 关闭 **Follow in timeline** 后，用鼠标、键盘或搜索浏览事件都不会移动时间轴或 A/B。需要单次定位时，右击目标事件并选择 **Show in timeline**；仅在需要时平移，不改缩放、A/B 或跟随开关。

Press `Ctrl+C` with the Events table focused to copy the selected event, or right-click any row and choose **Copy event**. The same button is available in a hidden event preview. The clipboard includes the original row number, nanosecond timestamp, stream ID, and display fields, including the full `Info` text. Copying does not change the selection, filters, viewport, or A/B. **Events** 表格聚焦时按 `Ctrl+C` 复制选中事件，也可右击目标行选择 **Copy event**。隐藏事件预览同样提供复制按钮。剪贴板包含原始行号、纳秒时间戳、流 ID 和包括完整 `Info` 在内的显示字段，不改变选择、筛选、视口或 A/B。

If wait phases share a pixel, the gray pixel zooms in on click. At maximum zoom it opens a menu to pick the exact phase and its original event.

等待详情中的 **Call at switch-out** 可跳到该任务切出时仍在执行的最深层完整调用，继续查看调用栈和源码。它表示切出时的调用上下文，不一定是阻塞原因；**Blocked at** 仍单独显示 `sched_blocked_reason`。用详情区左上角的返回箭头 **Back to wait** 恢复原等待阶段、选中的事件、时间轴视口和摘要阅读位置，不移动 A/B，也不修改筛选。没有匹配调用（例如纯调度记录）时不显示该链接。

In wait details, **Call at switch-out** opens the deepest complete call that was still active when the task switched out. This is execution context, not proof of the blocking cause; **Blocked at** reports `sched_blocked_reason` separately. The **Back to wait** arrow restores the original phase, selected event, timeline viewport, and reading position without changing A/B or filters. The link is omitted when no matching call is recorded.

右击单个函数切片或等待段，可显式打开 **Selection Details**（即使详情区已收起），或选择 **Fit this interval** 放大该段。用 **Original events** 直接跳到记录中的入口、返回或调度事件；缺失的事件不会出现在菜单中。函数切片还可复制全名。打开菜单本身不改变选择或 A/B 标记。

Right-click an individual slice to explicitly open **Selection Details**, fit the interval, or jump to a recorded event via **Original events**. Function slices also let you copy the full name. Opening the menu does not select the slice or move A/B markers.

If a short call's name is drawn beside its slice, you can hover over, click, double-click, or right-click the name just as you would the slice. A real slice takes precedence if a selected label overlaps it.

短调用的名称如果显示在切片旁，可直接悬停、单击、双击或右击名称，操作与切片相同。选中标签与其他切片重叠时，优先响应实际切片。

要测量一段区间，右击切片并选择 **Set A/B to this interval**。函数使用入口和返回事件；等待使用所点阶段的端点（切出到唤醒，或唤醒到切入）。没有唤醒事件时，使用切出和切入。即使端点不全在屏幕内，也会设置到原始事件，不改变视口或当前选中事件。之后可用 **Find → Between A/B** 在这段时间内查找。

To measure an interval, right-click its slice and choose **Set A/B to this interval**. Calls use their recorded entry and return events. Waits use the endpoints of the clicked phase: switch-out to wake, or wake to switch-in. Without a wake event, the endpoints are switch-out and switch-in. Off-screen endpoints still work, without moving the viewport or selected event. Use **Find → Between A/B** to search that interval.

If a filter hides the requested original row, **Events** previews the exact row and shows which filters hide it. Click **Show in Events** to clear only the blocking CPU or event-type dropdowns; the button is not shown if a native filter also hides the row. The preview itself never changes filters or A/B. If the row becomes visible again, Events selects it unless you dismissed the preview or chose another row.

原始事件被筛选隐藏时，**Events** 会预览准确的原始行并说明原因。点击 **Show in Events** 只清除挡住该行的 CPU 或事件类型下拉筛选；若还有原生筛选挡住该行，则不显示该按钮。打开预览不会改动筛选或 A/B；行恢复可见后会自动选回，关闭预览或选择其他行则取消这次跳转。

从切片菜单或 **Selection Details** 打开原始事件后，焦点会移到 **Events** 表格。如果跳转前打开的是 **Selection Details**，按 `Alt+←` 或点击 **Back to Selection Details** 可回到原来的详情子页；右击其他切片查看事件也不会替换原有详情。如果目标在屏外，时间轴会平移，点击 **Back to view** 可恢复原来的时间范围和滚动位置，同时保留原始事件。两种返回都不改变 A/B。

Opening an original event from a slice menu or **Selection Details** focuses the **Events** table. If **Selection Details** was open before the jump, `Alt+←` or **Back to Selection Details** returns to the same detail pane, even when you opened an event from a different slice. If the event was off-screen, **Back to view** restores the previous time range and scroll position while keeping the original event selected. Neither action changes A/B.

In the **Events** table, select a supported event and press `Enter` or click **Inspect** to focus its call or wait details. For `sched_switch`, choose the switch-out or switch-in task. While **Back to Events** is available, click it or press `Alt+←` to return to the exact original row (or its preview if filtered out). The shortcut works even after following a **Find** result or focusing the timeline. Returning leaves the search settings, timeline view, and A/B unchanged.

在 **Events** 表格选中支持的事件后，按 `Enter` 或点 **Inspect**，即可查看调用或等待详情。对 `sched_switch`，可选择切出或切入的任务。只要 **Back to Events** 可用，就可以点击它或按 `Alt+←` 返回原来的事件行；如果该行已被筛选隐藏，则显示预览。即使刚从 **Find** 跳到结果，或焦点已移到时间轴，快捷键仍可用。返回时不改变搜索条件、时间轴视图或 A/B。

首次展开任务时分批建立索引。切回任务会恢复该任务的 CPU、深度、时间轴纵向位置、上次检查的函数或等待段，以及当时打开的详情子页。**Call Stack** 也会回到上次的页码和滚动位置，打开时才加载。不会改动水平时间范围、原始事件选中行、A/B 标记或详情面板的开合。调用和等待索引最多缓存三个非当前任务，估算上限 64 MiB；索引被淘汰后返回该任务，查看状态仍会在重新索引后恢复。切换任务时还会复用同一记录中已验证的调度切换 PID，避免重复读取无关切换；缓存满后仍会读取后续事件。重载记录会清空这些状态。

The first visit indexes a task in batches. Returning restores its CPU and depth filters, vertical timeline position, last inspected call or wait, and detail tab. **Call Stack** loads when opened and resumes at the same page and scroll position. The horizontal viewport, event selection, A/B markers, and panel visibility stay unchanged. The cache holds up to three inactive task indexes within an estimated 64 MiB; view state survives index eviction. Reloading the trace clears both.

指针在轨道或标尺上移动时，竖向参考线跟随指针，标尺显示该像素列起点的时间（纳秒精度），不吸附到附近事件。拖选或移出绘图区后隐藏，不改变 A/B 标记。 The pointer guide spans the tracks, and the ruler shows the start time of the pointed-at column in nanosecond precision, without snapping to nearby events or changing A/B.

时间标尺固定在轨道顶部。缩放时按实际显示的秒数和小数位排布刻度，避免标签重叠；平移时，刻度随对应的时间移动。在标尺上用 `W` / `S`，可以鼠标所在时间为中心缩放。 The time ruler stays visible above the scrolling tracks. It fits nonoverlapping ticks to the displayed timestamp precision, keeps ticks aligned to their times during a pan, and can anchor keyboard zoom.

**查找函数**：展开任务后，点工具栏的 **Find** 或按 `Ctrl+F`。在 **All calls** 模式输入部分函数名，或从 **Any duration** 选择最短耗时，即可查找当前任务、入口 CPU 和深度范围内的完整调用，不限于屏幕上的时间范围。点 **Results**（或在输入框按 `↓`）查看匹配；单击或用方向键预览，双击、点 **Open** 或按 `Enter` 跳转。也可用 **Next** / **Previous**（输入框内 `Enter` / `Shift+Enter`）逐条定位。`Esc` 先关闭结果列表，再按一次关闭查找。跳转不移动 A/B 标记。

**Find** (`Ctrl+F`) searches the whole selected task, including events outside the viewport. In **All calls**, enter part of a function name or choose a minimum duration from **Any duration**. The current entry CPU and depth filters apply. Open **Results** (or press `↓` in the search field). Click a row or use the arrow keys to preview it. Double-click a row, click **Open**, or press `Enter` to jump. **Next** / **Previous** or `Enter` / `Shift+Enter` in the field steps through matches. Jumps leave A/B unchanged. `Esc` closes the list first, then the search bar.

查找栏打开时，按 `F3` / `Shift+F3` 可从时间轴或查询框跳到下一条／上一条匹配，焦点留在原处。结果列表、菜单和 Events 保留各自的键盘操作。 With Find open, press `F3` / `Shift+F3` from the timeline or query field to step through matches without moving focus. The results list, menus, and Events keep their own keyboard behavior.

**Find more calls to this function:** right-click a call slice and choose **Find this function**. Find opens with `=FULL_NAME`, a case-sensitive match against the recorded symbol, including any compiler suffix hidden on the slice. Existing filters still apply. The view and selection stay put until you choose a result. To search by part of the name again, remove `=` and edit the query.

**查找同一个函数的其他调用**：右键切片，点 **Find this function**，会打开查找栏并填入 `=完整函数名`。它按记录中的完整符号精确匹配，区分大小写，切片上隐藏的编译器后缀也参与匹配。原有筛选仍然生效，选中结果前不会跳转。想改回模糊查找，可去掉 `=` 再编辑名称。

窄窗口仍可直接选择任务和 CPU。空间不足时，任务框先收窄，为 **Find**、**HTML report** 和 **Back to view** 留出位置；悬停任务框可查看完整名称。**Find** 把查找类型、最短耗时和时间范围移到第二行，给输入框留出空间；结果和前后跳转按钮仍在第一行。调用深度和配色收进 **View** 菜单。拉宽窗口会恢复单行布局，不改变当前筛选或查找。状态文字被省略时，可悬停查看全文。

中等宽度下，指针读数与平移、缩放按钮共用一行。窗口更窄、A/B 差值放不下时，差值优先与指针读数同排，为轨道留出一行空间。指针时间始终可见；事件摘要被省略时，悬停看全文。 At medium widths the pointer readout shares a row with pan and zoom. When the delta no longer fits next to A/B, it shares the pointer row if there is room. The pointer timestamp stays visible; hover over a shortened event summary for the full text.

In narrow windows, the task picker can shrink to keep **Find**, **HTML report**, and **Back to view** within reach. Hover over the picker to read the full task name. **Find** moves the search type, minimum duration, and time range to a second row, leaving room for the query, results, and navigation. Widen the window to return to one row without changing the query, filters, or results.

配色、重调度标记开关，以及函数和等待详情分隔线的位置会在重启后保留。选 **View → Reset display preferences** 恢复默认值，不改变当前任务筛选、内核预设或 A/B。

Slice colors, the reschedule overlay and both detail divider ratios persist across restarts. **View → Reset display preferences** restores their defaults without changing filters, the kernel preset or A/B.

打开 **View → Reschedule samples**，可在切片上定位记录到重调度请求的事件：左上角琥珀色标记是入口，右下角是返回。标记不代表这段时间一直有请求，也不表示任务被切出。灰色调用组需放大后查看单次调用；单独的版本相关 `0x02` 不添加标记。默认关闭，不改变配色或筛选。

**View → Reschedule samples** adds amber marks to calls with an observed reschedule request: upper left for entry, lower right for return. These marks are individual samples, not intervals or switch-outs. Zoom into gray groups for individual calls. The overlay is off by default and does not change filters or slice colors. The version-dependent `0x02` bit does not produce a mark on its own.

要在整段记录中定位，不必先开启标记或反复缩放。打开 **Find**，在下拉框选择 **Resched: any / entry / return**，用 **Results** 或 **Next / Previous** 跳到当前任务、入口 CPU 和调用深度范围内的原始事件。列表中的 CPU 是该事件的 CPU；如果调用期间任务迁移，它可能与筛选所用的入口 CPU 不同。函数名可留空，也可与下拉筛选组合。入口和返回各算一个事件；只匹配已配对调用中明确记录的请求。

To navigate rather than scan visually, choose **Resched: any / entry / return** in **Find**. **Results** or **Next / Previous** takes you to the original events, including those outside the viewport. The name is optional; the current task, entry CPU, and depth filters still apply. The list shows the matched event's CPU, which can differ from the entry CPU if a task migrates. Entry and return count separately, and only complete calls with recorded requests match.

**找长等待**：选择 **Find → Off-CPU: any**，再从 **Duration** 选一个门槛，例如 **≥ 1 ms**。也可限定为 **blocked**（阻塞）、**preempted**（抢占）或 **runnable**（未被标记为抢占的可运行等待）。输入框可选填已记录的阻塞位置。结果显示切出 CPU、状态和从切出到切入的总耗时；选择结果会打开完整等待和精确的切出事件。纯调度 trace 同样可用，不需要函数调用数据。

**Find long waits:** Choose **Find → Off-CPU: any**, then select a minimum such as **≥ 1 ms**. Narrow the search to **blocked**, **preempted**, or **runnable** (not marked as preempted), or enter a recorded blocked location. Results show the switch-out CPU, task state, and full switch-out-to-switch-in duration. Selecting a result opens that interval and the exact switch-out event. No function trace is required.

**Find** starts in **Off-CPU: any** for a task with waits but no calls. Search types that the selected task cannot provide are disabled. Returning to a task that supports your chosen type restores that type; function names and blocked-location queries are kept separately.

任务只有等待、没有完整调用时，**Find** 默认进入 **Off-CPU: any**，不可用的搜索类型会置灰。切回支持所选类型的任务时，会恢复该类型；函数名与阻塞位置的查询文本分别保留。

Choosing a **Find** result opens its details without moving keyboard focus out of **Find**. If a row was selected in the visible **Events** table before the jump, use **Back to Events** or `Alt+←` to return to that row. This is separate from **Back to view**, which restores the timeline position.

选择 **Find** 结果会打开详情，键盘焦点仍留在 **Find**。如果跳转前在可见的 **Events** 表格中选中了事件，可点 **Back to Events** 或按 `Alt+←` 回到原行。想恢复时间轴位置，请用独立的 **Back to view**。

**限定查找时间**：默认 **Whole task**。选 **In view** 保存当前视口范围；平移、缩放或跳转结果都不会改范围，需用旁边的刷新按钮重新取当前视口。选 **Between A/B** 则使用两个标记之间的范围，移动标记会更新结果，A/B 先后不限。边界时间也计入：调用或等待只要与范围相交就会匹配，耗时仍按完整区间；重调度只看入口或返回事件本身的时间。

**Limit the time range:** **Whole task** is the default. **In view** snapshots the viewport; pans, zooms and result jumps do not change the search range. Use the adjacent refresh button to capture the current view again. **Between A/B** follows both markers in either order. Boundaries are inclusive: calls and waits match on overlap and keep their full duration, while reschedule samples match by the entry or return event time.

查找结果、**Inspect**、**Locate**、`F`、双击切片、**Fit this interval** 或打开屏外原始事件改变时间轴的范围或滚动位置后，点击 **Find** 旁的 **Back to view**（窄窗显示左箭头），可回到第一次跳转前的视图。多次跳转共用一个返回点；返回不改变当前事件、详情、筛选或 A/B。关闭 **Find** 后仍可返回；切换任务、关闭 FuncGraph 时间轴或重新加载记录会清除返回点。

After a search result, **Inspect**, **Locate**, `F`, a slice double-click, **Fit this interval**, or opening an off-screen original event changes the time range or scroll position, use **Back to view** next to **Find** (a left arrow in narrow windows). Multiple jumps share the same return point. Going back preserves the selected event, details, filters, and A/B, even after closing **Find**. Switching tasks, closing the FuncGraph Timeline, or reloading the trace clears the return point.

拖动详情分隔线或缩小窗口时，Timeline 会尽量保住原本完整可见的选中轨道，不改变时间范围或 A/B。手动滚离该轨道后，调整布局不会把它拉回来。 When resizing the window or details pane would clip a previously visible selected lane, the timeline scrolls just enough to keep it visible without moving the time range or markers. It does not bring back a lane you have scrolled away from.

在 **Results → Order** 中选择 **Longest first**，可把耗时最长的调用或等待放到列表顶部。排序在后台进行，期间仍可按事件时间浏览或打开结果。耗时相同的结果保持原顺序，**Next** / **Previous** 始终按时间导航。排序结束后仍会高亮刚预览的结果；按 `Ctrl+Home` 可查看排序后的第一条。排序不改变匹配范围或 A/B 标记。

Choose **Results → Order → Longest first** to put the longest calls or waits at the top. While sorting runs in the background, you can still browse and open results in trace order. Ties retain trace order, and **Next** / **Previous** still navigate chronologically. Sorting keeps the previewed result highlighted; press `Ctrl+Home` to preview the first row in the new order. Sorting does not change the matches or A/B markers.

关闭列表或切回 **Trace time** 会停止未完成的排序；匹配结果不变时，可复用已排好的顺序。 Closing the list or switching back to **Trace time** stops unfinished sorting. A completed order is reused as long as the matches stay the same.

按 `Esc` 收起 **Results** 后，再按 `↓` 会回到上次的滚动位置。如果原高亮行仍在屏内，就保留高亮；否则预览第一条可见结果。若已用 **Next** 或 `F3` 跳到其他匹配，列表会定位到新条目。重新打开列表本身不跳转时间轴。

Close **Results** with `Esc`, then press `↓` to resume at the same scroll position. If the previous highlight is off-screen, the first visible row becomes the preview. If you moved to another match with **Next** or `F3`, the list highlights that match instead. Reopening the list does not move the timeline.

窄窗口的 **Results** 优先显示名称、时间和耗时。选中一行后，底部会显示 CPU、调用深度和入口／返回，或等待状态，并给出原始记录符号。可以连续预览多条结果，不必离开列表或移动时间轴。宽窗口会把这些字段分列显示。

In narrow windows, **Results** prioritizes the name, time, and duration. The footer shows the highlighted row's CPU, depth, and entry/return event (or wait state), along with the recorded symbol. You can preview several results without leaving the list or moving the timeline. Wider windows show the metadata in separate columns.

在 **Results** 中右键可复制函数名、阻塞位置（有记录时）、时间或整行。选中一行按 `Ctrl+C` 也可复制整行，字段用制表符分隔；窄窗口隐藏的列和原始符号后缀都会保留。复制不跳转。

Right-click a result to copy its function name, recorded block location, trace time, or full row. The copy shortcut (`Ctrl+C`) copies the selected row as tab-separated fields, including hidden columns and the original symbol suffix. Copying does not navigate.

### Trace Details / 详情面板

The timeline stays full-width. **Events**, **Call Tree**, and **Selection Details** share one resizable panel below it. Use **Hide details** for more tracks; click a tab to reopen the panel. **Tools → FuncGraph Call Tree** also opens the **Call Tree** tab.

时间轴始终保持全宽。底部 **Events**（原始事件）、**Call Tree**（调用树）和 **Selection Details**（选中调用或等待的详情）共用一个可调高度的面板。点 **Hide details** 收起，点标签重新展开。也可以通过 **Tools → FuncGraph Call Tree** 直接进入调用树。

默认给时间轴保留约三分之二的可用高度。拖动横向分隔条调整比例；收起再展开会恢复原高度，若收起期间缩放了窗口则按原比例恢复。 By default the timeline gets about two-thirds of the available height. Drag the divider to change it; reopening details restores the previous height or its share if the window was resized while collapsed.

想多看几行源码或调用栈，可点 **Hide details** 左侧的 **Expand details** 图标，或按 `Ctrl+Shift+D`。它临时给详情区更多高度，保留时间轴、当前时间范围和选中的调用。再按一次恢复原比例；也可直接拖动分隔线设定新比例。 To see more source or stack frames, click **Expand details** beside **Hide details**, or press `Ctrl+Shift+D`. This temporarily enlarges the panel without changing the time window or selection. Use it again to restore the previous split, or drag the divider to set a new one.

详情区较矮时会减少留白，并在宽度足够时把摘要标签和值排在一起，为源码或调用栈留出更多空间。窄窗会把耗时与返回值、CPU 与任务信息分行，不再由摘要撑宽工作区。 When the details pane is short, it reduces padding and places summary labels beside their values if they fit. In narrow windows, timing and return values wrap separately from CPU and task information instead of forcing the workspace wider.

收起详情后仍可选中切片或等待段；重新打开 **Selection Details** 时才加载最后选中的详情。 You can still select slices and waits while the panel is collapsed. **Selection Details** loads only the latest selection when reopened.

切片或等待段滚出视野后，点 **Selection Details → Locate** 可回到对应轨道。只在需要时缩放，并将键盘焦点交还时间轴；保留详情阅读位置、原始事件选中项和 A/B 标记。

如果目标被筛选隐藏，详情会注明被排除的 CPU 或调用深度。**Locate** 不改筛选；需要立即查看时，点 **Show on timeline**，只调整挡住目标的筛选。 Use **Locate** to return to the inspected call or wait without changing filters. If the target is filtered out, **Selection Details** identifies the excluded CPU or depth. **Show on timeline** adjusts only the blocking filters and preserves the current details, event selection, and A/B markers.

从事件表反查时，选中函数入口或返回事件，再点工具区的 **Inspect**；也可在目标行右键选择 **Inspect call in FuncGraph**。它会展开对应任务的时间轴并打开该次调用的详情；切片超出当前视口或太窄时才调整缩放。操作保留原始事件、A/B 标记和筛选。若入口或返回缺失，状态栏会提示没有完整调用。 In **Events**, select a function entry or return and click **Inspect**, or right-click the row and choose **Inspect call in FuncGraph**. It opens the task timeline and details, fitting the slice only if it is off-screen or too narrow. It keeps the exact event, A/B markers and filters. Unpaired events report that no complete call was recorded.

选中函数后，顶部摘要固定显示执行上下文、耗时、返回值、CPU、调用深度和任务／PID。宽窗口中，左栏可查看参数、时间和调用栈；右栏的 **Source** 合并了 **Call Site** 和 **Definition**，优先显示调用位置；调用位置不可用时，自动定位到可用的函数定义。顶部按钮可在两段之间跳转。每处最多显示目标行前后各 12 行。调用位置用记录的返回地址减 1 解析；没有记录返回地址时，**Call Site** 会提示，不用函数定义冒充调用位置。窄窗口将 **Source** 放入全宽标签组。

点击 **Source** 工具栏的文件位置或 **Open on GitHub**，即可在浏览器打开当前的调用行或定义行。也可以直接点击源码片段的行号。链接沿用 FuncGraph HTML 的 `source-browser`、`source-browser-rev` 和 `base-url`，默认指向 GitHub 上的 `torvalds/linux`。建议把 `source-browser-rev` 设为与 `vmlinux` 对应的 tag 或 commit；厂商内核可用 `base-url` 覆盖内置站点，指向对应仓库的 `/blob/<ref>`。没有本地源码时，只要能解析出仓库相对路径和行号，仍可点击 **Open this line online**。

The function name and execution context sit above a summary of elapsed time, selectable raw return value, CPU, depth, and task/PID. The summary stays visible when switching tabs or scrolling. In a wide window, **Arguments** separates parameter names from captured values. Parent, return address, and timing are in **Context & Timing**; recorded frames are in **Call Stack**. **Source** opens the **Call Site** if resolved, or **Definition** if only that location is available, with syntax coloring and full-line highlighting. Click the file location, **Open on GitHub**, or an individual line number to open that line. If the local file is missing but the location is resolved, use **Open this line online**. Links use the same preset options as the HTML report: pin `source-browser-rev` to the traced kernel's tag or commit. A custom `base-url` overrides the built-in browser; for a GitHub fork, point it to the repository's `/blob/<ref>`. Use **Copy** to copy the resolved location. Drag the divider to resize the panes; narrow windows use one full-width tab group. Use **Original events** to reveal the entry or return record without moving A/B.

When the title and actions do not fit side by side, **Preset**, **Locate**, and **Original events** move below the title. Short titles keep the actions inline so more of the details stays visible. 标题和操作按钮并排放不下时，**Preset**、**Locate** 和 **Original events** 移到下一行；短标题仍单行显示，为详情内容保留高度。

When the **Source** column is narrow, the file and line link gets its own row above **Call Site**, **Definition**, **Copy**, and the online link. Widen the column to return to one row. **Source** 分栏较窄时，文件和行号链接单独占一行；拉宽分栏后与操作按钮合并为一行。

切换调用或预设时，参数名继续在后台解析。**Arguments** 和 **Source** 各自在可见时才排版；收起再打开未变化的页面不会重置阅读位置。 Parameter names resolve in the background as you change calls or presets. **Arguments** and **Source** each render when visible; reopening an unchanged page preserves your place.

如果当前预设能确定参数数量，多采集的寄存器槽默认折叠；点击 **Extra slots (not parameters)** 可查看原始值。 When the preset identifies the parameter count, surplus captured slots are collapsed by default; click **Extra slots (not parameters)** to inspect their raw values.

在 **Context & Timing → Scheduling samples** 中，可比较函数入口和返回事件记录的抢占深度、`Need resched` 与 `Preempt resched`。深度是追踪器采样值，可能包含追踪自身的开销；这些值不代表整个调用期间的状态，也不同于 **Off-CPU → Preempted**（调度切出观察）。缺少字段时显示 **Not recorded**，不把未知当成零或未设置。版本相关的 `0x02` 位只显示原始状态，不猜测它是延迟重调度还是旧版 IRQ 标志。

**Context & Timing → Scheduling samples** compares recorded preemption depth and the `Need resched` and `Preempt resched` flags at function entry and return. These are event snapshots, not continuous state or evidence of a scheduler switch-out. The sampled depth can include tracer overhead. Missing fields show **Not recorded**, and the version-dependent `0x02` bit is shown without guessing its meaning.

**Context & Timing** 在打开时才排版。重复选中同一次调用，或切换标签后再回来，不会重置该页的阅读位置。 **Context & Timing** renders on demand. Reselecting the same invocation or switching tabs preserves your place in the pane.

参数值保留十六进制原值；BTF 无法对应的槽位才标为 `argN`，超出已解析形参数量的槽位单列。经过时间来自事件时间戳，与追踪器记录的耗时分别显示。 Argument values are kept in hexadecimal. Unresolved slots use `argN`; slots beyond the resolved parameter count are listed separately. Event elapsed time and tracer-reported duration are shown separately.

在 **Context & Timing** 或 **Call Stack** 中，点有链接的父调用或栈帧可直接查看该次调用，并同步时间轴和原始事件选中项。打开新的调用栈时会定位到选中帧；用标题旁的返回箭头可回到上一条调用原来的标签、页码和滚动位置。CPU 和深度筛选保持不变；若目标切片被隐藏，仍可查看详情，状态栏会提示。未完整记录的帧只显示名称，不提供跳转。

切换宽窄布局时，详情记住上次浏览的窗格，包括源码和等待的 **Related events**，即使焦点已回到时间轴也一样。空间不足时，调用详情使用更短的标签名（如 **Args** 和 **Callees**），让 **Source** 保持可直接点击；悬停可看全名。调用栈只在查看新调用时自动定位；来回切换标签或收起详情，不会打断手动滚动后的阅读位置。

When space is tight, call details shorten labels such as **Args** and **Callees** so **Source** remains directly reachable. Hover for the full names. Resizing preserves the pane you were reading.

Click a linked parent or frame in **Context & Timing** or **Call Stack** to inspect that invocation and select it in the timeline and event list. A new stack scrolls to the selected frame. The back arrow next to the title restores the previous call's tab, page, and scroll position. CPU and depth filters stay unchanged; the status bar indicates when they hide the target slice. Incomplete frames are shown without a link.

**Call Stack** loads up to 64 frames per page, starting at the selected invocation. Use **Older frames** and **Newer frames** to page through the stack, or open the **Frames … of …** menu to jump to the outermost recorded frames or back to the selected frame. Press `Space` when the range button has focus to open its menu. Paging does not change the selected invocation. If recording started inside a call, earlier frames are marked unavailable and only recorded frames are counted.

**Call Stack** 每页最多显示 64 帧，打开时先显示选中的调用。可用 **Older frames** 和 **Newer frames** 逐页浏览，也可打开 **Frames … of …** 菜单，直接跳到最外层已记录帧或返回选中的帧。帧范围按钮获得焦点后，按 `Space` 可打开菜单。翻页不会改变选中的调用。若记录从调用中途开始，会提示更早的帧不可用，且只计入实际记录的帧。

**Direct Calls** lists the selected function's complete immediate child calls in trace order, with elapsed time. Click a child to inspect that exact invocation, or use the back arrow to return to the parent's page and scroll position. Returning to a task also resumes its reading position. Incomplete calls and deeper descendants do not create blank pages. Long scans run in batches and pause while the tab is hidden. The detail links leave A/B and the timeline filters unchanged.

**Direct Calls** 按记录顺序列出已完整记录的直接子调用和经过时间。点函数名查看该次调用，点标题旁的返回箭头回到父调用的页码和滚动位置，不改变 A/B 标记或时间轴筛选。切回任务时也会恢复阅读位置。更深层或不完整的调用不会产生空页；扫描较长时分批进行，隐藏标签页时暂停。

选中等待段后，**Wait summary** 显示总离 CPU 时长、已记录的阻塞位置及 I/O wait。有唤醒记录时，比例条沿用时间轴配色，旁边的按钮显示「切出到唤醒」「唤醒到切入」各自的时长。单击按钮或聚焦后按 `Space` 切换检查阶段，不移动视口、原始事件选中项或 A/B；要定位所选阶段，再用 **Locate** 或 `F`。**Related events** 按事件、时间和 CPU 分列，点击事件名可跳到原始记录。宽屏可拖动分隔线调整两栏，窄屏切换全宽标签。缺失的事件标为未记录，不推测原因或阶段。

For an off-CPU interval, **Wait summary** shows elapsed time, recorded blocked location, and I/O-wait status. An observed wake-up adds a proportional bar and duration buttons for both phases. Click a button or press `Space` while it has focus to inspect that phase without moving the viewport, selected raw event, or A/B. Use **Locate** or `F` to bring the chosen phase into view. **Related events** aligns event names, timestamps, and CPUs; click a recorded event to open it in **Events**. Drag the divider to resize both panes in wide windows. Narrow windows use full-width tabs.

阶段按钮在详情标题区，窄窗下查看 **Related events** 时也能直接切换。切换保留当前标签和阅读位置，只更新事件高亮，不移动原始 **Events** 选中行。 The phase buttons stay in the details header, including when **Related events** is open in a narrow window. Switching phases keeps your tab and reading position, and moves the highlight without selecting a new row in **Events**.

在 **Events** 中选中阻塞原因、唤醒或 `sched_switch` 事件，再点 **Inspect**，也可用右键菜单的 **Inspect wait in FuncGraph**。唤醒事件定位被唤醒的任务；`sched_switch` 可选择切出或切入的 PID。必要时调整时间范围以显示对应阶段，而非只跳到事件时间。反查保留点中的原始事件和 A/B 标记；没有完整配对时会提示。 In **Events**, select a blocked-reason, wake-up, or `sched_switch` event and click **Inspect**, or use **Inspect wait in FuncGraph** in the context menu. Wake-up follows the target task, not the waker. For `sched_switch`, choose the outgoing or incoming PID. The view fits the relevant phase if needed, keeps the selected event and A/B markers, and reports when there is no complete recorded interval.

### Kernel preset / 内核预设

Use the same kernel build as the recording. Create a preset with `fgreport init`, then use it at launch or choose **Preset** in **Selection Details** when inspecting a function:

```bash
./fgreport init my-kernel --vmlinux /path/to/vmlinux --kernel-src /path/to/linux
./fgreport kernelshark --preset my-kernel /path/to/trace.dat
```

The picker updates source locations (function and recorded return site), the BTF prototype, and available argument names for the selected slice without changing the trace selection, viewport, or A/B markers. Lookup runs in the background; captured values remain available if metadata cannot be resolved. Native lookup uses `vmlinux`, BTF and source settings, not HTML-specific filters or render options. **Analyze with FuncGraph** starts with the same preset choice and lets you override it.

请为记录选择同一次内核构建对应的 `vmlinux`。可以在启动时选择，也可以在 **Selection Details** 查看函数时通过 **Preset** 切换；当前切片的调用位置、函数定义、BTF 原型和可用的参数名会后台更新，不改动选中事件、视口或 A/B 标记。元数据无法解析时，仍可查看原始字段。HTML 专用的过滤和显示选项不会应用到原生视图。打开 **Analyze with FuncGraph** 时会带入当前选择，也可为该次导出单独修改。

返回最近查看过的调用时，已解析的源码和原型可直接显示，不必等待另一项查询完成。修改配置或重新打开 trace 会清空界面中的预览缓存。 Recently resolved previews can reopen without waiting for another lookup. Changing the config or opening a trace invalidates the GUI preview cache.

连续查看同一预设的多个函数时，会复用符号索引和 `addr2line` 进程。解析器空闲后会自动退出以释放调试信息占用的内存；已解析的预览仍可直接显示。切换预设或修改配置会重新初始化。 Consecutive lookups reuse a symbol index and `addr2line` process for the active preset. The process exits when idle to free debug-data memory; cached previews remain available. Changing the preset or config starts a new session.

**Configured default** follows `FG_PRESET` or the `[fgreport]` default. **No preset** (or `run.sh --no-preset`) skips the named preset but still uses `[default]`. To use a different config file, pass `run.sh --config FILE`. **Configured default** 遵循 `FG_PRESET` 或 `[fgreport]` 默认值；**No preset**（或 `run.sh --no-preset`）只跳过命名预设，仍读取 `[default]`。如需指定其他配置文件，使用 `run.sh --config FILE`。

Restoring a session also restores its Timeline preset choice, including **Configured default** and **No preset**. If the named preset is missing from the current config, KernelShark falls back to **Configured default** and shows a notice. Explicit launch flags `--preset NAME` and `--no-preset` take precedence over the session; older sessions without a saved choice leave the current preset unchanged.

恢复会话时也会恢复 Timeline 的预设选择，包括 **Configured default** 和 **No preset**。如果当前配置中已没有原先选中的命名预设，会回退到 **Configured default** 并提示。启动时显式传入的 `--preset NAME` 和 `--no-preset` 优先于会话；未保存预设的旧会话不改变当前选择。

### Timeline Shortcuts / 时间轴快捷键

The shortcuts work in the graph and after selecting a row in **Events**, even with no expanded FuncGraph track. In **Events**, the arrow keys and `Home` still navigate the event list (use `A`/`D` and `0` for the timeline). Search fields and menus keep their normal keyboard behavior.

聚焦主图或点选 **Events** 中的一行后都能用快捷键，不必再点回时间轴。在事件表中方向键和 `Home` 保留表格导航功能，可用 `A`/`D` 平移时间轴、`0` 回到全图。搜索框和菜单不受影响。

| Keys | Action / 用途 |
| --- | --- |
| `W` / `+` / `=` · `S` / `-` | Zoom at the pointer, or at the center if it is outside the plot · 以鼠标指向的时间点放大／缩小；鼠标不在绘图区时用视口中心。 |
| `A` / `←` · `D` / `→` | Pan left / right · 向左 / 右平移；可长按。 |
| `F` | Fit the inspected FuncGraph slice or wait phase and reveal its lane; otherwise fit A–B · 聚焦当前检查的切片或等待阶段并滚动到对应轨道；没有活动选区时放大 A–B 区间。 |
| `F3` / `Shift+F3` | With Find open, step to the next / previous match from the timeline or query field · 查找栏打开时，从时间轴或查询框跳到下一条 / 上一条匹配。 |
| `0` / `Home` | Fit the entire trace · 显示全图。 |
| `Enter` | In the Events table, inspect the selected call or wait · 在 Events 表格中查看选中事件的调用或等待详情。 |
| `Alt+←` | In Events or Selection Details, use the visible **Back to …** action · 在 Events 或 Selection Details 中触发当前可见的返回按钮。 |
| `?` | Show **Help → Timeline Shortcuts** · 查看快捷键。 |

平移、缩放和回到全图都不会移动 A/B 标记。原有的 `Ctrl+A`、`Ctrl+B` 仍用于切换活动标记。

宽窗中，缩放、平移和 A/B 标记共用一行；窄窗分行显示，仍保留 **Marker A**、**Marker B** 的完整时间戳和差值。Events 的 **Follow in timeline** 和 **Inspect** 也可以独立换行，查找进度和结果不被挤掉。 Narrow windows wrap the A/B controls without hiding the timestamps or delta. Events can move **Follow in timeline** and **Inspect** to their own row without hiding search progress or results.

从详情跳到同一次调用的入口、返回，或同一等待阶段的原始事件后，可直接在 **Events** 里按 `F`，无需切回时间轴。选择无关事件后，`F` 恢复为聚焦 A–B；如果活动切片被筛选隐藏，则提示原因，不改变视口。 From the related original event in **Events**, `F` still fits the inspected call or phase without stealing table focus. An unrelated event restores A–B fit.

阅读 **Selection Details** 正文（包括调用栈、源码和等待详情）时，可以直接用 `W` / `S` 缩放、`A` / `D` 平移、`0` 回到全图。按 `F` 聚焦详情当前显示的调用或等待阶段，即使 **Events** 当前选中的是其他行。焦点和阅读位置留在详情；方向键、`Home` 与翻页键仍用于阅读。 In **Selection Details** text panes, `W` / `S`, `A` / `D`, and `0` still control the timeline. `F` fits the call or wait phase shown in the pane, even if Events has a different row selected. Focus and reading position stay in the pane, and arrows, `Home`, and page keys still navigate the text.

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

窄窗口优先给函数名留空间：**Go to** 合并入口和返回跳转，**Inspect call** 仍可直接点击。悬停任意调用行可看完整函数名、入口时间、CPU 和原始行号。 On narrow windows, **Go to** combines the two event jumps and **Inspect call** remains one click away. Hover a call row for its full function name, entry time, CPU, and original row number.

CPU scope matches the CPU at call entry; a return on another CPU can still match. The view scans at most 50,000 rows in the selected interval, plus bounded context on each side, and shows at most 5,000 calls. It flags partial results or incomplete calls instead of inventing a return. Narrow the range for more detail. A scheduling-only trace has no call tree.

已展开对应任务的 FuncGraph 时间轴后，**Selected task** 会复用完整任务索引，可显示早于可见范围进入、但在范围内仍未结束的父调用。 In **Selected task** scope, a ready FuncGraph timeline index can recover enclosing calls that started before the visible range.

平移或缩放后，只要原调用还在新范围内，就保留展开状态、选中调用和顶部可见行；主动选择原始事件或切换活动标记时，调用树仍会定位对应调用。仅在 **Events** 隐藏原始行的筛选不会重建调用树。 After panning or zooming, the tree keeps surviving branches, selection, and top visible row. Selecting a raw event or changing the active marker still brings its call into view. Filters that only hide rows in **Events** do not rebuild the tree.

显示 **Building call tree…** 时仍可操作时间轴和切换范围。范围变更后只显示新结果，不会把上一次未完成的调用树填回来。 While **Building call tree…** is shown, you can still navigate the timeline or change scope. The tree shows only the completed result for the current range.

CPU 筛选按函数入口所在 CPU 判断，退出可能发生在另一个 CPU。面板最多扫描选区内 50,000 行，并在两边读取有限上下文，最多显示 5,000 个调用；遇到截断或缺失会提示。只采集调度事件的记录不会产生调用树。

维护者可用含嵌套函数调用的记录，以及含 `sched_blocked_reason` 的纯调度记录，复跑调用树和时间轴联动测试（把示例中的文件名换成实际路径）：

```bash
ks="$PWD/build/kernelshark-upstream/current"
cmake -S integrations/kernelshark -B "$ks/plugin" -DFG_KERNELSHARK_SMOKE=ON
cmake --build "$ks/plugin"
"$ks/plugin/model-smoke"
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/sched.dat").write_bytes(container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/trace-function-graph.dat" "$PWD/build/sched.dat"
```

`model-smoke` checks that events at the first and last timestamps stay visible, including after panning. It also checks counts for tied timestamps, empty windows, and events outside the visible range. `model-smoke` 验证窗口起止时刻的事件在平移后仍正确归桶，并检查同时间戳事件、空窗口和范围外事件的计数。

将最后一个参数换成 `--recent-traces`，可用同一份有效记录验证启动页、键盘打开、跨进程历史记录、失效路径和清空历史。还会关闭一个空窗口，再从启动页恢复上次会话，检查 Events 筛选、选中行和 A/B 标记。

对下文的 Direct Calls 样本运行 `--funcgraph-session`，或对上面的纯调度样本运行 `--funcgraph-wait-session`，验证跨进程恢复 CPU 折叠、任务轨道、筛选和详情时不改变 Events 选中行、A/B 或时间范围。测试还会在 FuncGraph 完成索引前关闭窗口，再次启动并检查详情。函数样本同时覆盖预设恢复、缺失预设回退、启动选项优先级和 HTML 报告继承。

`--funcgraph-append` 和 `--funcgraph-wait-append` 使用相同的样本追加相同时间戳的第二条流，检查详情链接是否仍指向原流中的调用入口或唤醒事件。

`--append-discovery` 分别测量追加读完后任务列表和原轨道恢复的耗时，不计入文件读取时间。使用 `container(args=False, dense_pages=15000, dense_interleaved=True)` 生成样本，验证同一 PID 在不同流中仍是独立的任务。

`--session-projection` 将同一份记录作为三个流打开，验证会话恢复时保留 CPU、任务和组合轨道，以及 Events 筛选、选中行、A/B 和时间范围。测试会输出恢复耗时，并检查不会逐流重建时间轴或先构建未筛选的 Events 列表。

小记录可用 `--trace-loading` 验证打开、追加、会话恢复、失败保护并输出耗时；百万行以上的记录可用 `--slow-trace-loading` 检查读取时 GUI 定时器仍能运行。

用 `container(args=False, dense_pages=160, dense_cpus=128)` 生成多 CPU 样本，运行 `--cpu-merge=128` 检查同时间戳事件仍按 CPU 编号排列，并测量打开耗时。改用 `dense_pages=2560, dense_cpu_step=16` 和 `--cpu-merge=8`，可覆盖仅少数 CPU 有事件的同等规模记录。

同一份小记录也可用于 `--trace-drop`，验证从启动页拖入、替换当前记录，以及拖入无效文件不影响工作区。

用 `container(repeated_child=True)` 生成未压缩的 v6 样本，搭配仓库构建的 `libtracecmd` 运行 `--trace-loading-truncated`。测试会截短一份拷贝，验证失败的追加保留原记录；打开截断记录也会保留筛选、选中行、A/B 和时间窗。另存 `container(empty_top=True)` 为样本文件名加 `.empty.dat`，可同时验证空记录；另存 `container(instance='fg-test', empty_top=True)` 为样本文件名加 `.named.dat`，可验证事件只在命名缓冲区中的记录仍能正常打开。

用 `container(tied_child_calls=35, nested_tied_child=True, args=False)` 生成样本，并将第二份记录参数换成 `--direct-calls`，验证同时间戳子调用的分页、精确跳转和返回。
给同一样本加 `incomplete_child_gap=9000` 并用 `--direct-calls=sparse`，验证稀疏子调用跨批次分页、隐藏时暂停和重载时清理。

用 `container(tied_child_calls=68, nested_tied_child=True, incomplete_child_gap=9000, args=False, extra_graph_tasks=1)` 和 `--funcgraph-callees-session` / `--funcgraph-callees-append`，验证切换任务、恢复会话或追加记录后仍回到同一页和滚动位置，且链接仍指向原始调用。 Use these modes with this fixture to verify that paging, scroll, and exact call links survive task switches, session reopen, and trace append.

同一样本用 `--host-filters` 验证原生筛选保留 FuncGraph 状态、可见的选中行和手调列宽，搜索结果随可见行刷新；实际重载则重建索引。

同一样本用 `--filtered-original-event` 验证通过 **Original events** 预览被筛选的返回事件，可返回原详情；也检查窄窗下 A/B 操作换行而不遮挡详情页签，以及取消筛选、关闭预览和重载时的行为。

同一样本用 `--event-copy` 验证筛选后双击 `Info` 读取的是正确事件，快捷键复制选中行，右键复制所指行。`--filtered-original-event` 也验证可复制隐藏行。

可用跨度足够缩放的记录，将第二份记录参数换成 `--event-table-keys`，单独验证点击事件后的键盘操作和搜索框输入。

用 `container(repeated_child=True, child_duration=48, child_spacing=20000)` 和 `--event-follow` 验证键盘选行遵守跟随开关、搜索序号同步、单次定位不动 A/B，以及跟随已在视口内的事件不重置时间模型。

验证纳秒缩放和窄切片标签（在 12 ns/px 时也可借用空位、靠右时放在左侧、选中后突出显示）：分别用 `container(repeated_child=True, child_duration=6)` 和 `container(repeated_child=True, child_duration=48, child_name='child_with_a_long_kernel_symbol')` 生成记录，把第二份记录参数换成 `--zoom-precision`。用 `container(repeated_child=True, child_duration=6, child_name='child_with_a_long_kernel_symbol', child_spacing=96)` 和 `--cramped-labels` 验证空隙不足时省略长名、不遮盖相邻切片、悬停仍显示全名。

用 `container(repeated_child=True, child_duration=48, child_name='child_with_a_long_kernel_symbol.isra.3.constprop.2.llvm.deadbeef.cold')` 和 `--clone-label` 验证切片省略编译器后缀，但悬停和复制保留原始符号。

用前述 48 ns 样本和 `--cursor-time` 验证指针读数、标尺两端避让，以及平移、缩放、拖选和重载后的行为。可设置 `QT_SCALE_FACTOR=1.25` 检查高 DPI，或用 `FG_TIMELINE_SCREENSHOT=/path/to/cursor.png` 保存截图。

验证不可再分开的调用：生成 `container(repeated_child=True, tied_child_calls=15)`，使用 `--tied-calls` 验证分页、CPU 筛选和准确的事件跳转。

用上面生成的 `build/sched.dat` 作为第一份记录，第二个参数用 `--wait-details=recorded`，可单独验证等待详情和原始事件跳转。验证缺失原因时，去掉 `blocked_reason=True` 生成样本，再用 `--wait-details=missing`。

验证等待阶段共用像素时不会误跳转：生成 `container(sched=True, sched_only=True, blocked_reason=True)`，使用 `--wait-pixel`。再用 `wake_at_switch_out=True` 生成同时间戳样本，用同一选项验证缩放上限处的阶段菜单。

验证密集 Off-CPU 轨道：生成 `container(sched=True, sched_only=True, dense_wait_pages=12000)` 并使用 `--dense-waits`。样本含 120 万条调度事件，测试验证缩放后的阶段计数、CPU 筛选和选中高亮。它分别报告任务展开至首帧的耗时、UI 定时器回调的最长间隔、原生轨道准备耗时和 Off-CPU 栅格绘制耗时。 `--dense-waits` verifies phase counts, CPU filtering and selection. It reports first-frame latency, the longest UI timer gap, native track preparation, and separate Off-CPU raster timings.

用 `container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000, wait_search=True)` 和 `--native-scheduling`，验证原生唤醒和抢占区间在追加、重载后仍指向原记录中的准确端点。 Use `--native-scheduling` with this fixture to verify exact native wakeup and runnable intervals after append and reload.

`"$ks/plugin/calltree-smoke" --native-intervals` 不需要图形界面，可检查原生调度叠层在稀疏和密集像素下的区间端点是否一致，包括时间相同的事件和可见窗口的右边界。 Run this check without a display to verify native scheduling intervals retain the exact events at tied timestamps and the viewport's right edge without rescanning dense pixels.

用 `--measure-task-expansion=PID` 可以对其他追踪测量首次展开和 UI 最长停顿，并检查首帧绘制前已滚动到任务轨道；任务需来自第一条记录且有完整调用或等待区间。 `--measure-task-expansion=PID` measures the cold first frame and longest UI timer gap and checks that scrolling reaches the task lanes before painting. Pick a task from the first stream with complete calls or waits.

设置 `FG_TEST_EXPANSION_FRAME=/path/to/lanes.png` 可保存可见的任务轨道，便于对照不同 DPI 或渲染器的像素。 Set this variable to capture the visible task lanes when comparing scale factors or renderers.

同一密集样本用 `--dense-event-filters` 测量原生筛选，用 `--dense-local-event-filters` 测量 Events 的 CPU、类型及叠加筛选。本地测试分开报告打开记录的用时、首次应用筛选的用时和重复切换的 p50；筛选计时包含 Qt 视图刷新，并检查原始行、阅读位置、时间轴和 A/B。

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-local-filters.dat").write_bytes(container(sched=True, sched_only=True, dense_wait_pages=12000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-local-filters.dat" --dense-local-event-filters
```

可加 `dense_wait_cpus=32` 并设 `dense_wait_pages=1600`，复测 256 万行的重复切换。宽范围结果使用带分块索引的位图，稀疏结果使用行号列表。两者共用最多六组、合计 16 MiB 的缓存；超限结果照常显示但不进入缓存。用 `dense_wait_pages=6000` 可验证 960 万行下的宽范围筛选、准确的双向行映射和滚动定位。`--dense-event-search` 也会验证类型筛选后的顺序搜索。

用 `container(repeated_child=True)` 和 `--event-cpu-filter` 验证窄窗下通过鼠标切换 CPU、与原生事件筛选叠加、搜索只覆盖可见行，以及重载后恢复 **All CPUs**。

用 `--event-type-filter` 打开上述样本，同时将 `container(retaddr=True)` 的结果保存到样本文件名加 `.other.dat`。测试会追加第二份记录，验证同名事件跨记录合并、同编号的不同类型不串筛，以及预览明确提示筛选原因、只清除挡住目标行的本地筛选。调整时钟偏移或恢复含原生筛选的会话后，还会检查下拉项仍包含已记录的类型、表格仅显示通过筛选的行。

同一对样本可用 `--native-filter-visibility` 验证原生筛选在不同记录和显示范围下更新正确的可见位，并复用可见性未变化的 CPU 和记录的索引。

用 `--dense-native-cpu-filters` 测量真正需要重建轨道索引的筛选（隐藏一颗 CPU、跨 CPU 隐藏一个任务、清除筛选），并在计时之外对照逐 CPU 扫描得到的完整区间。

同一份 32 CPU 样本可用 `--cpu-track-collapse` 验证布局开关不会触发筛选，以及窄窗口中的滚动锚点、A/B 和轨道命中。

用 `--timeline-interaction` 分开测量从 Events 按下 `W` / `S`、切换窗口宽度和改变窗口高度的首帧耗时，不混入搜索或截图。测试确认每次窗口调整只重建一次绘制缓冲区，单改高度不重建时间分桶；也验证滚动后的轨道命中以及选中事件、键盘焦点和 A/B。默认使用启动时显示的 CPU 轨道；设 `FG_TIMELINE_INTERACTION_ALL_CPUS=1` 可显示样本的全部 CPU，设 `FG_TIMELINE_INTERACTION_FRAME=/path/to/frame` 可导出顶部和底部的可见区域。

Use `--timeline-interaction` to measure keyboard zoom, width changes and height changes separately from search. It checks that each window resize changes the plot surface once, and height changes do not rebuild the time bins.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-native-32cpu.dat").write_bytes(container(sched=True, sched_only=True, dense_wait_pages=750, dense_wait_cpus=32))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-native-32cpu.dat" --dense-native-cpu-filters
```

用 `--dense-event-search` 在同一样本的 **Info** 列搜索，验证搜索期间 UI 仍能处理事件、暂停后继续不会漏匹配、结果首尾可以循环跳转，以及修改筛选后不会出现旧结果。

用 `--compact-event-search` 验证 Events 搜索栏随宽度换行；在 520 逻辑像素下检查操作和结果分行显示、输入焦点与选中文字不丢失，以及暂停后拉宽窗口不丢进度。可设置 `FG_EVENT_SEARCH_SCREENSHOT=/path/to/events.png` 保存窄窗口截图。

同一个含阻塞原因的调度样本可用 `--inspect-wait` 验证 Events 反查及切出／切入 PID。 Use `--inspect-wait` with that scheduling-only fixture to verify event-to-wait navigation and the switch-out/in PID choices.

用 `container(sched=True, blocked_reason=True, child_duration=99, switch_out_before_return=True)` 生成混合样本，运行 `--inspect-wait-call=child` 验证切出时的调用链接和返回路径。改用 `switch_out_before_return=False` 和 `--inspect-wait-call=root`，验证同一时间戳下，先返回的子调用不会被选中。

同一混合样本可用 `--display-preferences` 完成跨进程测试：拖动两个分隔线、重启验证设置、在窄窗重置，再次重启检查默认值。测试使用独立的配置目录。

验证函数查找时，用 `container(repeated_child=True)` 生成样本并传入 `--find-calls`，覆盖视口快照、范围边界、多次跳转后返回、展开详情后目标轨道仍完整可见，以及关闭查找后仍能恢复时间范围与纵向位置。

使用 `container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000, wait_search=True)` 和 `--find-waits` 验证状态、耗时阈值、排序、跨范围等待及原始事件跳转。使用 `container(sched=True, sched_only=True, dense_wait_pages=12000, wait_search=True)` 和 `--find-waits=dense` 验证多 CPU 筛选、大结果集排序，以及两种排序下关闭并重新打开结果列表时的滚动恢复。
验证按原始事件顺序查找重调度采样时，用 `container(repeated_child=True, entry_flags=0x04, exit_flags=0x20)` 和 `--find-reschedule`。只带 `0x02` 或缺少字段的样本可用 `--find-reschedule=missing` 验证无结果。
在密集查找样本中追加 `entry_flags=0x04, exit_flags=0x20`，用 `--dense-search=reschedule` 检查大记录上的计数和入口／返回跳转。
用 `container(repeated_child=True)` 和 `--compact-toolbar` 验证任务、CPU、显示选项、返回按钮和查找控件在 640 及 500 逻辑像素下可用。可设 `QT_FONT_DPI=144` 检查放大字体，若窗口受原生布局约束则测试其可用的最小宽度。同一样本可用 `--time-ruler` 验证滚动、缩放和窗口尺寸变化后的标尺对齐。

验证事件表反查时，用 `container(retaddr=True, interleaved_task=True, sched=True, warmup_pages=1)` 生成样本并传入 `--inspect-event`。检查窄窗工具区的 **Inspect**、筛选后的原始行映射、右键菜单，以及返回后保留查找和视口、重载后清除返回入口。可设置 `QT_SCALE_FACTOR=1.25` 复测。
同一个样本也可用 `--inspect-tree` 验证窄窗布局和精确跳转，以及从调用树打开切片、自动缩放和保留筛选。设置 `FG_CALL_TREE_SCREENSHOT` 可保存窄窗截图。 Use `--inspect-tree` with the same fixture to test compact layout, exact event jumps, selective zoom and filter preservation. Set `FG_CALL_TREE_SCREENSHOT` to save the narrow layout.

用 `container(retaddr=True, child_name='child_with_a_long_kernel_symbol_and_suffix')` 和 `--selection-header` 验证窄窗口长标题下的按钮换行、焦点保留与短标题恢复单行。设置 `FG_SELECTION_HEADER_SCREENSHOT` 可保存窄窗截图。

验证密集调用的索引、绘制性能和交互。`Indexed stream` 统计从展开任务到轨道可用的时间（不含打开记录）；`Paint` 只统计函数轨道绘制，不含整个窗口合成；`Hover gap` 测量在两个切片行之间判定未命中的时间，不含等待提示出现的延迟：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-calls.dat").write_bytes(container(args=False, dense_pages=14000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-calls.dat" --dense-calls
```

在生成命令中加入 `dense_interleaved=True` 可复测两个任务交错时的索引速度。同一测试还会验证聚合计数只包含所选任务，以及点击切片能打开准确的原始记录。 Add `dense_interleaved=True` to benchmark two interleaved tasks. The same check verifies per-task group counts and exact event selection on a slice click.

使用 `QT_SCALE_FACTOR=1.25`、`1.5` 或 `2` 重跑 `--dense-calls`，可验证聚合切片的选中描边贴齐边缘，内部仍保留灰色。用 Xvfb 测试时可将虚拟屏幕调大到 `3200x2000x24`。 Rerun `--dense-calls` with `QT_SCALE_FACTOR=1.25`, `1.5`, or `2` to check that selection outlines stay aligned without recoloring the group. Use a larger Xvfb screen such as `3200x2000x24` for these scales.

用 `--deep-paint` 测量 48 层密集轨道的同视口重绘，以及平移、缩放和逐像素纵向滚动后的首帧。报告将模型或视口更新与绘制、`grabFramebuffer()` 读回分开计时；设 `FG_DEEP_PAINT_NATIVE_ONLY=1` 可在计时样本中跳过 FuncGraph 图层，作为原生轨道对照。测试比较短距离滚动与从底部返回同一位置的画面，并验证新露出的轨道能命中、滚动会取消未完成的点击。 Use `--deep-paint` to measure repeated redraws and the first frame after a pan, zoom, or one-pixel vertical scroll. It reports model or viewport updates separately from paint and framebuffer readback. Set `FG_DEEP_PAINT_NATIVE_ONLY=1` to omit the FuncGraph overlay during timed samples only. The test compares the same position reached by a short scroll and by returning from the bottom, checks hit targets on newly visible lanes, and verifies that scrolling cancels unfinished clicks.

`pan` 在两个时间窗口之间往返；`pan-forward` 连续推进 15 步，测量首次绘制不同时间窗口的开销。`scroll-tracks` 每步向下滚动一条轨道加一个逻辑像素，测量跨缓存边界的开销。测试还比较连续滚动与直接跳回同一位置的画面。 `pan` alternates between two time windows; `pan-forward` measures first-frame cost for 15 distinct windows. `scroll-tracks` advances by one lane plus one logical pixel per step to exercise cache boundaries. The test also compares continuous scrolling with jumping directly to the same position.

`Deep frame scroll split` 另外报告前 4 步的最大耗时和后 11 步的 p50/p90，便于区分初次遇到不同像素对齐位置时的绘制成本与持续滚动开销。比较结果时保持视口尺寸和缩放比例一致。 The scroll split reports the maximum for the first four steps and p50/p90 for the remaining eleven. Compare runs at the same viewport size and scale to distinguish initial raster work from sustained scrolling.

在 48 层样本中加入 `dense_interleaved=True`，用 `--peer-event-paint` 测量固定时间窗内切换无关任务事件的首帧。测试验证 Events 仍选中准确的行、相关调用的高亮能正常出现和清除、A/B 不变。 Add `dense_interleaved=True` to the 48-level fixture and run `--peer-event-paint` to measure switching between unrelated events at a fixed time range. The test checks exact Events selection, call highlighting, and unchanged A/B markers.

可设 `FG_DEEP_PAINT_FRAME=/path/to/frame.png` 导出同一视口的首帧，逐像素比较不同版本的绘制结果。

在同一 48 层样本上改用 `--pointer-hover`，可测量鼠标停在同一事件及横扫原生事件轨道时的事件处理耗时；不含屏幕绘制与呈现。 Use `--pointer-hover` with the same 48-level fixture to measure event handling while hovering on one native event and while sweeping across native events. It does not measure frame presentation.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-deep-paint.dat").write_bytes(container(args=False, dense_pages=14000, dense_depth=48))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-deep-paint.dat" --deep-paint
```

可用 `FG_DEEP_PAINT_FRAME=/path/to/frame.png` 保存平移、缩放及滚动等对照帧，包括切换选中函数前后的同位置画面。纵向滚动会复用缓存覆盖的轨道；非整数缩放下，不同的设备像素对齐方式分别生成画面，但共用切片分组和点击区域。验证 1.5× 时，可设置 `QT_SCALE_FACTOR=1.5` 并将 Xvfb 屏幕改为 `2400x1500x24`，保持逻辑视口大小不变。 Set `FG_DEEP_PAINT_FRAME=/path/to/frame.png` to save pan, zoom, and scroll frames, including the same scroll positions before and after selecting a different call. Vertical scrolling reuses cached lanes. At fractional scale, each device-pixel alignment gets its own frame but shares the slice grouping and hit targets. To test at 1.5×, set `QT_SCALE_FACTOR=1.5` and use a `2400x1500x24` Xvfb screen to keep the logical viewport size unchanged.

用 `--dense-search` 测量从输入到结果就绪（含防抖）、稀疏结果上细化关键词，以及从点击 **Next** 到原始事件选中的时间。测试检查缩短或替换关键词后能找回匹配项，并验证精确计数、时间顺序和 A/B 标记。 Run `--dense-search` to measure results-ready latency (including typing debounce), refining a sparse query, and the first jump to a raw event. It verifies that shortening or replacing the query restores matches, without changing trace order or A/B.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-search.dat").write_bytes(container(args=False, dense_pages=14000, dense_interleaved=True, dense_sparse=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-search.dat" --dense-search
```

用 `--dense-tree` 验证大记录末段的父调用、返回事件定位、跨范围的阅读位置和原生筛选，并测量宽范围的重建及切换范围后的取消行为。 Use `--dense-tree` to verify enclosing calls, exact return selection, reading position across overlapping ranges and native filters, and responsive, cancellable wide rebuilds.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-tree.dat").write_bytes(container(args=False, dense_pages=14000, dense_tree=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-tree.dat" --dense-tree
```

验证深层时间轴时，可用首条事件所属任务有 31 个完整调用层级的记录，并把第二份记录参数换成 `--all-levels=31`。
用 `container(repeated_child=True)` 生成的同类记录可运行 `--stack-reading`，验证窄屏筛选提示、显式调整筛选后返回深层切片，以及在调用栈中用键盘操作时间轴时保留阅读位置、焦点和原始事件选中项。

用 `container(stack_frames=1024, args=False)` 和 `--deep-stack-pages` 验证深栈按需加载、鼠标和键盘跳转、精确恢复及重载清理，并测量在 **Arguments** 页反查相邻深层调用的耗时。
同一份 1024 帧样本用 `--funcgraph-stack-session` 和 `--funcgraph-stack-append` 验证重新打开会话或追加记录时保留调用栈页码和滚动位置。 Use these modes with the 1024-frame fixture to verify page and scroll restoration on session reopen or trace append.
用 `container(stack_frames=1057, stack_base_depth=17, args=False)` 和 `--deep-stack-pages=partial` 验证缺失早期祖先仍有正确的帧数、最后一页与返回位置。
同一样本用 `--tall-timeline` 验证超高画布仍只分配视口大小的帧缓冲区、各层切片与底部原生轨道精确命中，以及标尺和 A/B 不受滚动影响。设置 `QT_SCALE_FACTOR=1.25` 可复测高 DPI；设置 `FG_TALL_TIMELINE_FRAME` 可保存各位置的帧缓冲区截图。

用 `container(stack_frames=1024, args=False, extra_graph_tasks=4)` 和 `--deep-stack-revisit` 验证切换任务、折叠详情和索引淘汰后的恢复。 Use `--deep-stack-revisit` with this fixture to verify page and scroll restoration after task switches, while details are collapsed, and after index eviction.

验证详情和事件跳转时，可生成带返回地址、参数和返回值的嵌套调用样本。其中穿插另一个任务的事件，验证索引跳过无关事件后仍能精确配对：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/function-details.dat").write_bytes(container(retaddr=True, dynamic_args=True, interleaved_task=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/function-details.dat" --function-details=recorded
```

The test resizes the viewport just after a slice click and verifies that the original event is still selected. Use `--function-details=preset` with the same fixture to also test switching presets, source highlighting, and retaining the selected call when the layout changes. 测试会在点击切片后立即调整视口高度，验证仍能选中对应原始事件。用同一个样本加 `--function-details=preset` 还可验证切换预设、源码高亮，以及在宽窄布局切换时保留选中调用。

验证抢占与重调度采样，包括字段缺失时的显示 / Verify recorded and missing scheduling samples:

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-scheduling.dat").write_bytes(container(retaddr=True, dynamic_args=True, entry_flags=4, exit_flags=34, entry_preempt=0xa3, exit_preempt=0x40)); Path("build/ks-no-scheduling.dat").write_bytes(container(args=False, retval=False, scheduling_fields=False))'
for mode in scheduling no-scheduling; do
  xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
    "$PWD/build/ks-$mode.dat" "--function-details=$mode"
done
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-scheduling.dat" --reschedule-markers=recorded
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-no-scheduling.dat" --reschedule-markers=unmarked
```

Test task switching, view restoration after cache eviction, and invalidation on reload / 验证任务切换、索引淘汰后恢复查看位置，以及重载时清除状态：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/task-revisit.dat").write_bytes(container(interleaved_task=True, extra_graph_tasks=4, sched=True, blocked_reason=True, gap_wait=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/task-revisit.dat" --task-revisit
```

用同一份记录加 `--task-picker` 可验证任务查找、仅函数事件筛选及鼠标和键盘选择。 Use `--task-picker` with the same fixture to check search, function-event filtering, and mouse and keyboard selection.

同一份记录用 `--plugin-reload` 验证重载会在释放旧记录前重置两条流的处理插件，并保留各流的启用状态。 Use `--plugin-reload` with the same fixture to check that reloading resets both streams' processing plugins before releasing the old rows and preserves which plugins are enabled.

用 `--task-preview` 验证同一份记录切换任务时只显示一条预览、同高度的缓存轨道及时重绘、右键可保留轨道，且不会移动时间窗和 A/B。 Use `--task-preview` with the same fixture to check that switching tasks uses a single temporary plot, same-height cached plots repaint, and the menu can keep a plot without moving the time range or markers.

同一份记录用 `--task-picker-streams` 验证追加记录后按流筛选、同 PID 的准确选择和重载清理。 Use `--task-picker-streams` with the same fixture to verify stream labels, exact selection of duplicate PIDs, and filter reset on reload.

Use `container(args=False, warmup_pages=1, extra_graph_tasks=1, sched=True, blocked_reason=True, sched_scale=1000)` with `--initial-timeline-task` to verify the initial task and that opening from Tools preserves the Events selection, time window, and markers. 用该混合样本和选项验证 Tools 打开时的任务选择，以及 Events 选中行、时间窗和 A/B 标记保持不变。

Verify timeline feedback with the dense-call fixture and an empty-task fixture / 用密集调用和空任务样本验证时间轴反馈：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-empty-task.dat").write_bytes(container(args=False, warmup_pages=1))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-calls.dat" --timeline-notice=progress
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/ks-empty-task.dat" --timeline-notice=empty
```

用 `container(extra_graph_tasks=50000)` 生成多任务样本，再用 `--large-catalog` 测量列表就绪时间、UI 心跳最长间隔以及任务下拉框打开、筛选和清除搜索的耗时。同时验证选中任务的滚动定位、精确 PID 查找、收起后恢复和重载。 Use `--large-catalog` with the same many-task fixture to measure catalog readiness, the longest UI heartbeat gap, and picker open and filter costs.

Set `FG_TEST_CATALOG_NOTIFICATIONS=1` with `--large-catalog` to identify slow Qt events during the initial open. `--event-column-resize` checks that resizing the window preserves manual event column widths and selection while adapting the `Info` column. `--large-catalog` 可加 `FG_TEST_CATALOG_NOTIFICATIONS=1` 定位首次打开时耗时的 Qt 事件；`--event-column-resize` 验证窗口缩放保留手调列宽和精确选中行，只调整 `Info` 列。

百万行以上的样本可用 `--event-column-fit` 检查初始列宽测量预算，以及双击分隔线是否继续使用完整的手动适配预算。

Use `--task-revisit=PID,PEER` to measure repeated switches between two tasks whose indexes fit in the cache. Omitting `PEER` uses another task in the stream. The test reports separate medians for index restoration and the first displayed frame. To test two sparse tasks after a long scheduling prefix, add `sched_noise_pages=22500` to the task-revisit fixture above and run `--task-revisit=42,7`.

用 `--task-revisit=PID,PEER` 测量在两个可缓存任务之间反复切换的耗时，分别报告索引恢复和首帧显示的中位数。省略 `PEER` 时使用同一流中的另一个任务。可在上面的任务切换样本中加 `sched_noise_pages=22500`，然后用 `--task-revisit=42,7` 测试大量调度事件后的两个稀疏任务。

`--dense-calls` reports the time from task expansion to the first presented frame containing the FuncGraph overlay, and the longest UI timer gap in that interval. Compare multiple runs of the same recording and display setup. `--dense-calls` 会报告从展开任务到首次呈现 FuncGraph 时间轴的耗时，以及这段时间内 UI 定时器回调的最长间隔；对比时请保持记录和显示设置一致，并重复多次。

`--task-first-switch=PID` 测量第一次切换到指定任务的索引和显示耗时，不含文件打开及首次任务发现。验证稀疏区间之间的等待配对，用 `container(gap_wait=True, sched=True, blocked_reason=True, sched_only=True, sched_scale=1000)` 和 `--wait-details=gapped`；改用 `container(gap_wait=True, sched=True, blocked_reason=True, lost=2)` 和 `--wait-details=gapped-lost`，验证丢失事件打断调用与等待配对。

给上述仅调度样本增加 `sched_noise_pages=13000`，可在前面加入 65 万次无关的调度切换。切换任务时按流复用已解码的连续前缀，并从目标任务首次切出的位置开始处理调度事件；函数事件和丢失标记仍会扫描。切换路由共限 8 MiB，首次切出索引共限 8192 个任务；未确认的区间仍会扫描。

用 `--task-first-switch=42` 测量切换耗时；再用 `--wait-details=gapped` 确认末尾的阻塞和唤醒事件仍精确配对。将 `sched_noise_pages` 增至 `22500`（112.5 万次切换）复测，覆盖缓存装不下的尾部。加上 `sched_noise_lost=2` 并用 `--wait-details=gapped-prefix-loss` 验证：即使跳过已确认无关的调度切换，丢失标记仍会触发 **partial data**。

Add `sched_noise_pages=13000` to benchmark skipping the verified switch prefix, or `22500` to exceed the routing cache. `--task-first-switch=42` times the new task index; `--wait-details=gapped` verifies the exact wait endpoints after the noise. Add `sched_noise_lost=2` and use `--wait-details=gapped-prefix-loss` to check that loss is still reported when the prefix is skipped.

Test discovery and rendering beyond the former two-million-row cutoff / 验证能定位并渲染原来 200 万条限制之后的任务：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/function-details-late.dat").write_bytes(container(args=False, warmup_pages=15000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/function-details-late.dat" --late-task
```

`--late-task` reports separate timings for catalog publication and the target task's lane layout, excluding trace-file loading. `--late-task` 分别报告任务目录就绪和目标任务轨道布局就绪的时间，不含打开文件的时间。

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

Already inspecting a task in **FuncGraph Timeline**? Click **HTML report…** in its toolbar. The dialog preselects the trace file, buffer, task and preset. The report opens on the current time viewport by default; use **Between markers A/B** when both markers are set, or **Fit report** for an overview. It retains slice coloring and, for the same task and buffer, the display CPU and last visible recorded call depth. Calls use the entry CPU and waits use the switch-out CPU, even across migrations. In **Timeline → Tools**, choose **All CPUs** or **All levels** to bring back hidden slices. The depth limit compacts call lanes without hiding waits. Neither setting discards data; **Export CPU** and **Time filter** do.

已在 **FuncGraph Timeline** 查看任务时，点击工具栏的 **HTML report…**，无需重新选择记录、缓冲区、任务和预设。HTML 默认打开到当前可见时间范围，也可选 **Between markers A/B** 或 **Fit report**。切片配色会沿用；保留同一任务和缓冲区时，也会沿用显示 CPU 和原生视图里最深的可见记录层级。调用按入口 CPU、等待按切出 CPU 判断，即使结束时已迁核。在 **Timeline → Tools** 中选择 **All CPUs** 或 **All levels** 可恢复对应的隐藏切片。限制深度会压缩调用轨道，但不会隐藏等待段。这两个显示设置不裁剪数据；**Export CPU** 和 **Time filter** 才会裁剪。

When a function call is selected, **Open with selected call** opens its details in the HTML report without changing the initial time range. Uncheck it for an unselected overview. It is disabled when switching to another task or trace buffer. If a report filter removes the call, the viewer reports that it is absent instead of selecting a different call with the same name.

选中函数调用后，**Open with selected call** 会在 HTML 中直接打开同一次调用的详情，不改变初始时间范围。想从未选中的概览开始，可取消勾选。切换到其他任务或缓冲区时，该选项不可用；调用被报告过滤掉时，页面会提示缺失，不会误选同名调用。

选中等待后，**Open with selected wait phase** 在 HTML 中打开同一段等待的详情，并标出选中的区间：切出至唤醒、唤醒至重新运行，或没有唤醒记录时的整段等待。迁核不影响定位。切换任务或缓冲区时禁用此选项；导出过滤条件移除必要事件时不会还原成另一段等待。按任务导出时，属于该等待的唤醒记录可以保留，即使唤醒者是另一个任务；导出的 CPU 和时间范围仍适用。

**Open with selected wait phase** opens the same wait in HTML and outlines the selected interval: switch-out to wakeup, wakeup to resume, or the whole wait when no wakeup was recorded. This works across CPU migrations and does not change the opening zoom. The option is disabled for other tasks or buffers. Task-scoped exports keep the selected wakeup as context even if another task issued it; export CPU and time limits still apply.

如果 **Export CPU** 可能裁掉选中等待的记录，对话框会列出涉及的 CPU。点击 **Use All CPUs** 只清除导出 CPU 限制，不改打开报告时的显示 CPU。如果选中的调用或等待没有导出，报告页顶部会说明如何重试；即使没有 Timeline、只剩窗口化 Text，提示也仍然可见。

If **Export CPU** may omit a record needed for the selected wait, the dialog names the CPUs involved. **Use All CPUs** clears only the export restriction and keeps the opening display CPU. If a selected call or wait is not included, the report shows recovery guidance at the top, even if only Windowed Text remains.

Under **Report contents**, choose **Timeline only (smaller)** when you want to inspect or share calls and scheduling without the per-line Text tab. It keeps the same Timeline data and opening view, but skips resolved source snippets unless configured with `keep-source`. The default **Timeline + Text** keeps both views.

只需查看或分享调用与调度时，在 **Report contents** 选择 **Timeline only (smaller)**。它保留相同的时间轴数据和初始范围，不生成逐行 Text，也不会预先解析源码片段（配置了 `keep-source` 时除外）。默认 **Timeline + Text** 仍保留两个视图。

**Timeline + Text** automatically compresses the embedded Text and sources when at least 75,000 Text rows remain after filtering. All rows remain searchable. Set `windowed-compression = none` in your preset if the browser that opens the report does not support `DecompressionStream`.

**Timeline + Text** 在筛选后仍有至少 75,000 行时，默认压缩内嵌 Text 和源码，不会删除可搜索的行。打开报告的浏览器不支持 `DecompressionStream` 时，可在预设中设 `windowed-compression = none`。

Install FuncGraph and its [raw decoder dependencies](../../docs/raw-input.md#optional-dependencies), or use `fgreport` from this checkout:

```bash
FUNCGRAPH_FGREPORT="$PWD/fgreport" \
  kernelshark -p "$PWD/build/kernelshark-plugin/plugin-funcgraph.so" -i /path/to/sched.dat
```

Choose **Tools → Analyze with FuncGraph**. Select a trace, then optionally select a CPU and task from the dropdowns. Hover over the trace picker to see its full path. If you know the task's PID, enter it in **Find PID…** to select it directly. Clearing the field restores **All tasks**; a PID that is not in the selected buffer blocks report generation until corrected or cleared. Expand **Advanced options** to enter a time filter (e.g. `+2ms:+10ms`, relative to the first trace timestamp), a function-root regex (e.g. `^vfs_read$`), or a matching `vmlinux`. Collapsing the options leaves those overrides in effect.

The **Preset** dropdown lists the presets known to `fgreport` and shows the name of the configured default. **No preset** skips the named preset but still applies `[default]` configuration. Picking a different preset for an HTML report does not change the native Timeline selection.

If a trace has multiple non-empty buffers, choose one under **Trace buffer**. The main buffer is selected by default if it has records; otherwise a named buffer is selected. CPU and task choices follow the selected buffer. Buffers are not merged.

Under **Output**, leave **Temporary preview** for a quick look, or choose **Save as…** to keep the offline HTML at a location you select. Click **Generate Report** to build it in the background. Longer jobs show the current stage and a **Cancel** button in the status bar; you can keep using the Timeline. KernelShark opens the finished report in your browser and shows its path. Cancelling or failing to generate a report leaves any existing destination file unchanged. Report filters do not modify the trace or KernelShark view. The **Tools** entry does not carry over the current filters or markers.

点击 **Tools → Analyze with FuncGraph**，选中记录后可用下拉框选择 CPU 和任务。将鼠标停在文件选择框上可看完整路径。已知 PID 时可在 **Find PID…** 直接输入，无需滚动列表。清空输入框会恢复 **All tasks**；当前缓冲区中没有该 PID 时，需更正或清空才能生成报告。展开 **Advanced options** 可填写时间过滤（如 `+2ms:+10ms`，相对首条时间戳）、函数根正则（如 `^vfs_read$`）或选择 `vmlinux`；折叠后这些设置仍生效。

**Preset** 下拉框列出 `fgreport` 已配置的预设，并显示默认预设的名称。选择 **No preset** 只跳过命名预设，仍应用 `[default]` 配置。为 HTML 报告改选预设不会改变原生 Timeline 的预设。

如果文件有多个非空缓冲区，用 **Trace buffer** 选择要分析的一个。主缓冲区有记录时默认选主缓冲区，否则会选中一个命名缓冲区。CPU 和任务下拉列表随之更新，不会混合多个缓冲区的数据。

只想快速查看，可保留 **Output** 的默认值 **Temporary preview**；需要长期保留时，点 **Save as…** 选择离线 HTML 的保存位置。点击 **Generate Report** 后在后台生成，不影响操作 Timeline。耗时较长时，状态栏会显示处理阶段和 **Cancel**。生成成功后，KernelShark 会在浏览器打开报告并在状态栏显示路径；取消或生成失败不会改动目标位置已有的文件。报告筛选不修改原始记录或 KernelShark 视图，**Tools** 入口不继承当前视图的筛选或 A/B 标记。参见[二进制采集与解码依赖](../../docs/raw-input.cn.md)。

用 `-DFG_KERNELSHARK_SMOKE=ON` 构建的 `report-smoke` 可验证菜单选中的缓冲区和实际 HTML 输出。最后一个必填参数是预期默认缓冲区名（主缓冲区用 `-`）；可再传一个缓冲区名测试手动切换：

```bash
ks="$PWD/build/kernelshark-upstream/current"
xvfb-run -a "$ks/plugin/report-smoke" "$ks/plugin/plugin-funcgraph.so" "$PWD/fgreport" /path/to/trace.dat my-instance
```

Set `FG_TEST_REPORT_TIMELINE_ONLY=1` to exercise the smaller report and verify that the browser opens directly on Timeline. 加 `FG_TEST_REPORT_TIMELINE_ONLY=1` 可验证仅生成时间轴的模式及打开时的默认视图。

Set `FG_TEST_REPORT_SAVE=new` to verify that the report opens from the chosen location. Use `replace`, `decline`, `clear`, `late`, or `trace` to test replacement, returning to a temporary preview, a destination created during generation, or protection of the open trace. Combine `replace` with `FG_TEST_REPORT_JOB=cancel` or `fail` to check that the original file survives. 用 `FG_TEST_REPORT_SAVE=new` 可验证另存后的打开路径；切换相应模式可验证覆盖确认、取消、失败和原始记录保护。

大任务列表可用 `container(extra_graph_tasks=50000)` 测试：在上述命令前设置 `FG_TEST_REPORT_PID=49000`，缓冲区参数用 `-`。测试会记录对话框和列表的打开时间，滚动并点击该 PID，再核对报告参数与 HTML 输出。再加 `FG_TEST_REPORT_PID_INPUT=1` 可验证直接输入、清空和无效 PID 的行为。

For the large-task fixture, set `FG_TEST_REPORT_PID=49000` and pass `-` for the main buffer. The test times dialog and picker opening, scrolls to the PID, clicks it, and checks the report arguments and HTML output. Also set `FG_TEST_REPORT_PID_INPUT=1` to exercise exact input, clearing and invalid PIDs.

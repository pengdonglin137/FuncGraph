# Analyze with FuncGraph from KernelShark / 从 KernelShark 打开 FuncGraph

Open a `trace.dat` in the bundled KernelShark to inspect function calls beside its CPU/task plots and event list. Use the separate browser report for wait-chain analysis, source links, and portable HTML.

在仓库版 KernelShark 里直接看调用树，和 CPU／任务图、事件列表联动。需要等待链、源码链接或离线分享时，再生成浏览器报告。两个入口都读同一份 `trace.dat`，不需要转换。

## Build the bundled UI / 构建仓库自带的界面

KernelShark 2.2.1 is an optional pinned Git submodule. The build copies the pinned sources into `build/` and keeps the compiled UI and plugin there. It does not run `sudo`, install system files, or add Qt to FuncGraph's Python package. KernelShark keeps its upstream licenses in `third_party/kernelshark/LICENSES`.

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

**Color** defaults to **Context**, using the HTML Timeline’s light palette for recorded task (blue), SoftIRQ (green), HardIRQ (orange), and NMI (purple) contexts. You can instead color by **Function** or entry **CPU**. An individual call keeps its color when you zoom; gray groups represent multiple calls too close to draw separately.

**Color** 默认按 **Context** 上色，沿用 HTML 时间轴的浅色配色：任务上下文用蓝色，SoftIRQ 用绿色，HardIRQ 用橙色，NMI 用紫色。也可改按函数名（**Function**）或入口 **CPU** 上色。缩放不改变单条调用的颜色；灰块表示当前尺度下无法分开绘制的一组调用。

- **单击**函数切片，同步选中原始事件与调用树，并更新 **Function Details**。详情面板已展开时自动切到该标签；已收起时保持收起。单击等待段只同步事件与匹配的调用，不切换标签。**双击**放大该段。灰色密集调用单击只放大，不会跳到任意一个调用。展开、缩放和定位都不移动已有的 A/B 标记。
- **Off-CPU** 区分阻塞、抢占或其他可运行等待；有观测到唤醒时，另标出唤醒后到重新上 CPU 的一段。只有记录了匹配的 `sched_blocked_reason` 才显示阻塞位置和 I/O wait；缺失就是未知。纯调度记录仍能看等待段，不需要 `function_graph`。
- 原生轨道宽度按事件时间戳绘制，表示经过时间（可包含等待），不是 CPU 自身耗时。只绘制完整调用和完整等待区间，每个任务索引最多读取前 200 万条事件；截断或数据缺失时提示 **partial data**。源码交叉浏览、跨记录对比和分享仍使用 HTML 报告。

Click a function slice to select the recorded event and matching call and update **Function Details**. The tab opens if the details panel is already expanded; a collapsed panel stays collapsed. Clicking a wait selects its event without switching tabs. Double-click to zoom; gray dense-call groups zoom in on click. A/B markers stay put. A scheduling-only trace can show off-CPU intervals without function calls; blocked location and I/O wait require matching `sched_blocked_reason` evidence. The view shows complete intervals only and indexes up to the first 2 million event rows.

### Trace Details / 详情面板

The timeline stays full-width. **Events**, **Call Tree**, and **Function Details** share one resizable panel below it. Use **Hide details** for more tracks; click a tab to reopen the panel. **Tools → FuncGraph Call Tree** also opens the **Call Tree** tab.

时间轴始终保持全宽。底部 **Events**（原始事件）、**Call Tree**（调用树）和 **Function Details**（选中调用的详情）共用一个可调高度的面板。点 **Hide details** 收起，点标签重新展开。也可以通过 **Tools → FuncGraph Call Tree** 直接进入调用树。

**Function Details** separates elapsed time between trace events from the tracer’s recorded duration. It shows the task, entry and return CPUs, recorded call stack, return address, and raw arguments/return value when present. Use **Go to entry event** or **Go to return event** to inspect the original records in **Events**.

**Function Details** 区分事件时间戳之差和追踪器记录的耗时，显示任务、入口和返回 CPU、调用栈、返回地址、原始参数与返回值。未采到的字段标为 **Not recorded**；参数和返回值保留十六进制原值，不推断类型。用 **Go to entry event** 或 **Go to return event** 跳到 **Events** 中对应的原始记录。

### Kernel preset / 内核预设

Use the same kernel build as the recording. Create a preset with `fgreport init`, then use it at launch or change it under **Function Details → Preset**:

```bash
./fgreport init my-kernel --vmlinux /path/to/vmlinux --kernel-src /path/to/linux
bash integrations/kernelshark/run.sh --preset my-kernel /path/to/trace.dat
```

The picker updates source locations (function and recorded return site), the BTF prototype, and available argument names for the selected slice without changing the trace selection, viewport, or A/B markers. Lookup runs in the background; captured values remain available if metadata cannot be resolved. Native lookup uses `vmlinux`, BTF and source settings, not HTML-specific filters or render options. **Analyze with FuncGraph** starts with the same preset choice and lets you override it.

请为记录选择同一次内核构建对应的 `vmlinux`。可以按上面的示例启动，也可以在 **Function Details → Preset** 切换；当前切片的函数源码位置、返回地址源码位置、BTF 原型和可用的参数名会后台更新，不改动选中事件、视口或 A/B 标记。元数据无法解析时，仍可查看原始字段。HTML 专用的过滤和显示选项不会应用到原生视图。打开 **Analyze with FuncGraph** 时会带入当前选择，也可为该次导出单独修改。

**Configured default** follows `FG_PRESET` or the `[fgreport]` default. **No preset** (or `run.sh --no-preset`) skips the named preset but still uses `[default]`. To use a different config file, pass `run.sh --config FILE`. **Configured default** 遵循 `FG_PRESET` 或 `[fgreport]` 默认值；**No preset**（或 `run.sh --no-preset`）只跳过命名预设，仍读取 `[default]`。如需指定其他配置文件，使用 `run.sh --config FILE`。

### Timeline Shortcuts / 时间轴快捷键

Click the graph or use Tab to focus it. These keys also work without an expanded FuncGraph track. Search fields, menus, and other controls keep their normal keyboard behavior.

单击主图或用 Tab 聚焦后即可使用快捷键，无需展开 FuncGraph 轨道。搜索框、下拉菜单等控件保留自身按键行为。

| Keys | Action / 用途 |
| --- | --- |
| `W` / `+` / `=` · `S` / `-` | Zoom at the pointer, or at the center if it is outside the plot · 以鼠标指向的时间点放大／缩小；鼠标不在绘图区时用视口中心。 |
| `A` / `←` · `D` / `→` | Pan left / right · 向左 / 右平移；可长按。 |
| `F` | Fit the selected FuncGraph slice or wait, otherwise A–B · 聚焦选中的切片或等待段；未选中时放大 A–B 区间。 |
| `0` / `Home` | Fit the entire trace · 显示全图。 |
| `?` | Show **Help → Timeline Shortcuts** · 查看快捷键。 |

平移、缩放和回到全图都不会移动 A/B 标记。原有的 `Ctrl+A`、`Ctrl+B` 仍用于切换活动标记。

## Native call tree / 原生调用树

1. 在仓库版 KernelShark 打开含 `function_graph` 事件的 `.dat`，选择 **Tools → FuncGraph Call Tree**。不需要启动 `fgreport` 或浏览器。
2. 默认跟随时间轴的可见范围。设置 A、B 两个标记后只分析标记之间的区间，顺序不限；缩放不会改变 A/B 分析范围。
3. 用 **Selected task** 或 **Selected CPU** 跟随当前活动标记对应的 PID 或 CPU，也可用 **All tasks** 查看整个区间。选中函数入口或退出事件时，面板定位该调用。
4. 在调用树双击函数，或点击 **Go to entry**／**Go to return**，会滚动到对应时间和事件行，不会移动 A/B。若事件列表的过滤器隐藏了该行，先清除相应过滤器。

The Call Tree tab follows the viewport, or the A/B interval when both markers are set. Choose the active marker’s task, its CPU, or all tasks. Selecting a call’s entry/exit highlights it in the tree; double-click a call or choose **Go to entry** / **Go to return** to navigate without moving the markers.

CPU scope matches the CPU at call entry; a return on another CPU can still match. The view scans at most 50,000 rows in the selected interval, plus bounded context on each side, and shows at most 5,000 calls. It flags partial results or incomplete calls instead of inventing a return. Narrow the range for more detail. A scheduling-only trace has no call tree.

CPU 筛选按函数入口所在 CPU 判断，退出可能发生在另一个 CPU。面板最多扫描选区内 50,000 行，并在两边读取有限上下文，最多显示 5,000 个调用；遇到截断或缺失会提示。只采集调度事件的记录不会产生调用树。

维护者可用含嵌套函数调用的记录，以及含 `sched_blocked_reason` 的纯调度记录，复跑调用树和时间轴联动测试（把示例中的文件名换成实际路径）：

```bash
ks="$PWD/build/kernelshark-upstream/current"
cmake -S integrations/kernelshark -B "$ks/plugin" -DFG_KERNELSHARK_SMOKE=ON
cmake --build "$ks/plugin"
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/trace-function-graph.dat" "$PWD/sched.dat"
```

验证深层时间轴时，可用首条事件所属任务有 31 个完整调用层级的记录，并把第二份记录参数换成 `--all-levels=31`。

验证详情字段时可生成一份有返回地址、参数和返回值的嵌套调用样本：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/function-details.dat").write_bytes(container(retaddr=True, dynamic_args=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/plugin/plugin-funcgraph.so" \
  "$PWD/build/function-details.dat" --function-details=recorded
```

Use `--function-details=preset` with the same fixture to test switching presets, retaining the selected slice and rejecting stale lookups. 用同一个样本加 `--function-details=preset` 可验证切换预设、保留选区和丢弃已过时的查询结果。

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

# FuncGraph 桌面预览：第一次打开

这是 Linux x86_64 的 KernelShark 桌面包，包含 FuncGraph 插件、raw 解码器和合成示例，不是 Python wheel。请用普通桌面用户启动，不要用 `sudo`。包内的英文说明是 `README.md`。

快速跳转：[打开记录](#打开自己的记录) · [不开桌面，转成 HTML](#不用启动桌面也能生成-html) · [排查启动失败](#启动失败时先看哪里)。

## 启动前先核对系统

- **只想看看示例，不想安装？** 解压后用浏览器打开 `离线交互报告.html`，不需要 Qt、解码器或本地服务。
- **只想把自己的 `.dat` 转成 HTML？** [使用包内命令行工具](#不用启动桌面也能生成-html)，不用启动 Qt，也不用另装 wheel 或编译解码器。
- **要用原生桌面查看器？** 仓库的可移植构建面向 **Ubuntu 22.04 和 24.04 x86_64**，开窗仍需要 Python 3、兼容的 glibc/C++ 运行时，以及支持 OpenGL 的 X11 或 XWayland。旧版同名包可能需要不同的运行环境；先核对手头的包。其他系统不兼容时可[在目标系统上构建](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark#build-the-bundled-ui--构建仓库自带的界面)。

随包提供的 `.so` 插件应和同包的 KernelShark 一起使用。升级时把新版完整解压到独立目录，不要只替换旧目录里的程序或插件。

### 检查手头的包是否自带 Qt

不同版本使用相同的压缩包文件名。例如，**v0.9.14 面向 Ubuntu 24.04 x86_64，需要该包 `打开说明.md` 列出的系统 Qt 等运行库**。在 Ubuntu 22.04 上，即使 `./start --app --check-launch` 通过，开窗仍可能报缺少 `libglut.so.3.12`；该包的 KernelShark 和解码器也都需要更新的 glibc。不要替换系统库来强行运行。可以直接用浏览器打开包内的 `离线交互报告.html`；要查看自己的记录，可在兼容机器上生成 HTML 再拷回来。

要核对手头的包，在解压后的 `FuncGraph-Desktop-Preview` 目录运行：

```bash
test -s build/kernelshark/bin/qt.conf &&
test -s build/kernelshark/lib/libQt5Core.so.5 &&
test -s build/kernelshark/qt-plugins/platforms/libqxcb.so &&
printf '%s\n' 'Bundled Qt files present'
```

看到这行输出就先用包内的 Qt，不必安装系统 Qt。这一步只检查文件是否存在，图形环境是否可用还要运行 `./start` 打开示例。若没有输出，先确认完整解压且当前目录正确。旧包或精简构建可能依赖系统 Qt，请查看该版本包内的 `打开说明.md` 或 `README.md`。这个检查不能判断单独的 raw 解码器是否为全静态程序。

### 区分桌面程序和静态解码器

在同一解压目录运行 `file`，不启动程序，也不需要图形会话：

```bash
LC_ALL=C file -L -- build/kernelshark/bin/kernelshark build/kernelshark/bin/funcgraph-raw-decode
```

| 看哪一行 | 如何判断 |
| --- | --- |
| `kernelshark` | 可移植包也会显示 `dynamically linked`。Qt 和 `.so` 插件随包提供；trace 库静态链接进 `libkshark.so.2`，由桌面和插件共用。开窗仍依赖主机的运行时和图形栈。 |
| `funcgraph-raw-decode` | `statically linked` 表示这个解码器不依赖主机共享库，仍需要兼容的 Linux x86_64；生成 HTML 还需要 Python 3。若显示 `dynamically linked`，转换可能要求该包对应的 glibc 或其他共享库，即使不开窗也一样。 |

如果某一行显示 `cannot open`，先确认当前目录和解压内容，不要把文件缺失当成链接方式。能识别文件也不代表它能在当前机器运行。要实际验证，开窗用 `./start`，不开窗用 [HTML 转换命令](#不用启动桌面也能生成-html)。

### 校验桌面包下载

从**同一个 GitHub Release** 下载 `SHA256SUMS` 和桌面包，放到同一目录。不同版本的桌面包文件名相同，不能沿用其他版本的校验清单。在下载目录执行以下命令；只校验桌面包，不用下载 wheel 或源码附件：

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

输出 `FuncGraph-Desktop-Preview-linux-x86_64.tar.gz: OK` 且命令成功退出后，再解压。若校验失败，核对两个文件是否来自同一个版本，必要时重新下载。如果是自己打的包，请改用打包脚本一同生成的 `.tar.gz.sha256` 校验文件。

## 一分钟：打开示例，找到一次调用

在下载目录运行。命令先创建新目录，解压成功后才启动。如果提示 `desktop-preview` 已存在，把 `install_dir` 改为尚不存在的目录名，不要覆盖旧版或上次未解压完的目录。后面的命令都在新解压出的 `FuncGraph-Desktop-Preview` 目录运行：

```bash
install_dir=desktop-preview
mkdir -- "$install_dir" &&
  tar -xzf FuncGraph-Desktop-Preview-linux-x86_64.tar.gz -C "$install_dir" &&
  cd -- "$install_dir/FuncGraph-Desktop-Preview" &&
  ./start
```

1. 在 **FuncGraph Timeline** 选 `read_value`。悬停可以读完整名称。切片太窄点不中时，可先放大，或[从 Events 打开调用](#不用点切片也能查看调用)。
2. 在 **Selection Details** 看这一次调用，再切到 **Call Tree** 看它的调用层级。需要核对原始记录时，回到详情，选 **Events → Entry event** 或 **Return event**。
3. 要离开桌面应用查看同一示例，用浏览器直接打开包里的 `离线交互报告.html`。不需要运行本地服务。

## 练习一：让 Events 跟随时间轴

```bash
./start Demo/events-browsing.dat --no-preset
```

1. 打开 **Events**。时间按钮已显示 **Visible time** 时不用切换；否则打开时间菜单，选 **Follow visible timeline**。在其他页也可以右击时间标尺，选 **Follow timeline in Events**。
2. 打开 **Tools → Go to time…**，选择 **Offset from trace start**，在 **Time / Start** 输入 `320 ns`，在 **End** 输入 `639 ns`，点击 **Go**。没有其他筛选时，Events 时间菜单显示 1,536 个事件中的 **20 个**，范围为 `1.000000320 s` 到 `1.000000639 s`。入口和返回各算一个事件，不等于调用次数。
3. 选 **Capture visible range**，时间按钮会变成 **Timeline range**。再用 **Go to time…** 输入 `640 ns` 和 `959 ns`。时间轴移到新范围，Events 的范围和列表都不变，第一条事件仍在 `1.000000320 s`。
4. 重新选 **Follow visible timeline**。时间菜单显示 `1.000000640 s` 到 `1.000000959 s`，第一条事件改为 `1.000000640 s`。仍然是 1,536 个事件中的 **20 个**，但已经换成了另一批事件。再用 **Go to time…** 缩小时间窗：起点保持 `640 ns`，终点改为 `799 ns`，菜单就会显示 **10 个**事件。

浏览自己的记录时，在标尺或绘图区按住 `Ctrl` 滚动来缩放，按住 `Shift` 滚动来平移。处于 **Visible time** 模式时，看时间菜单里的 **Start**、**End** 和列表的 **Time Stamp**，不要只看条数。条数相同不代表还是同一批事件；如果没有匹配事件跨过边界，列表行也可能确实没有变化。悬停 Events 的一行可在轴上看到该事件的时间标线，不会改变选中项或 A/B 标记。对固定范围，用 **Zoom timeline to this range** 让时间轴回到这段；**Back to view** 返回先前的时间轴视图，**Undo scope** 则恢复 Events 之前的筛选和阅读位置。

| 想做什么 | 在 Events 时间菜单选什么 |
| --- | --- |
| 只看时间轴当前视野内的事件 | **Follow visible timeline** → **Visible time** |
| 时间轴移到别处，列表仍保留这段 | **Capture visible range** → **Timeline range**，或设置两个标记后选 **Use A/B interval** → **A/B range**。之后移动 A 或 B 不会更新已固定的范围。 |
| 只取消时间限制 | **All time**。其他筛选仍然生效。 |

**如果列表和预期不一致：**

- **打开后仍是 All time 或固定范围：** **Start with visible time** 只设置新打开记录的默认模式，不改变当前 Events 范围；恢复会话也会沿用已保存的范围。要立即切换，选 **Follow visible timeline**。**Move timeline** 控制的是反方向：选中事件时是否移动时间轴。
- **当前时间窗没有匹配行：** [先排除时间限制和其他筛选](#events-为空时先查什么)，别把空表当成没有采集到事件。
- **事件在另一个缓冲区：** 加载多个流时，**All streams** 不限制记录来源，其他筛选仍生效。选择末尾带 `/ 缓冲区名` 的条目，即可只核对那个缓冲区。为它生成 HTML 时，要到 **Tools → Analyze with FuncGraph → Trace buffer** 再选一次；Events 的记录来源不会改变报告对话框的选择。
- **选中的事件还在预览里，但不在列表里：** 缩放或平移后，选中项可以留在时间窗外。回到包含它的区间且符合其他筛选时，原始行会重新出现。选中的行重新符合筛选后，按 `C` 滚回该行。表格太窄时，可用 **Tools → Show all columns** 查看更多字段。

### Events 为空时先查什么

**练习：** 继续使用 `Demo/events-browsing.dat`。不设其他筛选，在 **Visible time** 模式下用 **Go to time… → Offset from trace start** 跳到 `653 ns` 至 `671 ns`，正好落在两条事件之间。列表显示 **No matching events in the visible time window.** 改选 **All time**，应重新看到 **1,536** 条记录，时间轴仍停在刚才的小窗口。选回 **Follow visible timeline**，空表会再次出现。

排查自己的记录时，每次只改一个条件，方便判断是哪一层隐藏了事件：

| 看到什么 | 下一步 |
| --- | --- |
| **Visible time** 下当前窗口为空 | 如果 **Previous match** 或 **Next match** 可用，点它可平移到匹配项，保留缩放比例及筛选。若想检查整段记录，选 **All time**，只取消时间限制。 |
| **All time** 后仍找不到目标行 | 逐项核对记录流、CPU、事件类型和任务。用 **Clear filters**（或 **Undo scope**）旁的箭头可清除单项；直接点 **Undo scope** 是恢复上一次范围和阅读位置，不是清空筛选。 |
| 清除 Events 筛选后仍为空，或提示 **Native filters hide all events.** | 到主菜单 **Filter** 检查原生筛选，它们不会随 Events 的 **Clear filters** 清除。如果仍找不到，先[在原始记录中核对同一缓冲区](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.cn.md#核对原始记录里的事件)，再决定是否重录。 |

### 浏览事件时保留 A/B 标记

继续使用练习一的记录。选 **All time**，让时间窗外的事件仍留在表格里，再取消勾选 **Move timeline**。如果已经放置 A/B，先记下工具栏中 **Marker A** 和 **Marker B** 的时间戳。

1. 放大到记录前段，在 **Events** 里悬停不同的行。悬停行会高亮；只有事件落在当前时间窗内，时间轴才会画出标线。悬停不会改选中项，也不会移动 A/B。
2. 点击一行，再用上下方向键浏览。选中项会变，时间轴视野和 A/B 不动。若勾选 **Move timeline**，选中事件时就可能移动视野和当前使用的标记。
3. 右击一条落在时间窗外的事件，选 **Show in timeline**。例如，放大记录开头后，在表格里按 `Ctrl+End`，再右击最后一条事件。它按当前缩放比例定位该事件，不移动 A/B，也不勾选 **Move timeline**。用 **Back to view** 回到原来的视野；Events 的选中项不会因此撤销。要让列表继续跟随缩放，再选 **Follow visible timeline**。

### 筛选并复制一条事件

```bash
./start --events-filter-demo
```

1. 打开 **Events**，选 **All time** 看样例中的两个 CPU 和两类事件。在自己的记录上，可保留当前的 **Visible time** 或固定时间窗，不必先清除时间限制。
2. 右击一条 `funcgraph_entry` 事件，选 **Filter Events → This CPU and event type**。列表只剩与所点行同 CPU、同类型的事件；时间按钮、时间轴视野和 A/B 不变。若菜单没有这一项，先确认 CPU 和类型都还能缩小范围。
3. 右击要核对的行，选 **Copy event**。复制的是所指行，不是整个表格，也不必先选中它。粘贴后可用 `Event #`、`Timestamp`（纳秒）和 `Stream` 核对身份；即使 `Info` 列在表格里被截断，复制内容仍包含完整字段。发送前检查是否含有不宜共享的数据。
4. 点 **Undo filter** 回到筛选前的条件和阅读位置。要撤销之前单独固定的时间窗，用 **Undo scope**；只想取消时间限制则选 **All time**，CPU 和事件类型筛选会保留。

### 用复制的信息找回事件

在 **Events** 点 **Find events** 或按 `Ctrl+F`，将匹配方式设为 **full match**：

| 手头有什么 | 搜索列 | 输入什么 |
| --- | --- | --- |
| 同一工作区复制的 `Event #`，且加载的记录没有变 | **#** | 只输入编号。它是未筛选时的原始行号，不是当前表格里的第几行，也不是 HTML 的 Text 行号。 |
| 复制的 `Timestamp` | **Time Stamp** | 输入数值和 `ns`，例如 `1000222000 ns`。也可输入等值的 `1.000222000 s`。不写单位时按秒读。 |

按 `Enter` 查找。多条事件可能有同一时间戳；用 **Prev** / **Next** 查看，再核对 **CPU**、事件类型和 **Stream**。如果加载的记录变了，不要把相同编号当成同一条事件。只想核对一行、不想移动时间轴或 A/B 时，先取消勾选 **Move timeline**。

出现 **No matches** 时，先选 **All time** 重新查找，再检查 CPU、任务、事件类型、录制来源或原生筛选。精确查找也只看当前筛选保留的记录，不会绕过筛选。可以用 [wake-flow 示例的 `sched_waking`](#在-html-中核对复制的桌面事件) 试一下；按上面的时间戳应找到 CPU 0、记录任务 `worker`（PID 43）、正文含 `pid=42` 的那条。

### 不用点切片也能查看调用

继续用[事件筛选演示](#筛选并复制一条事件)（`./start --events-filter-demo`）。里面有两次 `read_value` 调用。用原始入口或返回事件就能选中准确的那一次，不必靠切片的名字或宽度判断：

1. 在 **Events** 选 **All time**，清除上个练习留下的 CPU 或事件类型筛选，取消勾选 **Move timeline**。在 **Find events** 中选 **Time Stamp** 和 **full match**，查找 `1000000310 ns`。确认这是 CPU 1 上 `worker`（PID 42）的 `funcgraph_exit`。
2. 右击该行，选 **Inspect call in FuncGraph**（也可选中该行后点 **Inspect**）。**Selection Details** 打开的是耗时 `209 ns` 的那次 `read_value`，不是后面耗时 `200 ns` 的同名调用。虽然这次调用从 CPU 0 开始，Events 仍选中 CPU 1 的返回行。查看详情不改变时间窗或 A/B 标记。
3. 如果还想看切片，在 **Selection Details** 点 **Locate**，需要时才调整视野。**Back to view** 恢复之前的视野；**Back to Events** 则回到原始事件行和搜索结果。

自己的记录如果缺入口或返回，可能打不开完整调用的详情。先核对原始行，不要拿附近的同名调用代替。要查看内联帧，从被调用函数的真实事件入手：内联帧本身没有 Events 行。

## 练习二：从内联切片跳到源码

```bash
./start --inline-demo
```

启动后会选中 `read_value` 并显示调用处源码。在 **Source** 点 **Inline tracks**（窄栏在 **More** 中）。和 HTML 时间轴一样，内联切片从外到内插在实测被调用函数上方。点 `prepare` 或 `decode`，确认源码面板跳到对应行。内联切片来自调试信息，不是额外录到的调用。嵌套调用沿用同一记录返回地址时，共享的内联上下文只画一次；实测调用和 Events 行仍分别保留。仅凭共享返回地址不能断定发生了尾调用。

自己的记录若只有 **Definition**，没有 **Call Site** 的内联链，先核对记录中的返回地址和预设使用的调试镜像是否匹配。若 **Call Site** 已有内联链，用 **Inline tracks** 显示，并检查 CPU 或调用深度筛选是否隐藏了实测调用。有切片但没显示名字时，先悬停或放大；切片太窄会省略标签，不一定缺少调试信息。

这个示例使用随包附带的 DWARF 和源码。除普通桌面依赖外，还需主机提供 `addr2line`，并且启动器使用的 `python3` 能导入 `pyelftools`；不需要自己的内核镜像或预设。在 Ubuntu 24.04 上可安装：

```bash
sudo apt install binutils python3-pyelftools
```

### 用同一份记录对照 HTML

在解压目录运行下面的命令。如果输出文件已存在，换一个文件名。报告使用随包附带的源码和调试镜像，不需要联网或启动桌面窗口。

```bash
python3 ./funcgraph.py --no-config --timeline --text-view --report-mode single \
    --fast --func-links --highlight-code --no-btf --base-url '' \
    --vmlinux Demo/Inline/inline-demo.elf --kernel-src Demo/Inline \
    --output desktop-inline-demo.html Demo/Inline/inline-demo.dat
```

1. 在 HTML 的 **Timeline** 打开 **Inline**，在 **Find function** 输入 `^read_value$` 并按 Enter。对照桌面端 **Source → Inline tracks**，看紧贴 `read_value` 上方的 `prepare → decode`。即使 `root` 上方也显示同名内联帧，也不要把它们算作 `read_value` 的额外入口。
2. 在桌面端右击实测的 `read_value` 切片，选 **Original events → Entry event**；在 HTML 中点 **trace lines** 的第一个行号进入 **Text**。两边的入口时间都是 `1.000000101 s`（CPU 0、PID 42）；HTML 查找也只有一个 `read_value` 匹配。

这个样例不演示共享返回地址或尾跳转。要区分这两种证据，请看 [HTML 对照示例](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/examples.cn.md#用-text-区分共享返回地址和尾跳转)。

### 看起来有重复调用时怎么核对

如果同一函数名看起来出现了两次，或几层嵌套调用打开了同一个 **Call Site**，先查原始事件，再数调用：

1. 关闭 **View → Inline frames**，继续看同一个时间段。虚线内联切片会消失，实测调用切片仍在；可到 **Call Tree** 核对这些调用的嵌套关系。
2. 分别右击实测调用切片，选 **Original events → Entry event**。在同一个工作区里核对 **Events** 的 **Stream** 和 **Event #**，也可以[复制事件](#筛选并复制一条事件)。入口事件不同就是两次记录到的调用，即使函数名或时间戳相同。
3. 重新打开 **Inline frames**。嵌套调用沿用同一返回地址时，可能只显示一份共享的内联源码上下文，但入口和返回事件仍各自保留。详情里如果有 **Return address**，可以对照核实。共享返回地址本身不能证明运行时执行了尾跳转。

也可以用 [HTML 中的共享返回地址示例](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/examples.cn.md#用-text-区分共享返回地址和尾跳转)，在 **Text** 对照原始入口，并区分可选的 **tail jump (static)** 标记。

## 练习三：在 HTML 打开同一次调用

```bash
./start Demo/selection-filters.dat --no-preset
```

1. 按 `Ctrl+K` 查 PID `42`，选 **Open FuncGraph Timeline**。选中一个 `child` 切片，记下入口时间和 CPU。样例有两次 `child` 调用，分别发生在不同的 CPU 上，只看名字无法区分。
2. 点 **HTML report…**（按钮放不下时用 **View → HTML report…**）。保留预选的缓冲区和任务，保持 **Open with selected call** 勾选。要保留当前时间窗，将 **Open Timeline at** 保持为 **Current Timeline view**。想留存 HTML 时，将 **Output** 改为 **Save as…**，再点 **Generate Report**。
3. 报告打开时会显示这次调用的详情，不必再搜函数名。使用 **Timeline + Text** 时，从 **trace lines** 查看入口时间和 CPU，与 KernelShark **Events** 的入口行核对。[浏览器没弹出时，按状态栏提示打开文件](#保存并核对要交接的-html)。

### HTML 没显示选中的切片

| 看到什么 | 怎么找回 |
| --- | --- |
| 详情已打开，提示 **The selected call is hidden by the Timeline display settings.** | 记录仍在 HTML 里。在 **Timeline → Tools** 按需选 **All CPUs** 或 **All levels**，清除从桌面继承的显示限制。不必重新生成。 |
| 详情已打开，但入口时间不在当前视野 | 打开详情不会改变 **Open Timeline at** 指定的时间窗。可在 HTML 中缩小时间轴以扩大可见范围，或在生成时选 **Fit report**。**Time filter** 会裁剪数据，不是缩放。 |
| 页顶提示 **Selected call not included** | 记录没有写进这份 HTML。回到 KernelShark，用原来的任务和 **Trace buffer**，把 **Export CPU** 设为 **All CPUs**，清空 **Advanced options** 下的 **Time filter** 和 **Function roots (regex)**，保持 **Open with selected call** 勾选，再生成。HTML 内改筛选找不回被裁掉的调用。 |
| 对话框里的 **Open with selected call** 变灰 | 选回原来的任务和缓冲区，或在另一任务中重新选一次调用再生成。不会自动改选同名调用。 |

用上面的样例试一次：选中 CPU 1 上较晚的 `child`，在报告对话框把 **Export CPU** 设为 **CPU 0**，并在 **Advanced options → Function roots (regex)** 填 `^child$`。这次只导出 CPU 0 上的 `child`，HTML 会提示 **Selected call not included**，不会用它代替 CPU 1 的调用。按表中的步骤放宽导出范围，再在 **trace lines** 核对 CPU 1 的入口。两项限制要一起设：**Export CPU** 按保留的调用树筛选，单设 **CPU 0** 仍可能保留从该 CPU 开始的树里在 CPU 1 执行的子调用。

### 把跨 CPU 的等待保留在 HTML 报告里

```bash
./start Demo/wake-flow.dat --no-preset
```

1. 按 `Ctrl+K` 找到 PID `42`，选 **Open FuncGraph Timeline**。把时间轴的 **CPU** 设为 **CPU 0**，在 **Off-CPU** 轨道选中从唤醒到重新运行的阶段。在 **Related events** 可看到：任务在 CPU 0 切出，唤醒和切入事件却录在 CPU 1。轨道按切出 CPU 筛选，所以只显示 CPU 0 时仍能看到这段等待。
2. 点 **HTML report…**，保留任务和缓冲区，并勾选 **Open with selected wait phase**。先把 **Export CPU** 设为 **CPU 0**，查看有关缺失 CPU 记录的警告。生成前点 **Use All CPUs**：它只取消导出限制，报告打开时仍按 CPU 0 显示。将 **Advanced options → Time filter** 留空，也能保留打开视野之外的事件。
3. 选择 **Timeline + Text** 并生成报告。HTML 打开同一等待阶段，轨道沿用显示 CPU 筛选。要显示仅被界面筛选隐藏的切片，可在 **Timeline → Tools** 选 **All CPUs**。如果导出时已经裁掉了事件，切换显示筛选找不回来；需回到 KernelShark 放宽导出范围后重新生成。

### 在 HTML 中核对复制的桌面事件

继续使用 `Demo/wake-flow.dat`。在 **Events** 选 **All time**，并清除挡住 `sched_waking` 的 CPU、任务或事件类型筛选。右击 CPU 0 的 `sched_waking` 行，选 **Copy event**。复制内容中有 `Timestamp: 1000222000 ns`。事件由 `worker`（PID 43）记录；**Info** 中的 `pid=42` 是被唤醒的任务，不是这条事件的记录 PID。

在解压目录生成未筛选、含 Text 的报告：

```bash
python3 ./funcgraph.py --no-config --timeline --report-mode single --output copied-event.html Demo/wake-flow.dat
```

1. 打开 `copied-event.html`。在 **Timeline → Tools → Go to…** 选 **Recorded timestamp**，不要选 **Offset from report origin**。把 `1000222000 ns` 填入 **Start / center**，把示例结束时间 `1000250000 ns` 填入 **End (optional)**，点击 **Go**。保留 `ns` 后缀：此模式下不带单位的数值按秒读。这个操作只缩放视野，不会选中事件。
2. 切到 **Text**，查找 `sched_waking:`。对应行会显示 `1.000222000` 秒、CPU 0、`worker-43`，以及事件正文里的 `pid=42`。按时间戳、CPU、事件类型和正文核对，不要按行号对照：KernelShark 的 `Event #` 不是 HTML 的 Text 行号。

处理自己的记录时，要用同一个文件和缓冲区；不要把桌面版应用过时间偏移的值直接与未偏移的 HTML 对照。如果 HTML 没有 **Recorded timestamp**，直接在 **Text** 核对原始记录，不要把该值当作报告原点的偏移。没有找到对应行时，确认 Text 已保留、事件已显示，而且生成报告时没有筛掉这条事件。如果转换失败或仍找不到，可以[绕开 HTML，直接核对原记录里的事件行](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.cn.md#核对原始记录里的事件)。

## 打开自己的记录

```bash
./start "/path/to/trace.dat" --no-preset
```

把路径换成未压缩的 trace-cmd 容器；如果是 `.dat.gz`，[先解压一份副本](#打开-gzip-压缩的记录)。也可直接打开带时间戳、CPU 和任务/PID 列的 ftrace 文本，把命令中的路径换成文本文件即可。没有时间戳的 ftrace 文本、uftrace 目录和 JSONL 请走 [HTML 报告入口](https://github.com/pengdonglin137/FuncGraph/blob/master/README.cn.md#已有记录直接生成报告)。

按 `Ctrl+K` 查任务或 PID，从结果选 **Open FuncGraph Timeline**。如果正看的是 CPU 结果，请改选任务。只有调度事件的记录可以看事件和等待，但不包含函数调用。

需要源码时，按[内核预设说明](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark#kernel-preset--内核预设)设置与采集匹配的镜像和源码。

### 不切换目录，直接打开记录

如果终端已在记录所在目录，直接用 `start` 的完整路径。记录的相对路径从终端当前目录算起，不是从桌面包目录算起：

```bash
"/path/to/FuncGraph-Desktop-Preview/start" --no-preset -- "trace with spaces.dat"
```

替换两处路径，保留引号。`--` 后可以放以 `-` 开头的文件名。即使以前注册过别的版本，这条命令也只使用指定的桌面包。不用安装 wheel，不用注册，也不用移动记录。

### 从任意目录用已安装的 fgreport 打开

平时用 `./start` 就够了，不需要注册。如果 `PATH` 上已有 `fgreport`，也可以只为这一次启动指定解压目录：

```bash
fgreport kernelshark --checkout "/path/to/FuncGraph-Desktop-Preview" \
    --no-preset -- "/path/to/trace.dat"
```

`--checkout` 指向含有 `start` 的目录，不是压缩包，也不是其中的 `build/kernelshark` 子目录。它只为这一次启动选包，既覆盖 wheel 自带的桌面，也覆盖已注册的构建，不修改任何注册。

如果安装的 wheel 已自带 KernelShark，`fgreport kernelshark TRACE.dat` 优先使用 wheel 自带的运行时；要用当前解压包，继续传 `--checkout`。如果 wheel **不带桌面运行时**，可在解压后的 `FuncGraph-Desktop-Preview` 目录运行一次，把它注册为默认桌面包：

```bash
./start --app --install-desktop
```

这条命令无需 `sudo` 或重新构建。它把 **KernelShark (FuncGraph)** 应用菜单入口指向这个桌面包，并记录包的绝对路径，供没有自带桌面的已安装命令使用。之后在任意目录运行：

```bash
fgreport kernelshark "/path/to/trace.dat" --no-preset
```

#### 解压了新版却仍打开旧版，或移动后打不开

先从新目录运行 `./start` 打开示例，确认这个包能用。再看之前是从哪里启动的：

- **从终端启动**：用 `command -v fgreport` 确认是不是预期环境里的命令。若 wheel 自带旧版 KernelShark，重新注册不会改变不带 `--checkout` 的终端命令。直接用新包的 `start`、传 `--checkout`，或升级该环境里的桌面 wheel。
- **从菜单启动，或命令依赖注册**：解压新版或挪动旧包不会更新已记录的路径。在要使用的包目录重新运行 `./start --app --install-desktop`；切回上一版也一样。不用先卸载。只有要移除菜单入口**并清除目录注册**时才运行 `fgreport kernelshark --uninstall-desktop`；它不会删除桌面包或记录。

### 打开 gzip 压缩的记录

KernelShark 不能直接打开 `trace.dat.gz`。在 `FuncGraph-Desktop-Preview` 目录中替换输入路径，运行以下命令：它会解压出一份副本，不改动原件。

```bash
mkdir -- unpacked-trace &&
    gzip -dc -- "/path/to/trace.dat.gz" > unpacked-trace/trace.dat.part &&
    mv -- unpacked-trace/trace.dat.part unpacked-trace/trace.dat &&
    ./start "unpacked-trace/trace.dat" --no-preset
```

确认磁盘能放下解压后的文件。如果已有 `unpacked-trace`，可直接打开上次解压的 `.dat`，或在命令中统一换一个新目录名。如果 `gzip` 报错，不要打开未完成的 `.part`，先检查下载文件和磁盘空间。若要[重新打开已保存的会话](#续看分析或发给同事)，请把解压后的 `.dat` 留在原路径。

### 不用启动桌面也能生成 HTML

还没解压？先[校验桌面包](#校验桌面包下载)，再将整个包解压到新目录。若用上面的解压命令，把最后一行 `./start` 换成 `pwd`；它只会打印解压后的工作目录，不会开窗。

在兼容的 Linux 主机上解压整个包，从 `FuncGraph-Desktop-Preview` 目录运行。需要 `python3` 和可运行的包内解码器，但不需要图形会话、Qt、编译器或 root：

```bash
python3 ./funcgraph.py --no-config --timeline --report-mode single \
    --output desktop-sample.html Demo/trace.dat
```

在有浏览器的机器上打开生成的 `desktop-sample.html`，在 **Timeline** 找 `read_value`。

转换自己的记录时，可以留在记录所在目录，不必复制 `.dat` 到桌面包里。把 `/path/to/FuncGraph-Desktop-Preview` 换成解压路径，替换输入文件名，并选择尚不存在的输出文件名：

```bash
python3 "/path/to/FuncGraph-Desktop-Preview/funcgraph.py" --no-config --timeline \
    --report-mode single --output "trace report.html" "saved recording.dat"
```

示例会在当前目录生成 `trace report.html`，不会修改原始记录。只需把这一个 HTML 复制到有浏览器的机器；接收方不需要桌面包或服务器。

如果转换报缺少共享库或 `GLIBC_… not found`，先[检查这个包的解码器是否为静态程序](#区分桌面程序和静态解码器)。动态解码器可换到兼容机器上转换；在 Ubuntu 22.04 上也可[用通用 wheel 和本机解码库转换](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.cn.md#在-ubuntu-2204-上不启动桌面转-html)。命令行转换不用装 Qt。

## 续看分析或发给同事

- **自己续看桌面工作区：** 用 **File → Sessions → Export Session** 保存 `workspace.json`。下次在启动页或 **File → Sessions** 选 **Open Saved Session…**，也可以从解压目录运行 `./start --session "/path/to/workspace.json"`（不要再传 `.dat`）。想先用示例验证，可在[练习一](#练习一让-events-跟随时间轴)固定 Events 的时间范围后保存、关闭再重开，核对时间轴视野和 Events 的起止时间。
- **让同事用浏览器复查：** [保存并核对要交接的 HTML](#保存并核对要交接的-html)。如果还要带上在浏览器里保存的筛选或备注，另附[从这份 HTML 导出的 Saved views JSON](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/examples.cn.md#交接分析现场)；接收方在同一份报告中导入，再点击视图名称恢复。

**两种 JSON 都不含记录。** 浏览器的 Saved views JSON 不能代替 HTML，也不能在 KernelShark 中打开。桌面会话 JSON 记的是原始 `.dat` 的绝对路径和修改时间；即使把 JSON 和 `.dat` 一起搬到新目录，会话也不会自动改用新路径。

### 保存并核对要交接的 HTML

1. 在 **HTML report…** 的 **Output** 下选 **Save as…**，指定一个新文件名，再点 **Generate Report**。默认的 **Temporary preview** 把报告放在临时目录，不适合作为长期保存的位置。要交接原始行，保留 **Timeline + Text**，不要选 **Timeline only (smaller)**。
2. 如果浏览器没弹出，但状态栏显示 **Report saved at … (could not open browser)**，说明 HTML 已写入。记下提示里的路径，在浏览器里手动打开该文件；不需要再转换。如果弹出的是生成失败或保存失败对话框，先查看 **Show Details**，不要把原位置可能留下的旧文件当成新报告。
3. 把准备发送的 `.html` 复制到另一个目录并直接打开。确认它打开的是选中的调用，点 **trace lines**，核对入口时间和 CPU；需要交接源码时，也在副本里展开检查。接收方只需要这份 HTML 和浏览器，不用 `fgview`、原始 `.dat` 或桌面会话 JSON。**另存不等于裁剪**：保存位置和起始视野不会删掉其他数据，发送前[核对 HTML 和附带文件中有哪些内容](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/viewer.cn.md#只发送想分享的数据)。

### 恢复会话引用的记录

- **`Recording not found`：** 以报错中的完整路径为准。从另一个目录打开 JSON 不会改变 KernelShark 查找记录的位置。如果会话打开过多份记录，需要逐份核对。
- **`Recording changed since this session was saved`：** 修改时间和保存时不同。普通复制即使没有改动文件内容，也可能改变修改时间；反过来，时间一致也不能证明内容一致。还原前用原始校验和或原件核对副本，不要靠改时间让另一份记录通过检查。

如果原路径空着、父目录已存在且可写，可以把**已经核验、仍保留原修改时间的备份**复制回去。替换命令中的两个示例路径。命令保留时间戳，不覆盖原路径上已有的文件或软链接：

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

重新打开原来的 `workspace.json`，核对保存的 Events 范围或 A/B 标记。如果这台机器无法使用原路径、备份没有保留原修改时间，或手里只有不同的记录，就从现有位置直接打开 `.dat`，重新设置后导出**新会话**。如果只想交接分析结果、不想重建桌面路径，改发浏览器报告。

## 启动失败时先看哪里

### 按已安装的 fgreport 报错排查

如果报错包含 `Bundled KernelShark is unavailable`，启动器还没读取记录就退出了。接着看这句话后面写的原因，不用重采或转换 `.dat`。

| 终端提示 | 怎么处理 |
| --- | --- |
| `The Python wheel does not include KernelShark` | 如果还没有独立桌面包，先下载解压，再用包里的 `./start`。这样打开记录不用重装 wheel。 |
| `its KernelShark runtime is incomplete` | 已安装的桌面文件缺失或不可用。先用解压包的 `./start`，或传入 [`--checkout`](#从任意目录用已安装的-fgreport-打开)。重新注册也不会覆盖这个不完整的 wheel；重装前可[单独检查当前安装](https://github.com/pengdonglin137/FuncGraph/blob/master/integrations/kernelshark/README.md#check-only-the-installed-desktop--只检查当前安装自带的桌面)。 |
| `The registered checkout (…) is missing or incomplete` 或 `Cannot read registered KernelShark checkout:` | 直接从完整的解压包运行 `./start`。想修复已安装命令保存的路径，在这个包里重新执行 `./start --app --install-desktop`；只想在本次启动绕过注册，传 [`--checkout`](#从任意目录用已安装的-fgreport-打开)。 |
| `Build it first:` | 这次选中了源码仓库，不是发布包。只有想用这个仓库时，才需要执行报错给出的构建命令。已有独立桌面包则直接用它的 `./start`。 |

如果旧版启动器只给了笼统提示，先用 `command -v fgreport` 确认实际调用的是哪一份，再[核对 wheel 是否含桌面文件](https://github.com/pengdonglin137/FuncGraph/blob/master/integrations/kernelshark/README.md#check-which-wheel-you-have--核对-wheel-内容)。

### 检查解压后的桌面包

用普通用户在解压后的 `FuncGraph-Desktop-Preview` 目录运行。只有启动预检通过，才会打开演示：

```bash
./start --app --check-launch &&
    ./start Demo/trace.dat --no-preset
```

1. `--check-launch` 成功时没有输出，表示找到了可执行程序、插件文件，且能访问显式指定的配置文件。它**不会**解析配置、加载 Qt 或插件、读取记录或打开窗口。
2. 第二条应打开随包附带的记录。如果打不开，先看终端里最早的报错。如果示例能打开、自己的记录打不开，只把 `Demo/trace.dat` 换成自己的记录路径，并给路径加引号。相对路径以当前目录为准。

| 现象 | 下一步 |
| --- | --- |
| `./start` 报 `Bundled KernelShark is unavailable` | 把完整压缩包解压到新目录，不要只复制 `start` 或 `fgreport`。如果仍报错，[保存启动日志](#保存启动日志)。 |
| 运行 `./start` 报 `Permission denied`，或提示 `Cannot start KernelShark: … Exec format error` | 先[检查可执行文件和所在文件系统](#检查可执行文件和所在文件系统)，不用改 Qt 设置。 |
| `Cannot read config` 或配置解析错误 | 检查 `--config` 或 `FG_CONFIG` 选中的文件。如果也想排除默认配置的影响，[用临时配置重试](#不用现有配置重试)。`--no-preset` 只跳过命名预设，不会跳过配置文件。 |
| `could not connect to display` 或 `Failed to create context` | [分别检查 X11 连接与 OpenGL](#分别检查-x11-连接与-opengl)。如果只有终端，可[不开窗口，直接转换 `.dat`](#不用启动桌面也能生成-html)。 |
| 找到 `xcb` 插件却无法加载、`GLIBC_… not found`、`GLIBCXX_… not found`，或提示缺少共享库 | [检查可执行文件和 Qt 插件依赖哪些库](#不开窗口检查共享库)。先看最早出现的库名或版本报错，而不是最后一条笼统的 Qt 提示。 |
| `Not a trace file` 或 `Cannot read trace` | 检查路径和读权限。路径含空格时加引号。 |
| `Not a binary trace-cmd recording` | `.dat.gz` 请先[解压一份副本再打开](#打开-gzip-压缩的记录)。否则核对是否由 `trace-cmd record` 或 `fgcapture --raw` 生成；改成 `.dat` 不会转换格式。 |

如果图形桌面可用，但终端设置了自定义的 Qt 或库路径，试着去掉这些环境变量后再打开同一个示例。这只影响本次启动：

```bash
env -u LD_LIBRARY_PATH -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH -u QT_QPA_PLATFORM \
    ./start Demo/trace.dat --no-preset
```

### 检查可执行文件和所在文件系统

在解压后的 `FuncGraph-Desktop-Preview` 目录运行。以下命令不开窗口，也不修改权限：

```bash
uname -sm
file -L -- build/kernelshark/bin/kernelshark
ls -l -- ./start build/kernelshark/bin/kernelshark
if command -v findmnt >/dev/null 2>&1; then
    findmnt -no TARGET,OPTIONS --target build/kernelshark/bin/kernelshark
fi
```

- **架构不同，或文件不是 ELF 可执行程序：** x86_64 包里的 `kernelshark` 应显示 `x86-64` ELF，启动它的机器应显示 `Linux x86_64`。这里看的是分析机，不一定是采集机。文件损坏时，[重新校验并解压压缩包](#校验桌面包下载)；架构不同时，换兼容的 Linux x86_64 机器，或直接用浏览器[打开已经生成的 HTML](#启动前先核对系统)。包内 raw 解码器也是为 x86_64 编译的。
- **缺少执行权限，或挂载带 `noexec`：** 将校验过的包重新解压到允许执行程序的文件系统上的新目录；如果家目录允许执行，可以解压到家目录。用 Bash 调用 `start` 可以读取没有执行权限的脚本，却不能让 `noexec` 文件系统里的原生程序运行。不用 `sudo`，也不要递归改权限。如果 `./start` 能运行，但两个文件都在仍报 `Bundled KernelShark is unavailable`，也要核对原生程序的权限和挂载选项。

这些检查不验证运行库或显示环境。确认文件能执行后，先运行随包示例，再换成自己的记录。

### 不开窗口检查共享库

如果[包内 Qt 文件齐全](#检查手头的包是否自带-qt)却仍启动失败，在**失败的机器上**进入解压后的 `FuncGraph-Desktop-Preview` 目录执行下列命令。只对可信且已校验的包使用 `ldd`。除了主程序，还要检查两个 Qt 插件：如果某个库只被插件使用，单查主程序看不到它。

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

- **包内文件缺失，或 `libQt5Core.so.5` 指向包外：** [核对下载并重新解压](#校验桌面包下载)。自带 Qt 的包应当从 `build/kernelshark/lib/` 加载该库。若旧包不带 Qt，以那份包附带的说明为准。
- **`libGL.so.1 => not found`，或缺少 `GLIBC_…` / `GLIBCXX_…` 版本：** 可移植构建仍依赖主机的图形库以及 glibc/C++ 运行时。核对[运行条件](#启动前先核对系统)，换兼容系统或在目标机上重新构建；不要替换系统库或靠软链接改库名。
- **三个文件都正常列出了依赖：** 这不验证显示连接，也不会创建 OpenGL 上下文。请[用同一终端分别检查这两项](#分别检查-x11-连接与-opengl)。

### 分别检查 X11 连接与 OpenGL

用运行 `./start` 的**同一个终端和用户**执行。需要 `xdpyinfo` 和 `glxinfo`，但不会启动 KernelShark，也不读你的记录。如果提示 `command not found`，说明缺少相应工具，不能据此判断图形环境有故障。

```bash
printf 'DISPLAY=%s\n' "${DISPLAY:-<unset>}"
xdpyinfo >/dev/null && printf '%s\n' 'X11 display is reachable.' && glxinfo -B
```

| 看到什么 | 下一步 |
| --- | --- |
| `DISPLAY=<unset>`、`unable to open display` 或权限错误 | 还没验证 X11 连接。回到图形桌面打开终端，用普通用户重试；不要猜显示编号或放宽 X server 的访问权限。无桌面的机器可[直接转成 HTML](#不用启动桌面也能生成-html)。 |
| 出现 `X11 display is reachable.`，随后报 GLX visual 或 context 错误 | 显示服务可连接，但这次 GLX 检查没有拿到可用的 OpenGL 上下文。要看输出，不能只看退出码：`glxinfo` 可能打印错误却返回 `0`。先查图形环境；换 trace 文件不会改变这项检查。 |
| 出现 `X11 display is reachable.`，随后有 OpenGL 渲染器和版本信息，没有 GLX 报错 | 这些检查在当前终端通过，但还没加载随包的 Qt 插件，也没测试 KernelShark。若随包示例仍打不开，[保存启动日志](#保存启动日志)。 |

### 保存启动日志

窗口一直没打开时，在终端用随包示例复现，不必带上自己的记录。命令会在终端显示错误，并把日志写到 `Startup log:` 打印的新文件。Qt 插件诊断只对这次演示启动生效。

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

如果没有 `Starting bundled demo`，先按启动器或配置报错处理，不用查 Qt。如果出现了，再找后面第一条具体错误：例如通用的 `xcb` 报错之前可能已经指出缺少哪个库，或提示连不上显示服务。如果演示打开了，正常关闭窗口即可。日志可能含本机路径，分享前先检查。

### 不用现有配置重试

在解压目录里用空配置重试一次，不必编辑自己的配置。关闭 KernelShark 后会删除临时文件：

```bash
(
    set -e
    temp_config=$(mktemp)
    trap 'rm -- "$temp_config"' EXIT
    ./start --config "$temp_config" --no-preset Demo/trace.dat
)
```

如果只有用空配置才能打开示例，先检查平时使用的配置，再试自己的记录。这一步只排除 FuncGraph 的预设和默认配置，不会重置 KernelShark 保存的窗口设置。

### 窗口打开之后

| 现象 | 下一步 |
| --- | --- |
| 提示 `Ignoring incompatible FuncGraph plugin`，或混用不同构建的文件后找不到 FuncGraph 工具 | 把同一版本的完整压缩包解压到新目录。如果是自己编译的，请同时重建界面和插件。 |
| 普通示例能打开，但内联演示缺少源码 | 检查终端错误、`addr2line` 和 `python3` 能否导入 `pyelftools`，并确认 `Demo/Inline` 随包完整解压。 |
| 内联切片看起来像重复调用 | [核对原始入口事件](#看起来有重复调用时怎么核对)，不要数切片标签。 |
| 选中 Events 行时，时间轴或标记意外移动 | [取消 **Move timeline**，只在需要时定位事件](#浏览事件时保留-ab-标记)。这不会关闭 **Follow visible timeline**。 |
| 已复制的事件搜不到 | [核对搜索列、时间单位和当前筛选](#用复制的信息找回事件)。 |
| HTML 没打开原先选中的调用，或切片看不到 | [区分显示隐藏和导出裁剪](#html-没显示选中的切片)。 |
| Events 没有匹配行，或时间轴没有完整调用 | [核对该任务实际录到了什么](#核对该任务实际录到了什么)。列表为空和调用不完整是两种现象。 |

#### 核对该任务实际录到了什么

1. **先排除显示筛选。** 在 Events 中选 **All time**，只取消时间限制；有多个流时，选 **All streams**，查看所有已加载的缓冲区。如果还是找不到记录，[核对 Events 的其他筛选](#练习一让-events-跟随时间轴)。Events 的 **Clear filters** 不会重置原生筛选，后者要在主菜单 **Filter** 里另行检查。
2. **按任务的 PID 和记录流查函数事件。** 打开 **Find events**，选择 **Event** 列和 **contains**，分别搜索 `funcgraph_entry`（或 `fgraph_retaddr_entry`）和 `funcgraph_exit`。核对匹配行的 PID 和记录流，不要只看任务名。只有入口、没有匹配的返回，就不是一次完整调用；同时看到两种事件，也不代表它们能配成一对。任务选择器的 **Function events only** 只要求录到函数入口，并不要求能还原完整调用。只有调度事件时，仍可能有 Off-CPU 等待，但这些事件不能生成函数切片。
3. **重新采集前先看记录覆盖情况。** 对当前时间轴任务打开 **View → Recording coverage…**，查看是否还原出完整调用和等待，以及是否有无法配对、无法解码或已知的事件丢失。确认筛选没有隐藏记录后，若仍找不到函数事件，再核对采集时的 tracer、任务和 CPU 过滤条件，以及缓冲区。没录到，不等于函数没执行。

不用重新采集也能对照：运行 `./start --empty-task-demo`，PID 7 有函数入口，但没有完整调用；点 **Try PID 42**，就能在同一份记录里看到另一个任务的完整调用。没有图形会话时，可以[按 PID 核对同一份样例的原始事件](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.cn.md#按-pid-核对函数入口返回和调度切换)。

想继续练习时，在 Events、Call Tree 或时间轴按 `?` 查看当前区域的快捷键；按 `Ctrl+Shift+P` 搜索操作。更多菜单、预设和构建选项见[桌面集成参考](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark)。

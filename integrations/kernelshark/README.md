# Analyze with FuncGraph from KernelShark / 从 KernelShark 打开 FuncGraph

Open a trace-cmd `trace.dat` in KernelShark to inspect function calls and jump to source alongside the CPU/task plots and event list. Use the [browser report](../../docs/raw-input.md#quick-start) to share an offline HTML file or compare recordings.

在 KernelShark 里直接打开 trace-cmd 的 `trace.dat`，看调用树、跳转源码，和 CPU／任务图、事件列表联动。要分享离线 HTML 或对比两次记录，用[浏览器报告](../../docs/raw-input.cn.md#使用方法)。两个入口都读同一份 `trace.dat`，不需要转换。

**First run / 第一次使用：** Start with the short [desktop walkthrough](preview-guide.en.md) or [桌面上手指南](preview-guide.md). Both are included in the archive and cover the sample, Events time range, and inline source. This document is the detailed integration reference.

## Local demo / 本机体验版

**Use a release build / 使用发布包：** On Linux x86_64, download
`FuncGraph-Desktop-Preview-linux-x86_64.tar.gz` from [Releases](https://github.com/pengdonglin137/FuncGraph/releases/latest),
extract it, and run `./start` from `FuncGraph-Desktop-Preview`. `./start --app --check-launch`
checks the launch files but does not start Qt; run `./start --app` to diagnose runtime errors.
The archive ships KernelShark, its plugins, and a raw decoder. The repository's portable build targets **Ubuntu 22.04 and 24.04 x86_64**; older downloads can have different requirements. [Check whether your copy bundles Qt](preview-guide.en.md#check-whether-your-archive-bundles-qt) and [whether its decoder is static](preview-guide.en.md#tell-the-desktop-viewer-and-static-decoder-apart).

在 Linux x86_64 上，从发行页下载上面的桌面包，解压后进入 `FuncGraph-Desktop-Preview`，运行
`./start`。`./start --app --check-launch` 只检查启动文件，不启动 Qt；运行时错误请用 `./start --app` 检查。桌面包包含 KernelShark、插件和 raw 解码器。仓库的可移植构建面向 **Ubuntu 22.04 和 24.04 x86_64**，旧版下载包的要求可能不同。可以[检查手头的包是否自带 Qt](preview-guide.md#检查手头的包是否自带-qt)、[解码器是否为静态程序](preview-guide.md#区分桌面程序和静态解码器)。

**Build a runnable preview / 构建可运行的体验包：** From a prepared Git checkout, run
`bash integrations/kernelshark/package.sh --build [output-directory]`. It writes a `.tar.gz` and a SHA-256
checksum (default: `dist/`). Unpack it and run `./start` to open the synthetic recording in the
native Timeline, or open `离线交互报告.html` in a browser. Use `./start /path/to/trace.dat` for your
own recording. The preview does not install anything or contain a recording from the build machine.
It bundles Qt and other desktop libraries from the build machine by default. Test compatibility on the machines where it will run.
Before distributing the archive externally, include the matching third-party source and license materials.
If the packaged decoder check fails, follow [the private decoder build and packaging steps](#package-with-the-private-decoder--使用私有解码库打包). Installing the private libraries alone does not change an existing KernelShark build.

在准备好的 Git 仓库中运行 `bash integrations/kernelshark/package.sh --build [输出目录]`，默认在 `dist/`
生成压缩包和校验文件。解压后运行 `./start` 可直接看合成记录，也可用浏览器打开
`离线交互报告.html`。用 `./start /path/to/trace.dat` 打开自己的记录。无需安装应用，也不包含构建机的实采数据。默认打包构建环境的 Qt 等桌面库，请在目标系统上验证兼容性。
若包内解码器自检失败，按[私有解码库构建和打包步骤](#package-with-the-private-decoder--使用私有解码库打包)操作。只安装私有库，不会改变已有 KernelShark 构建链接的库。

**Inline-source demo / 内联源码演示：** Open **FuncGraph 内联演示** on the prepared desktop or run `./start --inline-demo` in the unpacked Linux x86_64 preview. It opens `read_value` and its caller source. Click **Source → Inline tracks** (under **More** in a narrow pane), then click `prepare` or `decode` to jump back to that frame's source. The trace is synthetic, but the source and inline chain are resolved from the included DWARF. It does not need a kernel image, recording permissions, or your usual presets. Building the x86_64 package uses GCC and GNU binutils to produce this fixture. Running the inline demo only needs `addr2line` (binutils) and Python `pyelftools` in addition to the regular desktop runtime.

在准备好的桌面双击 **FuncGraph 内联演示**，或在 Linux x86_64 解包目录运行 `./start --inline-demo`。启动后已选中 `read_value` 并显示调用处源码。点 **Source → Inline tracks**（窄栏在 **More** 中），再点 `prepare` 或 `decode` 切片，就能回到对应源码行。它使用合成 trace 和真实 DWARF，不需要内核镜像、采集权限或本机 preset。打包时用 GCC 和 GNU binutils 生成样例；试用时无需编译，只需在桌面基础依赖之外提供 `addr2line`（binutils）和 Python `pyelftools`。

To build and open the fixture from a built x86-64 checkout (requires GCC and GNU binutils):

```bash
python3 integrations/kernelshark/demo/inline-demo.py build build/inline-demo
python3 integrations/kernelshark/demo/inline-demo.py launch build/inline-demo --checkout "$PWD"
```

## Start KernelShark / 启动 KernelShark

After the [one-time build](#build-the-bundled-ui--构建仓库自带的界面), run these commands from the FuncGraph checkout in a graphical session:

在图形桌面环境中，[构建一次](#build-the-bundled-ui--构建仓库自带的界面)后，从 FuncGraph 仓库运行：

```bash
./fgreport kernelshark /path/to/trace.dat
./fgreport kernelshark /path/to/ftrace.txt
./fgreport kernelshark -p my-kernel /path/to/trace.dat
./fgreport kernelshark
./fgreport kernelshark --restore-last-session
./fgreport kernelshark --session /path/to/workspace.json
```

This opens the native UI without generating HTML or requiring `sudo`. With no path, the start page lets you choose a recent recording, open a file (`Ctrl+O`), or restore a session. To open a local recording directly, pass `trace.dat` explicitly. Use `--restore-last-session` to skip the start page and reopen the workspace; if there is no saved session, the start page stays open.

启动不生成 HTML，也不需要 `sudo`。不传文件时进入启动页，可选最近的记录、按 `Ctrl+O` 打开文件，或恢复上次会话。要直接打开当前目录的文件，请显式传入 `trace.dat`。想跳过启动页直接恢复工作区，传 `--restore-last-session`；没有保存过会话时仍可从启动页选文件。

### Open ftrace text / 打开 ftrace 文本

In a desktop build that includes the text reader, use `fgreport kernelshark ftrace.txt` or **File → Open** (`Ctrl+O`). It reads uncompressed `fgcapture` function-graph text with `funcgraph-abstime`, `funcgraph-cpu`, and `funcgraph-proc`, and timestamped event text from ftrace or `trace-cmd report`. The native plots and Events table use the recorded time, CPU, PID, and event type; the Info column preserves the original line. Lines without a recognized timestamp, CPU, and task/PID are skipped. The importer adds no runtime dependencies and does not convert the file to `.dat`.

用包含文本读取器的桌面构建运行 `fgreport kernelshark ftrace.txt`，或在 **File → Open**（`Ctrl+O`）中选择文件。支持未压缩的 `fgcapture` 函数图文本（带 `funcgraph-abstime`、`funcgraph-cpu`、`funcgraph-proc` 列）以及 ftrace 或 `trace-cmd report` 输出的带时间戳事件文本。原生图和 Events 表使用记录中的时间、CPU、PID、事件类型，Info 列保留原始行。缺少可识别的时间戳、CPU 或任务/PID 的行会跳过。不增加运行时依赖，也不转换成 `.dat`。

For text with recognizable function-graph calls, right-click a task and choose **Expand FuncGraph Timeline**, or use **Tools → FuncGraph Call Tree**. Text and `.dat` use the same FuncGraph lanes, colors, and details. With `sched_switch` and the relevant wakeup events, the desktop can also show off-CPU waits, wakeup links, and CPU Activity from text. **Events** counts use the records and names present in the file. The HTML report action accepts `fgcapture` graph-column text; other layouts, such as `trace-cmd report` output, can be browsed natively. Use `fgreport --open ftrace.txt` for function-graph text without timestamps.

如果文本包含可识别的函数图，右键任务选择 **Expand FuncGraph Timeline**，或用 **Tools → FuncGraph Call Tree** 查看调用树。文本和 `.dat` 共用 FuncGraph 的轨道、配色和详情；有 `sched_switch` 和对应的唤醒事件时，文本也能显示 Off-CPU 等待、唤醒跳转和 CPU Activity。**Events** 按文件里实际保留的记录和名称计数。HTML 报告入口支持 `fgcapture` 函数图列格式；`trace-cmd report` 等其他文本布局可在桌面直接浏览。无时间戳的函数图文本可用 `fgreport --open ftrace.txt` 查看。

同一文本可混用 `sched_switch`、`sched:sched_switch` 和 `sched/sched_switch` 等调度事件名称。调度分析会识别这些写法，**Events** 仍保留原始名称和各自的计数。 / Scheduling analysis recognizes mixed spellings such as `sched_switch`, `sched:sched_switch`, and `sched/sched_switch` in a single text stream. **Events** keeps the recorded names and their separate counts.

函数图列截断的任务名（如 `fgcaptu`），可用同一 PID 的 `sched_switch` 或唤醒事件中唯一匹配的长名称补全（如 `fgcapture.sh`）。没有匹配或匹配结果有冲突时，保留原名；**Info** 始终显示原始行。 / For a task name truncated in the function-graph column, the desktop uses a matching longer name from a switch or wake event for the same PID only if the match is unambiguous. **Info** always shows the original line.

文本中的 `LOST … EVENTS` 和 `EVENTS DROPPED` 在同一 CPU 的下一条带时间戳的记录前显示为 `missed_events`；这个位置不是丢失发生的实际时刻。调用和等待不会跨过缺口配对。若该 CPU 没有后续记录，**Coverage** 会报告未定位的标记，而不创建事件。文件头报告的缓冲区覆盖也单独列出，不与标记累加。 / Text loss markers appear as `missed_events` just before the next timestamped record on the same CPU. This marks a gap, not its exact time. Calls and waits do not pair across it. **Coverage** reports unplaced markers and header-reported ring buffer overwrites separately, without inventing events or adding the counts together.

**Coverage** 显示文本声明的时钟。若声明 `clock=local` 或时钟声明冲突，等待详情不会把跨 CPU 的时间差当作已验证的耗时；同 CPU 的阶段仍显示耗时，原始事件和跳转不变。 / **Coverage** shows the declared text clock. With `clock=local` or conflicting clock declarations, wait details label cross-CPU durations as unverified while preserving same-CPU durations and event navigation.

**Events → Latency** shows the flags printed in the text. If they don't identify the execution context of a function call, FuncGraph can use a known parent context, a recognized interrupt handler, or a timestamped IRQ marker on the same CPU. Inferred contexts are labeled in slice details and tooltips; calls without enough evidence keep their function color.

**Events → Latency** 显示文本里原本打印的标志。如果标志无法确定函数的执行上下文，FuncGraph 会参考已知的父调用上下文、可识别的中断处理函数，或同一 CPU 上带时间戳的 IRQ 边界。切片详情和悬浮提示会标明推断结果；证据不足时仍按函数着色。

To compare text against the same `.dat` recording, export with `trace-cmd report -t trace.dat > trace.txt` to retain full timestamp precision. The importer does not reconstruct missing fields or timestamp digits. A printed leaf uses the reported duration and has only one navigable event; it does not contribute a separate return to event counts. Keep `.dat` when you need the original event fields, distinct entry/return records, or other binary-only KernelShark plugins.

要和同次录制的 `.dat` 对照，可用 `trace-cmd report -t trace.dat > trace.txt` 保留完整的时间戳精度。导入器不会补造未打印的字段或时间戳位数。折叠成一行的叶子调用按打印的耗时绘制，只能跳到这一条原始事件，不会额外计入返回事件。需要原始事件字段、独立的入口/返回记录，或依赖二进制格式的其他 KernelShark 插件时，仍请保留 `.dat`。

If a leaf ends after the last event timestamp, the timeline still includes its full duration without adding an Events row. / 如果叶子的结束时间晚于最后一条原始事件，时间轴仍会保留完整耗时，但 **Events** 不会多出一行。

If launch prints `Ignoring incompatible FuncGraph plugin`, KernelShark can still open the recording, but FuncGraph's Timeline and details are unavailable. Run `bash integrations/kernelshark/build.sh` from the checkout to rebuild the GUI and plugin together, then reopen the recording. Do not reuse a plugin `.so` from another build.

如果启动时提示 `Ignoring incompatible FuncGraph plugin`，仍可打开记录，但 FuncGraph 的时间轴与详情不可用。请在仓库里执行 `bash integrations/kernelshark/build.sh`，一起重建界面和插件后再打开记录，不要从其他构建目录复制插件 `.so`。

Use **File → Sessions → Export Session** to name a workspace. To reopen it, choose **Open Saved Session…** on the start page or under **File → Sessions**, or pass `--session FILE` at launch. A session refers to the original recordings by absolute path; it does not contain their data. See [Resume or share an analysis](preview-guide.en.md#resume-or-share-an-analysis) for recovery after a recording moves and for browser-only handoff.

用 **File → Sessions → Export Session** 保存命名工作区。下次可在启动页或 **File → Sessions** 中点击 **Open Saved Session…** 重新打开，也可以启动时传入 `--session FILE`。会话引用原始记录的绝对路径，不包含记录数据。记录移动后怎么恢复、怎样发给只用浏览器的同事，见[续看分析或发给同事](preview-guide.md#续看分析或发给同事)。

### Bundled KernelShark is unavailable

This error means `fgreport` could not find a usable desktop build. It stops before reading the recording, so don't re-record or convert the `.dat` to fix it. If you have the extracted desktop archive, try `./start` from that directory first; this does not use the `fgreport` on `PATH` or require registration.

此错误表示 `fgreport` 没找到可用的桌面构建，此时还没读取记录，不用重采或转换 `.dat`。如果已经解压了桌面包，先在解压目录用 `./start` 打开示例；它不走 `PATH` 上的 `fgreport`，也不需要注册。

If the error gives a more specific reason, [match its wording to the fix](preview-guide.en.md#read-the-installed-fgreport-error). 如果报错后面还写了具体原因，可[按原文选处理办法](preview-guide.md#按已安装的-fgreport-报错排查)。

| What you have / 当前环境 | How to open the recording / 打开记录 |
| --- | --- |
| Extracted desktop archive / 已解压桌面包 | From `FuncGraph-Desktop-Preview`, run `./start --no-preset -- "/path/to/trace.dat"`. No registration needed; [registration](preview-guide.en.md#use-an-installed-fgreport-from-any-directory) is only for launching through an installed `fgreport`. / 在解压目录运行该命令，无需注册；想从已安装的 `fgreport` 启动才需要[注册](preview-guide.md#从任意目录用已安装的-fgreport-打开)。 |
| Desktop-enabled Linux x86_64 release wheel / 含桌面程序的 Linux x86_64 发布 wheel | `fgreport kernelshark "/path/to/trace.dat"` |
| Built checkout / 已构建的仓库 | From the checkout root, run `./fgreport kernelshark "/path/to/trace.dat"`. / 在仓库根目录运行，注意 `./`。 |
| Installed `fgreport`, with a build in another directory / 命令已安装、构建在另一目录 | Run `fgreport kernelshark --checkout "/path/to/FuncGraph" "/path/to/trace.dat"`. / `--checkout` 指向仓库根目录，不是 `build/kernelshark/`。 |
| Wheel without the desktop, or unsure / wheel 不带桌面，或不确定 | [Check the wheel contents](#check-which-wheel-you-have--核对-wheel-内容). If it does not bundle KernelShark, use the [standalone archive](#local-demo--本机体验版) or generate a [browser report](../../docs/raw-input.md#quick-start). / 先核对 wheel 内容。不带 KernelShark 时，可用独立桌面包或生成[浏览器报告](../../docs/raw-input.cn.md#使用方法)。 |

If the message only says `Run ./fgreport kernelshark from a built checkout`, it doesn't tell you what your wheel includes. To check the installed launcher, run these from any directory:

如果报错只提示 `Run ./fgreport kernelshark from a built checkout`，不能据此判断 wheel 里有什么。要检查已安装的启动器，在任意目录运行：

```bash
command -v fgreport
fgreport kernelshark --check-launch
```

If `fgreport` is not found or reports `unrecognized arguments: --check-launch`, use the archive's `./start` instead. For an installed command, check that the path printed by `command -v` belongs to the intended environment. A silent pass may come from a registered bundle; [test the wheel alone](#check-only-the-installed-desktop--只检查当前安装自带的桌面) to tell the difference.

如果找不到 `fgreport`，或提示 `unrecognized arguments: --check-launch`，直接用桌面包里的 `./start`。要使用已安装的命令，先核对 `command -v` 输出的路径是不是预期环境里的。预检无输出地通过，也可能只是找到了已注册的桌面包；可[单独检查当前安装](#check-only-the-installed-desktop--只检查当前安装自带的桌面)。

Only if you already have a source checkout, run these from its root to compare with the installed command. The first uses the checkout's launcher; the second asks the installed launcher to use that checkout for one run:

只有已经有源码仓库时，才在仓库根目录做以下对照。第一条用仓库自己的启动器；第二条让已安装的启动器仅在本次使用这个仓库：

```bash
./fgreport kernelshark --check-launch
fgreport kernelshark --checkout "$PWD" --check-launch
```

| Check result | Next step |
| --- | --- |
| `./fgreport` passes, but the installed command does not | Use `./fgreport`; there is no need to rebuild. Use `--checkout` only if that explicit check also passes. If the wheel has no desktop runtime, you can [register the checkout](#application-menu--应用菜单) as the default. Registration won't override an incomplete runtime in the wheel. |
| The checkout check says `Build it first` | [Build or rebuild the desktop UI](#build-the-bundled-ui--构建仓库自带的界面). |
| The check passes silently but no window opens | `--check-launch` does not start Qt or test shared libraries, the display, plugin loading, or trace reading. Check the [runtime and display errors](preview-guide.en.md#if-something-does-not-start). |

| 检查结果 | 下一步 |
| --- | --- |
| `./fgreport` 通过，已安装的命令失败 | 用 `./fgreport`，不用重编。只有显式指定仓库的预检也通过时，才用 `--checkout`。如果 wheel 不带桌面运行时，也可[注册此仓库](#application-menu--应用菜单)作为默认构建；注册不会覆盖 wheel 内不完整的运行时。 |
| 仓库版检查提示 `Build it first` | [构建或重建桌面界面](#build-the-bundled-ui--构建仓库自带的界面)。 |
| 检查通过但打不开窗口 | `--check-launch` 不启动 Qt，也不检查共享库、显示环境、插件加载或记录读取。请看[运行依赖和显示环境](preview-guide.md#启动失败时先看哪里)。 |

Relative trace paths are resolved from your current directory, not from `--checkout`. 记录的相对路径以执行命令时所在的目录为准，不是 `--checkout` 指定的目录。

#### Check which wheel you have / 核对 wheel 内容

The `linux_x86_64.whl` suffix identifies the platform, not the contents. For example, the published v0.9.14 x86_64 wheel contains uftrace but not the KernelShark runtime. Replace `<version>` with the version in your downloaded filename to check the wheel without installing it:

`linux_x86_64.whl` 后缀只表示平台，不代表包里一定有桌面程序。例如，已发布的 v0.9.14 x86_64 wheel 带 uftrace，不带 KernelShark。把 `<version>` 换成下载文件的版本号，无需安装即可检查：

```bash
wheel="./funcgraph-<version>-py3-none-linux_x86_64.whl"
python3 - "$wheel" <<'PY'
import sys
from zipfile import BadZipFile, ZipFile

try:
    with ZipFile(sys.argv[1]) as wheel:
        files = {item.filename for item in wheel.infolist() if item.file_size}
except (OSError, BadZipFile) as error:
    sys.exit(f"Cannot read wheel: {error}")
for path in ("bin/kernelshark", "lib/plugin-funcgraph.so"):
    if f"fglib/_native/kernelshark/{path}" not in files:
        sys.exit(f"Missing desktop file: {path}")
print("Found KernelShark and its FuncGraph plugin")
PY
```

`Missing desktop file` means the wheel cannot launch its own desktop. Use the [standalone archive](#local-demo--本机体验版) instead. `Cannot read wheel` means the check could not inspect the file: check the path and the download's checksum before trying again. `Found KernelShark and its FuncGraph plugin` checks only those two entries; it does not test Qt, shared-library dependencies, or the display.

`Missing desktop file` 表示这个 wheel 不能启动自带的桌面程序，请改用[独立桌面包](#local-demo--本机体验版)。`Cannot read wheel` 表示无法检查文件，先核对路径和下载校验和。`Found KernelShark and its FuncGraph plugin` 只确认主程序和插件这两项，不验证 Qt、共享库依赖或显示环境。

Already installed in a virtual environment? Activate it and check that `fgreport` is in its `bin/` directory. `-I` keeps a checkout in your current directory or `PYTHONPATH` from shadowing the installed package:

已经装在虚拟环境里？先激活它，确认 `fgreport` 位于该环境的 `bin/` 下。`-I` 避免当前目录或 `PYTHONPATH` 里的源码仓库盖过已安装的包：

```bash
command -v fgreport
python3 -I -m pip show -f funcgraph
```

In `Files:`, look for both `bin/kernelshark` and `lib/plugin-funcgraph.so` under `fglib/_native/kernelshark/`. If either is absent from the file list, use the extracted archive's `./start`. If pip says `Package(s) not found` or cannot list the files, check the environment or inspect the downloaded wheel instead. For a `pip install --user` installation, run the check outside the checkout and omit `-I`, which also ignores the user site.

在 `Files:` 清单中，检查 `fglib/_native/kernelshark/` 下是否同时有 `bin/kernelshark` 和 `lib/plugin-funcgraph.so`。缺少任意一项，就用解压后的 `./start`。如果 pip 提示 `Package(s) not found` 或读不到文件清单，先检查环境，或直接检查下载的 wheel。如果是 `pip install --user` 安装，请离开源码仓库再检查，并去掉 `-I`，因为它也会忽略用户安装目录。

#### Check only the installed desktop / 只检查当前安装自带的桌面

A plain `fgreport kernelshark --check-launch` can pass by finding a registered archive or checkout. To check a wheel installation without using that registration, activate its virtual environment and run this in Bash. The command uses the launcher from that environment, an empty temporary `XDG_DATA_HOME`, and ignores `FG_CONFIG` and `PYTHONPATH` for this check only. It does not unregister anything or edit your settings.

直接运行 `fgreport kernelshark --check-launch`，可能因找到已注册的桌面包或仓库构建而通过。要只检查 wheel 自带的桌面，请先激活安装它的虚拟环境，再用 Bash 运行下面的命令。它直接调用该环境里的启动器，临时使用空的 `XDG_DATA_HOME` 并忽略 `FG_CONFIG` 和 `PYTHONPATH`，不会取消注册或改写配置。

```bash
(
  set -eu
  launcher="${VIRTUAL_ENV:?Activate the FuncGraph virtual environment first}/bin/fgreport"
  data_home=$(mktemp -d /tmp/funcgraph-check.XXXXXX)
  trap 'rmdir -- "$data_home"' EXIT
  env -u FG_CONFIG -u PYTHONPATH XDG_DATA_HOME="$data_home" \
      "$launcher" kernelshark --check-launch
  printf '%s\n' 'Found KernelShark launch files in this installation'
)
```

| Check result / 检查结果 | Next step / 下一步 |
| --- | --- |
| `bad interpreter` or `cannot execute: required file not found` even though `fgreport` exists / 启动器文件存在却报这些错 | Check the first line with `head -n 1 "$VIRTUAL_ENV/bin/fgreport"`. If its Python path no longer exists because the environment moved, or the path contains spaces and is cut off in the error, create a new virtual environment at a path without spaces and reinstall there. The archive's `./start` does not use this launcher. / 如果环境移动后第一行还指向旧的 Python，或报错中的解释器路径在空格处被截断，请在不含空格的路径新建环境并重装。也可直接用独立桌面包里的 `./start`。 |
| `The Python wheel does not include KernelShark` | Use the archive's `./start`, or install a verified desktop wheel. If the ordinary check passed for this launcher, it found a registered build, not a desktop in the wheel. / 用桌面包的 `./start`，或安装已核对的桌面 wheel。若同一启动器的普通检查通过，用的是已注册的构建，不是 wheel 自带的桌面。 |
| `its KernelShark runtime is incomplete` | Reinstall from a wheel that contains both desktop files, then rerun the check. / 从包含主程序和插件的 wheel 重新安装，再检查。 |
| `Found KernelShark launch files in this installation` | The executable and plugin file were found. Test runtime loading separately: in a graphical session, run `"$VIRTUAL_ENV/bin/fgreport" kernelshark "/path/to/trace.dat"`. / 已找到可执行程序和插件文件。还需在图形会话中运行该命令打开记录，确认运行库和插件能加载。 |

#### Replace a wheel with the same version / 替换同版本的 wheel

If pip says `already installed with the same version`, the old files may still be in use. The version can be identical even when one wheel bundles KernelShark and another does not. After [checking that the new wheel contains KernelShark](#check-which-wheel-you-have--核对-wheel-内容), either install it in a fresh virtual environment or replace the package in your active FuncGraph virtual environment. Replace the filename below with the verified download:

如果 pip 提示 `already installed with the same version`，环境中可能仍是旧包。同一版本号的两个 wheel 不一定都带 KernelShark。[确认新 wheel 包含 KernelShark](#check-which-wheel-you-have--核对-wheel-内容)后，可以新建虚拟环境安装，也可以在已激活的 FuncGraph 虚拟环境里替换旧包。把下面的路径改成已核对的文件：

```bash
wheel="./funcgraph-<version>-py3-none-linux_x86_64.whl"
python3 -I -m pip install --no-index --no-deps --force-reinstall "$wheel" &&
  python3 -I -m pip show -f funcgraph
```

The file listing should include both desktop entries above. This reinstalls only FuncGraph from the local file; it leaves other Python packages alone. Then [check the installed desktop without using a registered build](#check-only-the-installed-desktop--只检查当前安装自带的桌面) and open a recording.

清单应包含前面提到的两个桌面文件。这个步骤只从本地文件重装 FuncGraph，不改动环境里的其他 Python 包。然后[检查当前安装自带的桌面](#check-only-the-installed-desktop--只检查当前安装自带的桌面)，再打开一份记录。

### Capture and open / 采集后直接打开

To record locally and inspect immediately, run this from the same checkout as your desktop user:

如果是在本机采集并马上分析，可以用桌面用户从同一仓库运行：

```bash
./fgcapture --raw --open-kernelshark -d 2 -o sched.dat
```

Do not add `sudo` in front. The command checks the KernelShark build and any explicit config path before requesting elevation. If the check fails, fix the reported problem or omit `--open-kernelshark` to record only. Only capture needs elevation, including any command after `--`. On success, KernelShark opens as your desktop user and uses your usual preset. The recording stays on disk; this does not generate HTML.

不要在命令前加 `sudo`。命令会先检查 KernelShark 是否已构建、显式指定的配置文件是否可读。若检查失败，可按提示修复，或去掉 `--open-kernelshark` 只采集。只有采集会提权，包括 `--` 后指定的命令；采集成功后，KernelShark 以桌面用户身份打开，沿用该用户的预设。记录保留在磁盘上，不生成 HTML。

### Application menu / 应用菜单

After installing the [build dependencies](#build-the-bundled-ui--构建仓库自带的界面), run this once from the checkout as your desktop user (no `sudo`). It builds the UI, then adds it to the application menu.

安装[构建依赖](#build-the-bundled-ui--构建仓库自带的界面)后，用当前桌面用户在仓库运行一次，不需要 `sudo`。界面构建成功后会添加应用菜单入口。

```bash
bash integrations/kernelshark/build.sh build-desktop
```

If you have already built the UI, register or update the menu entry without rebuilding. / 如果已构建界面，可直接注册或更新菜单入口，无需重新编译：

```bash
./fgreport kernelshark --install-desktop
```

If your active Python environment already contains a desktop-enabled wheel, use `fgreport kernelshark --install-desktop` instead. This adds a shortcut to the installed program without changing any existing external-build registration. Neither command requires `sudo`.

如果当前 Python 环境已安装带桌面程序的 wheel，改用 `fgreport kernelshark --install-desktop`。它会为已安装的程序添加快捷方式，不修改已有的外部构建注册。两条命令都不需要 `sudo`。

- **Reopen a recording:** search for **KernelShark (FuncGraph)** in the application menu. The newest entry in **Recent traces** has keyboard focus. Press `Enter` to open it, use `↑` / `↓` to pick another, or double-click any recording. With no history, **Open Trace File…** has focus; `Ctrl+O` always opens the file chooser. The list shows each recording's directory below its name; hover for the full path.
- **Resume analysis:** on the start page, use **Restore Last Session** or **Open Saved Session…**. On desktops that show app actions, right-click **KernelShark (FuncGraph)** to restore the last session directly.
- **Open a file you already have:** in the file manager, right-click it and choose **Open With → KernelShark (FuncGraph)**. This needs `update-mime-database` and `update-desktop-database` (`shared-mime-info` and `desktop-file-utils` on Debian/Ubuntu); without them the application menu still works.

- **回看记录**：在应用菜单搜索 **KernelShark (FuncGraph)**。启动页默认聚焦 **Recent traces** 的最新记录，按 `Enter` 打开，或用 `↑` / `↓` 选另一条；也可双击。没有历史时焦点在 **Open Trace File…**，也可随时按 `Ctrl+O` 选文件。记录名下方显示目录，悬停可看完整路径。
- **继续分析**：在启动页点击 **Restore Last Session**，或用 **Open Saved Session…** 选择已保存的会话。如果桌面支持应用快捷操作，右键 **KernelShark (FuncGraph)** 可直接恢复上次会话。
- **打开手头的文件**：在文件管理器右键选择 **打开方式 → KernelShark (FuncGraph)**。需要 `update-mime-database` 和 `update-desktop-database`（Debian/Ubuntu 上对应 `shared-mime-info` 和 `desktop-file-utils`）；缺少时仍可从应用菜单启动。

Setup only affects your account. It recognizes trace-cmd recordings by their file signature, not by suffix, and does not change generic `.dat` associations or write default application preferences. A registered checkout is the fallback for an installed `fgreport` without its own desktop runtime. Add `-p NAME` when registering to pin a preset for the shortcut only. Register again after moving the checkout. Use `fgreport kernelshark --uninstall-desktop` (or the checkout's `./fgreport`) to remove the desktop entries and forget the checkout.

设置只对当前用户生效。识别依据是 trace-cmd 文件头，不是扩展名；不会接管普通 `.dat`，也不会写入默认应用设置。已安装的 `fgreport` 没有自带的桌面运行时时，才会使用注册的仓库。注册时加 `-p NAME` 仅为桌面快捷方式固定预设。移动仓库后请重新注册。运行 `fgreport kernelshark --uninstall-desktop`（或仓库的 `./fgreport`）可移除桌面入口并清除仓库注册。

**Restore Last Session** on the start page reopens the recordings with the saved timeline range, A/B markers and Events view. Recordings collected into a named trace buffer can be reopened even if the top-level buffer is empty. It appears when a saved session is available and does not load anything until you choose it. Closing an empty window leaves the last session intact. You can also use **File → Sessions → Restore Last Session**.

有已保存的会话时，启动页会显示 **Restore Last Session**。点击后恢复上次的记录、时间范围、A/B 标记和 Events 视图，不会自动读取。即使记录只有命名缓冲区、主缓冲区没有事件，也能恢复。关闭空窗口不会覆盖上次会话。也可以用 **File → Sessions → Restore Last Session**。

The saved **Events** view also keeps **Move timeline**, whether **Find events** was open, and its selected column and match mode. The search text and results are not saved, and no scan starts on restore. / 会话也保留 **Events** 的时间轴移动开关、查找栏开合状态、查找列和匹配方式；不保存查询文本或结果，恢复时不会自动扫描。

The session also remembers whether CPU tracks were collapsed, the expanded **FuncGraph Timeline** task, its CPU and call depth filters, the inspected call or wait, and the active details tab. **Call Stack** and **Direct Calls** resume on the same page and at the same scroll position. Restoring the inspection does not replace the saved Events selection or change the time range. You can close the window before FuncGraph finishes indexing without losing the saved inspection. Older sessions without FuncGraph state restore only the native workspace.

会话也会记住 CPU 轨道是否已折叠、展开的 **FuncGraph Timeline** 任务、CPU 和调用深度筛选、正在检查的调用或等待，以及当时打开的详情子页。**Call Stack** 和 **Direct Calls** 会回到上次的页码和滚动位置。恢复详情不会改变原来的 Events 选中行或时间范围。即使 FuncGraph 尚未完成索引就关闭窗口，也不会丢失已经保存的详情。没有 FuncGraph 状态的旧会话仍可恢复原生工作区。

Use **File → Open Recent** to reopen a recording without restoring analysis state. It remembers up to eight successfully opened paths. Missing files are removed when selected; **Clear Recent Traces** clears the list without deleting recordings or the saved session.

**File → Open Recent** 只重开记录，不恢复分析状态，最多记住八个成功打开的路径。点到已不存在的文件会移除条目；**Clear Recent Traces** 只清列表，不会删除记录或已保存的会话。

The window title shows **FuncGraph**, the primary recording name and the number of additional files. Use **File → Copy Recording Path** to copy the full path of any loaded file. Files with the same name show their directories; multiple buffers from the same file appear once.

窗口标题显示 **FuncGraph**、主记录的文件名及额外记录数。用 **File → Copy Recording Path** 复制任一已加载记录的完整路径。同名文件会显示目录，同一文件中的多个缓冲区只列一次。

You can also drag one local trace-cmd recording from the file manager onto the start page or the timeline. This opens the recording instead of appending it, and never moves the original file. Use **File → Append Trace File** if you want to keep both recordings in the same workspace.

也可以从文件管理器把一份本地 trace-cmd 记录拖到启动页或时间轴。拖放会打开这份记录，不会追加，也不会移动原文件。想在同一工作区保留两份记录，请用 **File → Append Trace File**。

Opening, appending, and restoring a session read in the background. Fast reads skip the progress dialog; slower ones show an indeterminate indicator while the current workspace is protected from edits.

If a new recording cannot be read or has no events, the current workspace stays open. Appending keeps the current timeline range, Events filters, and original selections even when timestamps coincide across files. **File → Sessions** also saves and restores the exact A/B events and Events reading position, along with the CPU, event-type and captured time filters.

After appending, **FuncGraph Timeline** reindexes the selected task and restores its CPU and call depth filters, inspected call or wait, details tab, and **Call Stack** and **Direct Calls** reading positions. If **Events** was in front, it stays there. **Original events** and the links under **Related events** still point to the original recording.

A session references recordings on disk; it does not contain their data. If a recording is missing, has changed, cannot be opened, or no longer contains a referenced buffer, KernelShark reports the problem without replacing the current workspace. A session with no readable events or invalid plugin settings is also rejected before switching.

打开、追加和恢复会话都在后台读取。小记录不闪进度框；读取较慢时显示等待指示，并暂时锁定工作区，避免在数据切换时误操作。

打开另一份记录时，先检查文件缓冲区和事件。文件无法打开或不含事件时，保留当前时间窗、A/B 标记和 Events 筛选，不必重新找回分析位置。

追加记录时也保留这些状态和选中的原事件。若多份记录有相同时间戳，A/B 和选中行仍指向原记录中的事件；追加失败不会重建当前视图。

追加后，**FuncGraph Timeline** 重新索引当前任务，恢复其 CPU 和调用深度筛选、正在查看的调用或等待、详情子页，以及 **Call Stack** 和 **Direct Calls** 的阅读位置。如果当时在查看 **Events**，不会切走。**Original events** 和 **Related events** 中的链接仍指向原记录。

通过 **File → Sessions** 保存和恢复会话时，会保留 A/B 所指的原始事件、Events 的选中项和滚动位置，以及 CPU、事件类型和已捕获的时间筛选。

会话只保存记录文件的引用，不包含记录数据。恢复时如果文件缺失、变更、无法打开，或找不到指定的缓冲区，KernelShark 会提示原因并保留当前工作区。会话没有可读取事件或插件配置格式无效时，也不会切换工作区。

## Build the bundled UI / 构建仓库自带的界面

The optional desktop UI builds directly from [KernelShark 2.2.1 sources maintained in this repository](../../third_party/kernel-shark/FUNCGRAPH.md). No KernelShark submodule or patch step is needed. The UI and plugin are built under `build/kernelshark/`; the build does not run `sudo`, install system files, or add Qt to FuncGraph's Python package. Run `bash integrations/kernelshark/build.sh check` to check the desktop dependencies without compiling.

After migrating from the patch-based build, run the build again. `./fgreport kernelshark` and existing menu entries keep working with the rebuilt UI. The build ignores any old `third_party/kernelshark/` checkout.

The plugin defaults to an optimized `Release` build. For debugging, configure the plugin explicitly with `-DCMAKE_BUILD_TYPE=Debug`. 插件默认以 `Release` 构建；需要调试时，可以在配置插件时显式指定 `-DCMAKE_BUILD_TYPE=Debug`。

桌面版直接使用[仓库内维护的 KernelShark 2.2.1 源码](../../third_party/kernel-shark/FUNCGRAPH.md)，不再初始化 KernelShark 子模块或在构建时打补丁。`bash integrations/kernelshark/build.sh check` 只检查桌面构建依赖，不编译。旧版迁移后需要重跑构建；`./fgreport kernelshark` 和已注册的应用菜单用法不变。旧子模块目录 `third_party/kernelshark/` 可以保留，构建不再读取它。

If KernelShark reports `Ignoring incompatible FuncGraph plugin`, rebuild the GUI and plugin together with `bash integrations/kernelshark/build.sh`. Do not substitute a plugin from `build/kernelshark/plugin/` for the bundled `build/kernelshark/lib/plugin-funcgraph.so`. KernelShark can still open recordings without the incompatible plugin.

如果启动时提示 `Ignoring incompatible FuncGraph plugin`，请用 `bash integrations/kernelshark/build.sh` 一起重建 GUI 和插件。不要用 `build/kernelshark/plugin/` 下的旧产物替换 `build/kernelshark/lib/plugin-funcgraph.so`。插件不兼容时，KernelShark 的原生视图仍能打开记录。

Ubuntu 示例：先安装[原生解码库](../../docs/raw-input.cn.md#可选依赖)，再安装 KernelShark 的桌面构建依赖。若原生库装在私有路径，构建时按解码库的说明设置 `PKG_CONFIG_PATH`，并保留私有库目录供构建后的界面使用。

建议使用 [`third_party/build.sh`](../../third_party/build.sh) 构建的解码库。它修复了部分截断记录打开失败时的崩溃，并避免 **Events → Info** 扫描同一 CPU 的相邻记录时反复回读同一页。已安装的系统库不会被替换。

Build the private decoder with `third_party/build.sh` to make sequential **Info** searches faster without replacing system libraries. When switching decoder installations, rerun the desktop build with the matching `PKG_CONFIG_PATH`; no clean build is required.

```bash
sudo apt-get install cmake libjson-c-dev freeglut3-dev libxmu-dev libxi-dev qtbase5-dev fontconfig fonts-freefont-ttf
```

To build and register the application in one step, use [Application menu](#application-menu--应用菜单). To build without adding a desktop entry, use the commands below. / 构建并注册菜单请用[应用菜单](#application-menu--应用菜单)的一步命令；只构建、不修改菜单则运行：

```bash
bash integrations/kernelshark/build.sh
```

### Package with the private decoder / 使用私有解码库打包

To reproduce the release layout, use an Ubuntu x86_64 Git checkout with the [pinned decoder prerequisites](../../docs/raw-input.md#building-pinned-submodules) and the desktop build dependencies above. On Ubuntu 22.04, install `linux-headers-generic-hwe-22.04` if `linux-libc-dev` lacks `struct btf_enum64`; the build script picks up the installed HWE BTF header. A build on Ubuntu 24.04 may need a newer host runtime. On the **build** machine also install `patchelf` and the static libc, zlib, and zstd development archives.

要复现发布包，请在 Ubuntu x86_64 上使用 Git 仓库，安装[固定版本解码库的构建依赖](../../docs/raw-input.cn.md#使用固定版本-submodule)和上面的桌面构建依赖。Ubuntu 22.04 的 `linux-libc-dev` 若缺少 `struct btf_enum64`，安装 `linux-headers-generic-hwe-22.04` 即可，构建脚本会找到已安装的 HWE BTF 头文件。在 Ubuntu 24.04 构建的包可能需要更新的运行时。**构建机**还需安装 `patchelf` 和 libc、zlib、zstd 的静态开发库。然后在仓库根目录执行：

```bash
git submodule update --init -- third_party/libtraceevent third_party/libtracefs third_party/trace-cmd
bash integrations/kernelshark/package.sh --build build/desktop-preview
```

`--build` builds the pinned trace libraries under `build/desktop-trace/` and statically links them, zlib, zstd, and JSON-C into `libkshark.so`. The raw decoder is a fully static executable. The GUI is not: Qt and the KernelShark and FuncGraph `.so` plugins ship alongside it. No `sudo`, `pip`, or manual library-path exports are needed for this step. To repackage an existing static-trace build without recompiling it, omit `--build`; the script uses the library paths recorded by CMake. A normal development build with shared trace libraries cannot be repackaged as a portable archive.

`--build` 会把固定版本的 trace 库构建到 `build/desktop-trace/`，再连同 zlib、zstd 和 JSON-C 一起静态链接进 `libkshark.so`。raw 解码器是全静态可执行文件；GUI 不是，Qt 和 KernelShark、FuncGraph 的 `.so` 插件仍随包分发。这一步不需要 `sudo`、`pip`，也不用手动导出库路径。只想重打已有的静态 trace 构建时，省略 `--build`；脚本会读取 CMake 记录的库路径。动态链接 trace 库的普通开发构建不能直接重打为可移植包。

Verify the checksum and test the extracted launcher without relying on the build shell's library paths. / 核对校验和，再在不依赖构建终端库路径的情况下检查解压包：

```bash
(
    set -e
    cd build/desktop-preview
    archive="FuncGraph-Desktop-Preview-linux-$(uname -m).tar.gz"
    sha256sum -c "$archive.sha256"
    verify_dir=$(mktemp -d -- "$PWD/verify-desktop.XXXXXX")
    tar -xzf "$archive" -C "$verify_dir"
    cd -- "$verify_dir/FuncGraph-Desktop-Preview"
    unset PKG_CONFIG_PATH LD_LIBRARY_PATH
    ./start --app --check-launch
    printf 'Checked: %s\n' "$PWD"
)
```

`--check-launch` does not start Qt. On a graphical desktop, go to the directory printed after `Checked:` and run `./start Demo/events-browsing.dat --no-preset` to test actual startup. / `--check-launch` 不会启动 Qt。要验证实际开窗，请在图形桌面进入 `Checked:` 后输出的目录，运行 `./start Demo/events-browsing.dat --no-preset`。

#### What is statically linked? / 哪些库使用静态链接？

The portable archive and desktop-enabled wheel use the same runtime layout. **KernelShark is not a fully static executable**, but you don't need to install Qt or trace libraries separately. / 可移植桌面包和含桌面程序的 wheel 使用同样的运行时布局。**KernelShark 主程序不是全静态的**，但目标机不用另装 Qt 或 trace 库。

| Component / 组件 | How it is delivered / 如何交付 |
| --- | --- |
| KernelShark core / KernelShark 核心 | `libtracecmd`, `libtraceevent`, `libtracefs`, zlib, zstd, and JSON-C are statically linked into `libkshark.so`. KernelShark and its plugins share this copy of the trace and JSON APIs. Qt can still use the compression libraries bundled alongside it. / 这些库静态链接进 `libkshark.so`，主程序和插件共用其中的 trace 和 JSON API。Qt 仍可使用随包分发的压缩共享库。 |
| Desktop plugins and Qt / 桌面插件与 Qt | KernelShark and FuncGraph plugins stay as separately loaded `.so` files. Qt 5 and its X11/GLX plugins also ship in the package. Keep them with the matching build. / KernelShark 和 FuncGraph 插件继续以 `.so` 文件加载；Qt 5 及其 X11/GLX 插件也随包提供。不要混用不同构建的文件。 |
| Headless `.dat` to HTML / 不开窗口把 `.dat` 转成 HTML | `funcgraph-raw-decode` is a fully static executable and does not load trace-event plugins. The HTML converter still uses Python 3, but needs neither Qt nor a compiler. / `funcgraph-raw-decode` 是全静态程序，不加载 trace-event 插件；生成 HTML 仍需 Python 3，但不用 Qt 或编译器。 |
| Host runtime / 主机运行环境 | Opening a window still needs a compatible glibc/C++ runtime and working X11 or XWayland with OpenGL. / 开窗仍需兼容的 glibc/C++ 运行时及支持 OpenGL 的 X11 或 XWayland。 |

The desktop launchers clear inherited `LD_LIBRARY_PATH`, `QT_PLUGIN_PATH`, and `QT_QPA_PLATFORM_PLUGIN_PATH` to avoid mixing Qt installations. License notices and Ubuntu source package versions are under `Desktop-Runtime-LICENSES/`. To make a **local-only** slim archive that uses system Qt, package to a separate output directory with `FG_BUNDLE_DESKTOP_RUNTIME=0`.

桌面启动器会清除继承的 `LD_LIBRARY_PATH`、`QT_PLUGIN_PATH` 和 `QT_QPA_PLATFORM_PLUGIN_PATH`，避免混用 Qt。许可声明和 Ubuntu 源包版本在 `Desktop-Runtime-LICENSES/`。如果**只在本机使用**，可用 `FG_BUNDLE_DESKTOP_RUNTIME=0` 将依赖系统 Qt 的精简包打到另一个目录。

## Native Timeline / 原生时间轴

**Pointer**, **Marker A**, and **Marker B** show trace seconds with nine fractional digits. **A,B Delta** is the signed difference `B − A`. The readouts reserve space for the recording's timestamps, so long values stay readable without shifting the controls as you move the pointer. You can select and copy the numbers.

**Pointer**、**Marker A**、**Marker B** 以秒为单位，保留九位小数。**A,B Delta** 显示带符号的 `B − A`。读数框按记录的时间值预留宽度，鼠标移动时不会挤动工具栏；数字可选中复制。

双击原生延迟图设置 A/B 时，即使多条事件的时间戳相同，也会标记图中对应的原始事件。 / Double-clicking a native latency plot marks its exact events, even when other events share their timestamps.

使用 **Add Time Offset** 调整记录流后，即使事件重新排序，A/B 和 Events 选中项仍指向原始事件，时间读数随偏移更新。 / **Add Time Offset** preserves the original A/B and Events selections when rows are reordered and updates their timestamps.

如果 A/B 在不同 CPU 或不同记录流，且任一标记所在的文本记录使用本地时钟或时钟声明冲突，**A,B Delta** 显示 **Unverified**。悬浮提示保留屏幕上两个时间戳的带符号差值，但它不是已验证的耗时。A/B 的时间戳、位置和范围筛选不变。 / When A and B are on different CPUs or streams and either text recording declares a local clock or has conflicting clock declarations, **A,B Delta** shows **Unverified**. The tooltip keeps the signed difference of the displayed timestamps, not a verified elapsed time. The marker timestamps, positions, and range filters are unchanged.

Use **Collapse CPUs** in the timeline toolbar or **Plots → Collapse CPUs** to make room for task tracks and the FuncGraph timeline. This hides standalone CPU plots only, not events, and keeps your time window, A/B markers, and chosen CPU plots. **Expand CPUs** restores them. If there are no task plots yet, add one from an event's right-click menu in **Events**.

CPU 轨道太多时，用时间轴工具栏的 **Collapse CPUs**（也可从 **Plots** 菜单进入）给任务和 FuncGraph 腾出空间。它只隐藏独立 CPU 轨道，不过滤事件，也不改变时间窗、A/B 或已选 CPU；点击 **Expand CPUs** 即可恢复。还没加任务轨道时，可从 **Events** 的事件右键菜单添加。

Open a trace-cmd recording in the repository build, then click **FuncGraph** in the timeline toolbar. You can also focus the button with `Tab` and press `Space`. Press it again to collapse the function and wait lanes without closing the recording. To expand a specific task directly, right-click its track or an event on a CPU track and choose **Expand FuncGraph Timeline**. The **Tools → FuncGraph Timeline** menu remains available.

在仓库版打开 trace-cmd 记录后，点击时间轴工具栏的 **FuncGraph**；也可以用 `Tab` 聚焦按钮，再按 `Space`。再次点击可收起函数和等待轨道，不会关闭记录。要直接展开特定任务，可右击任务轨道或 CPU 轨道上的事件，选择 **Expand FuncGraph Timeline**。原有的 **Tools → FuncGraph Timeline** 菜单仍可使用。

If the selected task has no plot, Timeline shows a temporary one. Switching tasks or closing Timeline removes only that preview. To keep a task visible while exploring others, right-click the preview's task label and choose **Keep task plot**. Kept plots behave like manually added plots and are saved in sessions.

如果所选任务还没有轨道，Timeline 会临时显示一条；切换任务或关闭 Timeline 时，只移除这条预览。想在查看其他任务时仍保留它，可右击预览的任务名，选择 **Keep task plot**。保留的轨道与手动添加的轨道一样，会写入会话。

When opening from the toolbar or **Tools**, the timeline starts with the task from the selected function or scheduling event in **Events**. Once indexed, it highlights the matching complete call or wait phase without changing the time window, A/B markers, or active tab. Wake-up and blocked-reason events use the affected task; `sched_switch` prefers the outgoing task. Use **Inspect** to jump to the exact interval or choose the incoming task. With no relevant event selected, the timeline follows the active A/B marker if set; otherwise it prefers the earliest task with a recorded function entry followed by a return event. Only complete calls become slices. Use **Task**, **CPU**, and **Call depth** to narrow the lanes; the CPU filter uses the entry CPU for calls and the switch-out CPU for waits.

从工具栏或 **Tools** 打开时，优先沿用 **Events** 选中的函数或调度事件所对应的任务。索引建好后，高亮对应的完整调用或等待阶段，不改变时间窗、A/B 标记或当前页签。唤醒和阻塞原因事件按受影响的任务定位；`sched_switch` 优先用切出任务。要跳到具体区间或选择切入任务，请用 **Inspect**。未选中相关事件时，优先沿用已设置的活动 A/B 标记；否则选用最早有函数入口、且之后有返回事件的任务。时间轴仍只为完整调用绘制切片。可按 **Task**、**CPU** 和 **Call depth** 筛选，函数按入口 CPU，等待段按切出 CPU。

**Call depth** defaults to **All levels** and shows the number of available call levels for the selected task. Scroll down to see deeper lanes, or choose a smaller number for a compact view. **Call depth** 默认显示全部可用层级，并标出当前任务的层数。向下滚动可看更深的调用，也可主动选择较少层数，让时间轴更紧凑。

Timeline keeps every level scrollable on a viewport-sized OpenGL surface. Switching tasks or changing the depth updates the scrollable content without reallocating the surface. 时间轴的 OpenGL 缓冲区只跟随视口大小。切换任务或调整深度时，滚动范围仍按实际轨道高度更新，不用重建缓冲区。

打开 **Task** 下拉框后，可输入任务名的一部分或精确 PID。勾选 **Function events only** 可暂时隐藏没有函数入口事件的任务；查看纯调度记录时请取消勾选。用鼠标单击结果，或用方向键与 `Enter` 确认；`Esc` 关闭且不切换任务。

Open **Task** to search by a substring of the task name or an exact PID. **Function events only** hides tasks without recorded function entry events; uncheck it for scheduling-only traces. Click a result or use the arrow keys and `Enter`. `Esc` closes the picker without switching tasks.

If multiple streams contain tasks, use **All streams** to narrow the list by recording or buffer. When an exact PID is present in multiple streams, the current task stays highlighted if it still matches; press `Enter` to confirm, or choose the other stream explicitly.

多个流含有任务时，可用 **All streams** 下拉框按记录或缓冲区缩小范围。精确搜索的 PID 在多个流中出现时，若当前任务仍匹配，默认高亮当前任务；可按 `Enter` 确认，或显式选择另一流。

窄窗下，**Task** 优先显示完整 PID；多流记录把流编号缩写为 `S<n>`，以区分同 PID 的任务。空间连完整编号也放不下时只显示省略号，不显示残缺编号。悬停或打开下拉列表仍可看完整名称。 In narrow windows, **Task** keeps the PID and abbreviates the recording stream as `S<n>`. If the identity cannot fit, it shows an ellipsis instead of a partial ID. Hover or open the picker for the full label.

If finding tasks or preparing the selected task takes longer than a moment, a progress banner appears above the timeline controls without covering the tracks. **Cancel** stops preparation and closes the FuncGraph timeline without closing the recording or moving the A/B markers. If the task has no complete calls or off-CPU waits, a notice explains why no lanes were added. You can still use the native tracks or choose another task.

查找任务或准备所选任务耗时较长时，时间轴工具栏上方会显示进度，不遮挡已有轨道。点击 **Cancel** 会停止准备并收起 FuncGraph 时间轴，不会关闭记录或移动 A/B 标记。如果任务没有完整的函数调用或离 CPU 等待，提示会说明为什么没有添加轨道。期间仍可操作原生轨道或切换任务。

**Color** defaults to **Context**, using the HTML Timeline’s light palette for recorded task (blue), SoftIRQ (green), HardIRQ (orange), and NMI (purple) contexts. Text calls use their printed context markers; when those are missing, the timeline uses function colors and details still show **Unknown context**. You can instead color by **Function** or entry **CPU**. An individual call keeps its color when you zoom; gray groups represent multiple calls too close to draw separately.

**Color** 默认按 **Context** 上色，沿用 HTML 时间轴的浅色配色：任务上下文用蓝色，SoftIRQ 用绿色，HardIRQ 用橙色，NMI 用紫色。文本调用使用已打印的上下文标记；缺少标记时按函数名着色，详情仍显示 **Unknown context**。也可手动改按函数名（**Function**）或入口 **CPU** 上色。缩放不改变单条调用的颜色；灰块表示当前尺度下无法分开绘制的一组调用。

Gray groups show calls or Off-CPU phases that share a pixel. Hover to see how many match the CPU filter. Left-click to zoom directly to the group, then use **Back to view** to return to the previous range and scroll position. If zooming cannot split the group, left-click opens the list instead. Right-click opens the list at any zoom level. Small groups use a menu with 12 items per page. Larger groups use a scrollable table with trace time, duration, and CPU. Select a row and click **Inspect**, double-click, or press `Enter` to open its exact event without changing the time window. Neither action moves A/B. Use `Page Up` / `Page Down` to move by screen, `Ctrl+Home` / `Ctrl+End` to jump to either end, and `Esc` to dismiss the table without selecting an event.

Use **Select longest** in the table to jump to the longest call or individual wait phase in the group. Equal durations keep the first row in the existing order. The scan can be cancelled; it changes only the table's highlighted row, not the timeline selection, range or A/B markers. Use **Inspect** to open that event.

Inspecting a wait from a slice, group menu, or group table keeps the time window even if the original event falls before its left edge. Use **Locate** in Selection Details to show the full phase.

灰块表示同一像素内的函数调用或 Off-CPU 等待阶段。悬停可查看符合 CPU 筛选的条数。左击直接放大到该组，点 **Back to view** 恢复原时间窗和滚动位置。无法继续拆分时，左击打开列表；在任意缩放级别也可右击直接打开。小组用菜单，每页 12 条；大组用可滚动表格，分列显示时间、耗时和 CPU。选中一行后点击 **Inspect**、双击或按 `Enter` 查看原始事件，不改变时间窗。放大和事件跳转都不移动 A/B 标记。`Page Up` / `Page Down` 翻屏，`Ctrl+Home` / `Ctrl+End` 到首尾，`Esc` 不选事件直接关闭。

在大组表格点 **Select longest**，会选中并滚到组内耗时最长的一次调用或单个等待阶段；等长时取现有顺序的第一项。扫描可取消，不改变时间轴选中项、时间窗、A/B 或表格顺序。点 **Inspect** 才查看该事件。

即使等待的原始事件早于时间窗左边缘，从切片、聚合菜单或表格查看时也不会平移。需要看完整阶段时，再点详情区的 **Locate**。

If the selected event belongs to the group, reopening it marks that entry on the right menu page or scrolls the table to its row. Opening, paging, or dismissing the list does not change the selected event. 当前选中的事件属于该组时，重新打开会标出对应菜单项并定位到所在页，或将表格滚动到对应行。打开、翻页和关闭列表都不会切换原始事件。

函数名只显示在切片内，不会挤到相邻空白。空间不够时截短；切片太窄时不显示文字，但仍可点击选中。悬停可看完整名称和耗时，放大后有更多空间显示名称。

Names stay inside their slices. They are shortened when space is limited and hidden on very narrow slices, which remain selectable. Hover for the full name and duration, or zoom in to make more room for the label.

切片标签不显示 `.isra.N`、`.constprop.N`、`.llvm.*` 等已知编译器后缀。悬停、复制函数名和源码解析仍使用记录中的原始符号。

- **单击**函数切片，同步 **Events** 和 **Call Tree**，不切换页签或移动时间窗。默认选中入口；如果这次调用的返回事件已选中，就保留返回行。按 `Enter` 或右键选择 **Selection Details** 查看详情。单击等待段仍会在面板已展开时显示等待详情。**双击**聚焦该区间；这些操作都不改变 A/B。
- 调整窗口宽度不会改变时间窗、当前选择或 A/B；聚焦切片后，**Back to view** 仍可回到原来的时间范围。
- **Off-CPU** 区分阻塞、抢占或其他可运行等待；有观测到唤醒时，另标出唤醒后到重新上 CPU 的一段。只有记录了匹配的 `sched_blocked_reason` 才显示阻塞位置和 I/O wait；缺失就是未知。纯调度记录仍能看等待段，不需要 `function_graph`。
- 原生轨道宽度按事件时间戳绘制，表示经过时间（可包含等待），不是 CPU 自身耗时。首次发现任务时分批扫描整份记录；之后切换到未缓存的任务，只扫描可能含有相关调用、调度或丢失事件的范围。工具栏显示进度；只绘制完整的调用和等待区间，数据缺失时提示 **partial data**。源码交叉浏览、跨记录对比和分享仍使用 HTML 报告。

Click a function slice to select the same invocation in **Events** and **Call Tree** without switching tabs or moving the time window. It selects the entry unless that invocation's return is already selected. Press `Enter` or use the slice context menu to open **Selection Details**. Clicking a wait still shows wait details if the panel is open. Double-click to fit an interval without changing A/B. A scheduling-only trace can show off-CPU intervals without function calls; blocked location and I/O wait require matching `sched_blocked_reason` evidence. After discovering tasks across the whole recording, the view skips unrelated ranges when indexing an uncached task. It shows complete intervals only.

Native filters that only change event visibility keep the FuncGraph lanes, inspection, and task filters in place. **Events** keeps manual column widths and any selection that is still visible. The search settings stay in place; press Enter to search the new visible rows. To filter the FuncGraph lanes themselves, use their **CPU** and **Call depth** controls. 原生筛选仅改变事件可见性时，FuncGraph 保留轨道、详情和任务筛选；**Events** 保留手调列宽和仍可见的选中行。搜索条件不变，按 Enter 在新的可见行中重新查找。要筛选 FuncGraph 轨道本身，请使用工具栏的 **CPU** 和 **Call depth**。

**Events** samples column widths when opening a trace so long records can appear sooner. Double-click a column divider to fit that column with a larger sample, or drag it to set the width directly. **Events** 打开记录时抽样估算列宽；若某列太窄，可双击表头分隔线用更多行重新适配，也可直接拖动分隔线。

联动选中 **Events** 中已经完整可见的行（包括记录末页）时，只更新高亮，不滚动列表。移到屏外或只露出一部分的行时，列表仍会把该行带入视野。 / Linked selection highlights an already fully visible Events row without scrolling, including on the last page. Off-screen or partially clipped rows still scroll into view.

**Events → All CPUs** lists the CPUs recorded in the trace. Select one to show its events without changing the timeline or A/B. It combines with existing event filters; selecting **All CPUs** again clears only the CPU filter. If the selected event is hidden, its exact original row remains available in the preview. **Events → All CPUs** 下拉框按记录中的 CPU 筛选，不改变时间轴或 A/B。它可以与现有事件筛选叠加，选回 **All CPUs** 只清除 CPU 筛选；被隐藏的选中事件仍可在预览中查看。

Open **Events → All events** beside **All CPUs** and check one or more types. For example, check `sched/sched_switch` and `sched/sched_wakeup` and select **CPU 3** to see both types on CPU 3. The menu stays open as you check boxes. Click **All events** at the top or uncheck the last type to clear only the type filter. 在详情区打开 **Events → All events**（在 **All CPUs** 旁），可勾选多种事件。例如同时勾选 `sched/sched_switch` 和 `sched/sched_wakeup`，再选 **CPU 3**，就能查看 CPU 3 上的这两类事件。勾选时菜单保持打开；点顶部 **All events** 或取消最后一项，只清除类型筛选。

Use **Find event types…** at the top of the menu to match part of an event name, including its subsystem. This narrows only the choices, leaving existing checks and the table untouched until you change a checkbox. Click × to clear the search, or reopen the menu. `Ctrl+F` focuses the field, and `↓` moves to the first matching type. 在菜单顶部使用 **Find event types…** 按子系统或事件名的片段查找。输入只缩小选项列表，保留已有勾选，不会重筛事件表。点 × 或重开菜单清空查询；`Ctrl+F` 聚焦搜索框，`↓` 移到第一项匹配。

Select **Add N matches** (or press `Ctrl+Enter` in the search field) to add all unchecked matching types in one operation. Previously selected types and other filters stay active, and the menu stays open. 用 **Add N matches**（或在搜索框内按 `Ctrl+Enter`）一次勾选所有尚未选中的匹配类型；保留原勾选和其他筛选，菜单不关闭。

When several recordings or buffers contain events, use **All streams** to filter **Events** to one recording and buffer, or right-click an event and choose **Filter Events → This stream**. The filter combines with CPU, event type and time, survives appending and is saved in the workspace. It does not change the timeline. With only one source, the selector is hidden unless Analysis applied a source filter.

多份记录或缓冲区含有事件时，用 **All streams** 选中某一个来源，或者右击事件选择 **Filter Events → This stream**。可与 CPU、事件类型和时间筛选叠加；追加记录和恢复会话都会保留来源筛选，不改变时间轴。只有一个来源时默认隐藏下拉框；若 Analysis 已应用来源筛选，仍可在这里清除它。

选择记录流后，CPU 菜单只列出该流实际记录的 CPU。换流不会自动清除已选 CPU；如果新流没有该 CPU，Events 会提示原因，并可点 **Clear CPU filter** 只清除 CPU 条件。此列表复用打开记录时建立的索引，不会再扫描事件。 / The CPU menu lists recorded CPUs for the selected stream. A previously selected CPU stays in effect across stream switches. If the new stream has no events on that CPU, **Clear CPU filter** keeps the other filters. The menu uses the existing recording index instead of rescanning rows.

**Events → All tasks…** lists recorded tasks. Search by name or enter a full PID, then select a task and click **Filter**. Equal PIDs in different streams stay separate. If the desired row is already visible, right-click it and choose **Filter Events → This task (PID …)**. Both actions filter the task without setting a new time range; **This task only** in Selection Details also sets the selection's time range. Use **PID … ×** to clear just the task filter or its arrow to change tasks.

在 **Events → All tasks…** 里按名称或完整 PID 查找任务，选中后点 **Filter**。不同记录流中的相同 PID 会分开显示。若目标行已经可见，也可右击选 **Filter Events → This task (PID …)**。这两种方式只筛任务，不设新的时间范围；详情里的 **This task only** 还会设置选中区间的时间范围。点 **PID … ×** 只清除任务筛选，点旁边的箭头可换任务。

The picker initially lists only tasks matching the current CPU, event type and time filters. Uncheck **Only tasks matching current filters** to widen the picker, not the table; it still respects a selected stream. The count is tasks, not events. On a large trace, results arrive in batches; you can select a task as soon as it appears.

选择器默认只列出符合当前 CPU、事件类型和时间筛选的任务。取消勾选 **Only tasks matching current filters** 只扩大候选任务列表，不会清掉 Events 表格的筛选，也不会跨出选定的记录流。计数是任务数，不是事件数。大记录会分批显示结果，目标任务出现后就可以选择。

Switching back to a recent filter combination can reuse its row mapping. When a compatible result is cached, adding another filter checks only its matching rows. Events rebuilds the mappings when native visibility or the trace rows change. 切回最近用过的筛选组合时可复用行映射；已有可复用结果时，叠加筛选只检查其中的候选行。原生筛选或记录行发生变化后会重新计算。

**All events** 也会复用最多六组已完成的类型计数。切回相同来源、CPU、任务和时间范围时，菜单直接显示准确条数。选择某个类型本身不会影响计数；重载、追加、时间校正或原生过滤变化后会重新统计。

**All events** also reuses up to six completed type counts. Returning to the same stream, CPU, task, and time range shows the exact counts when the menu opens. Selecting a type does not affect the counts. Reload, append, clock alignment, and native visibility changes invalidate them.

下拉框会禁用当前条件下计数为零的类型。如果 Events 表格为空，可在表内点 **Clear CPU filter** 或 **Clear event type filter**，只清除这一项，保留区间、记录流和已有的 **Undo scope**。

The event-type dropdown disables types with no matches under the other filters. In an empty Events table, **Clear CPU filter** or **Clear event type filter** removes just that filter. The time range, recording, and existing **Undo scope** remain available.

When no event is selected, changing a filter keeps the top event in view or starts at the next matching event. 没有选中事件时，切换筛选保留表格顶部的阅读位置；若该行被隐藏，则从下一条可见事件开始显示。

Use **Clear filters** in Events to clear the stream, CPU, event type, time, and task filters together. It keeps native filters, the timeline and A/B unchanged. Hover the button to see how many recorded events are visible. If native filters alone hide all events, the empty table points you to the **Filter** menu instead.

**Events → Clear filters** 一次清除来源、CPU、事件类型、时间和任务筛选，不改变原生过滤器、时间轴或 A/B。空间足够时，筛选栏显示 **N shown**；悬停可查看筛选前的记录总数。空间不足时，悬停 **Clear filters** 或 **Undo scope** 也可查看计数；时间筛选的精确区间仍可从时间按钮的提示读取。如果原生过滤器隐藏了全部事件，表格会提示到 **Filter** 菜单检查。

To narrow Events without finding a dropdown entry, right-click a row and choose **Filter Events → This event type** or **This CPU**. The clicked event stays selected; the other filter, timeline and A/B stay put. Use **All events** or **All CPUs** to clear a filter. 不用在下拉框中逐项查找：右击事件，选择 **Filter Events → This event type** 或 **This CPU**，保留所点事件、另一个筛选、时间窗及 A/B。用 **All events** 或 **All CPUs** 清除对应筛选。

当两项都可以缩小范围时，右击后选 **Filter Events → This CPU and event type**，一次应用 CPU 和类型，不改变记录流、任务或时间筛选。点 **Undo filter** 恢复之前的条件和阅读位置。见[筛选和复制练习](preview-guide.md#筛选并复制一条事件)。 When both facets can narrow the list, choose **This CPU and event type** to apply them together. **Undo filter** restores the previous filters and reading position. See the [filter and copy exercise](preview-guide.en.md#filter-and-copy-one-event).

Try the [Events time-range walkthrough](preview-guide.en.md#exercise-1-make-events-follow-the-timeline) for a step-by-step check of live and fixed ranges. / 想动手对比跟随和固定范围，可先看 [Events 时间窗练习](preview-guide.md#练习一让-events-跟随时间轴)。

新打开的记录默认使用 **Visible time**：**Events** 只显示时间轴当前可见范围内的事件（含两端），并随缩放和平移更新。时间菜单中的 **All time** 仅清除时间筛选，CPU、事件类型和任务筛选继续生效；选择 **Follow visible timeline** 可重新跟随。工具栏的 **Move timeline** 则控制选中事件时是否移动时间轴和活动标记。悬停用淡色底和左侧细线标出当前行；选中行和 A/B 标记行改用左侧和底部细线，保留原底色。事件在当前时间窗内时，时间轴也会显示标线。悬停不改变选中项或 A/B。

缩放、平移或在 **Visible time** 和 **All time** 之间切换时，列表不会自动跳回屏外的选中项。如果正在阅读的事件暂时离开时间窗，重新进入时会恢复原来的阅读位置；若你已在 Events 中滚到别处，则保留新位置。点击 **Bring selected event into view** 可回到选中项，不改变时间范围或 A/B 标记。

开启 **Follow visible timeline** 时，若选中的事件在时间窗外，**Events** 会保留该事件的预览，而不是清除选择。事件重新进入窗口且符合其他筛选后，原始行会恢复选中。这个过程不移动时间轴或 A/B。

如果希望新记录从 **All time** 开始，在 Events 的时间菜单底部取消勾选 **Start with visible time**。此选项不会改变当前记录、追加记录时的既有范围，或已保存会话中的范围。

想固定区间时，选 **Capture visible range** 或 **Use A/B interval**。之后平移、缩放或移动 A/B 都不会改变已捕获的范围。点 **Undo scope** 可恢复此前的筛选和阅读位置。追加记录或恢复会话时，固定区间仍保持原边界，跟随模式则读取当前可见范围。

在跟随模式里，已提交的 **Find events** 搜索随时间窗更新，不会自动跳到结果。已搜索过的窗口立即更新计数；新露出的范围等缩放或平移停下后再查找。暂停的搜索不会自行重启；点 **Resume** 搜索当前时间窗。用 **Prev** / **Next** 或 `F3` / `Shift+F3` 跳转，正在编辑的查询仍需手动提交。

当前可见时间窗没有匹配事件时，点 **Previous match** 或 **Next match** 以当前缩放平移到最近的匹配，不自动选中它。用时间轴上的 **Back to view** 或 `Alt+Shift+←` 回到跳转前的窗口，继续浏览 Events；筛选和 A/B 不变。 / In an empty live Events window, **Previous match** and **Next match** pan at the current zoom without selecting a new event. **Back to view** or `Alt+Shift+Left` restores the earlier window and Events focus without changing filters or A/B.

New recordings start in **Visible time**: **Events** shows only events in the visible timeline, including both endpoints, and updates when you pan or zoom. **All time** removes only the time filter; choose **Follow visible timeline** to resume following. The separate **Move timeline** checkbox controls whether selecting an event moves the timeline and active marker. Hover highlights the entire row with a subtle tint and a thin left accent, even over blank space to the right of the columns. Selected and A/B-marked rows keep their background and show thin accents on the left and bottom. Only events in the visible time window also show a timeline cursor. Hover never changes the selection or A/B.

鼠标重新进入事件列表时，高亮和时间轴标线立即恢复，无需在同一行里再移动。反过来，悬停单个 FuncGraph 调用切片或等待阶段时，**Events** 会高亮已在视野中的对应入口或阶段事件。不会滚动列表、清除筛选或改变选中项；灰色聚合切片不会任选一条事件高亮。 / When the pointer re-enters the event list, the row highlight and timeline cursor return without waiting for another mouse move. Hovering an individual FuncGraph call or wait phase highlights its entry or phase event when that row is already visible in **Events**. It does not scroll, clear filters, or change selection. A grouped slice never highlights an arbitrary row.

缩小到多次调用或多个等待阶段挤在一列时，在 **Events** 悬停原始行，时间轴仍会勾出它所属的灰色聚合块。不符合时间轴筛选的事件不会误高亮同列的其他组。 / At overview zoom, hovering an original row in **Events** outlines the gray group that contains its call or wait phase. If the timeline filters hide that member, another group in the same column is not highlighted.

原生 CPU 或任务轨道的同一列挤了多条事件？右击该处，选 **Browse events in this column**，不用放大就能在 **Events** 中查看该轨道、该时间列内符合当前类型勾选的原始记录。不会自动选中事件，也不会移动时间轴或 A/B；**Undo scope** 恢复之前的筛选和阅读位置。

Several events packed into one column on a native CPU or task track? Right-click there and choose **Browse events in this column** to show its recorded events in **Events** without zooming. Your checked event types stay in effect. No event is selected automatically; the timeline and A/B markers stay put. **Undo scope** restores the previous filters and reading position.

**组合轨道（Combo Plots）** 中的 CPU 和任务子轨道也支持悬停联动及按列浏览。唯一命中的可见事件才会高亮；若一列包含多条事件，右击可查看鼠标所在子轨道的记录，不会混入同一组合中其他子轨道的事件。 / **Combo Plots** support the same hover and column browsing on their CPU and task subtracks. Hover only highlights an exact visible event; column browsing scopes to the subtrack under the pointer, not the whole group.

Panning, zooming or switching between **Visible time** and **All time** does not jump back to an off-screen selection. If your reading position temporarily leaves the time window, Events restores it when it comes back unless you have scrolled elsewhere. Click **Bring selected event into view** to return to the selection without changing the time window or A/B markers.

If the selected event is outside the window when you enable **Follow visible timeline**, **Events** keeps it in the preview. The same original row becomes selected again when it returns to the window and passes the other filters. The timeline and A/B markers stay put.

在 **Events** 工具栏，点亮 **Follow** 会让列表随时间轴更新；关闭它则固定当前时间轴范围，不会清除其他筛选。时间范围菜单仍可切到 **All time** 或自定义范围。 / In the Events toolbar, turn **Follow** on to track the visible timeline. Turn it off to freeze the current timeline range without clearing other filters. Use the time menu for **All time** or a custom range.

To start new recordings at **All time**, uncheck **Start with visible time** at the bottom of the Events time menu. This preference doesn't change the current scope, including when you append a recording, or a scope saved in a session.

Use **Capture visible range** or **Use A/B interval** to capture a fixed range. Panning, zooming and moving A/B leave it unchanged. **Undo scope** restores the previous filters and reading position. Appending or restoring a session preserves fixed bounds; live mode uses the current viewport.

不用先打开 Events：右击时间标尺，选 **Follow timeline in Events** 让列表跟随缩放和平移；选 **Browse events in visible range** 则固定当前范围。两者都保留其他筛选。从其他页打开后，`Alt+←` 返回原页，**Undo scope** 则单独恢复之前的筛选。 / From any details page, right-click the time ruler and choose **Follow timeline in Events** for a live list, or **Browse events in visible range** to freeze the current bounds. Both keep other filters. `Alt+←` returns to the previous page; **Undo scope** restores the previous filters separately.

跟随时间轴时，暂停的搜索不会因缩放、平移或切回 Events 而自动继续。若当前范围从缓存中已扫描的位置开始，仍可用 **Prev** / **Next**（`Shift+F3` / `F3`）查看已有匹配；点 **Resume** 只扫描剩余部分。

In live mode, **Find events** updates its count immediately for windows it has already searched under the same filters. Newly exposed rows are searched after panning or zooming settles, without jumping to a result. A paused search stays paused when the timeline moves or you return to Events. If the current window starts within the cached scan, you can still navigate those matches; **Resume** only scans the rest of the window. Use **Prev** / **Next** or `F3` / `Shift+F3` to navigate matches. Edits remain unsubmitted until you run the search again.

大范围跟随时，Events 会缓存附近的筛选结果。平移超出缓存而前后窗口仍大部分重叠时，复用重叠区域，只筛选新进入的部分。列表仍只显示当前窗口内通过筛选的事件。 / Events caches nearby filter results when following large windows. If a pan goes beyond the cache but the windows still largely overlap, it reuses the overlap and filters only the newly exposed rows. The list still shows only matching events inside the current time window.

要微调筛选区间时，从时间菜单选 **Custom range…**。点 **Visible timeline** 或 **A/B markers** 可填入两端，再按需修改；点 **Filter** 前不会应用筛选。也可以直接粘贴 Events 的时间戳（可用字段窗口的 **Copy timestamp**）。不带单位按秒读，也可写 `ns`、`µs`、`ms` 或 `s`。两端都包含；起止相同只保留该纳秒的事件。此操作不移动时间轴、不改 A/B 或其他筛选，可撤销，也随会话保存。

To fine-tune a time interval, choose **Custom range…**. Click **Visible timeline** or **A/B markers** to fill both endpoints, then edit either field and click **Filter** to apply. You can also paste timestamps from Events using **Copy timestamp** in the fields window. Bare values are seconds; `ns`, `µs`, `ms` and `s` are supported. Both endpoints are inclusive, so equal bounds match just one nanosecond. The filter is undoable and saved with the session. It leaves the timeline, A/B and other filters unchanged.

双击事件打开字段窗口后，可直接用 **Filter Events** 按当前阅读的事件设置类型、CPU、流、任务或时间；它不使用表格中仍选中的旧行。选择 **Only this timestamp** 可保留该纳秒内符合其他筛选的所有事件。应用后回到 Events，时间筛选可用 **Undo scope** 撤销；取消范围编辑则留在字段窗口。

In the recorded fields reader, **Filter Events** uses the displayed event even after browsing to a neighbor. **Only this timestamp** keeps all matching events at the same nanosecond. Applying a filter returns to Events, and canceling the range editor leaves the reader open. Use **Undo scope** to restore the previous time filter and reading position.

**只清除一项筛选：** 点 **Clear filters** 或 **Undo scope** 旁的箭头，选择当前启用的来源、CPU、事件类型、时间或任务。清除时间保留任务，清除任务保留时间范围；其余筛选、原生过滤和时间轴不变。逐项清除不会丢弃已有的 **Undo scope** 返回点。 / Open the arrow next to **Clear filters** or **Undo scope** to remove one active filter. Clearing time keeps the task, and clearing the task keeps the interval. Other filters, native visibility, the timeline and any existing **Undo scope** point stay in place.

追加记录或调整时钟偏移后，**Undo reveal**、**Undo filter** 和 **Undo scope** 仍可按原顺序使用。撤销时按原始事件恢复选中项和阅读位置，而不是按重排前的行号。打开另一份记录会清除旧的撤销历史。 / Appending a recording or changing a clock offset keeps the existing **Undo reveal**, **Undo filter**, and **Undo scope** steps. Undo restores selection and reading position by original event, not by the old row number. Opening a replacement trace clears the old undo history.

也可以右击一条事件，选择 **Filter Events → Start range at this event…** 或 **End range at this event…**，把所点事件的时间填到起点或终点，不用复制时间戳。已有范围的另一端会保留，焦点移到那一栏。点 **Filter** 才应用；取消不改变筛选。

To use a row's timestamp without copying it, right-click the event and choose **Filter Events → Start range at this event…** or **End range at this event…**. The other endpoint of an existing range stays unchanged and receives focus. Select **Filter** to apply; cancel to leave the current filters in place.

两端都在事件表里时，先左击一条事件，再右击另一条，选 **Filter Events → Between selected and this event**。选的先后顺序不限。筛选包含两端，保留其他筛选，不移动时间轴或 A/B；点 **Undo scope** 可撤销。

If both endpoints are in Events, left-click one row, then right-click the other and choose **Filter Events → Between selected and this event**. Either order works. The filter includes both endpoints, keeps the other filters, and leaves the timeline and A/B unchanged. Use **Undo scope** to restore the previous range.

两条事件来自同一记录流时，也可以右击其中一条，选 **Analyze events → Count event types between these events**，不用先筛选或移动 A/B。统计区间包含两个时间戳，只沿用 Events 的 CPU 筛选；类型、任务和隐藏状态不影响计数。点 **Back to Events** 回到原来的表格位置。

For two events from the same recording stream, choose **Analyze events → Count event types between these events** in the context menu without filtering the table or moving A/B. The count includes both timestamps and follows the Events CPU filter, but ignores type, task and visibility filters. **Back to Events** restores your reading position.

从统计结果打开原始事件后，按 `Alt+←` 先回到原来的分析结果，再按一次回到发起统计时的 Events 选中行和滚动位置。如果用 **Browse matching events** 改了表格筛选，可先用 **Undo scope** 恢复原筛选；返回键只导航，不撤销筛选。

After opening a raw event from the results, press `Alt+Left` once to return to the same Analysis result and again to restore the original Events selection and scroll position. If **Browse matching events** changed the table filters, use **Undo scope** first to restore them; going back does not undo filters.

返回 **Events**、撤销范围筛选、追加记录或恢复会话时，只要原首行仍可见，表格就保留它露出的部分和横向滚动位置，不会把它重新贴齐到顶部。 Returning to **Events**, undoing a scope, appending a recording, and reopening a session preserve the partial top row and horizontal scroll when that row is still available.

追加记录时，即使新增了 **Stream** 列，也会保留已调整的 **PID**、**Event** 等列宽。在窄栏追加后切回宽栏，原来的列宽仍然有效。时间戳和原始行号空间不足时会自动加宽。 Appending a recording keeps existing column widths even when **Stream** is added or Events is docked in a narrow pane. The timestamp and row-number columns can grow to fit the new data.

想观察同一段的函数和调度轨道时，打开 Events 当前时间范围的菜单，选 **Zoom timeline to this range**。时间轴缩放后直接接收键盘操作；点 **Back to view** 返回原来的时间轴视图，并继续浏览 Events。这个操作不改变筛选、选中事件或 A/B。

To inspect the same interval in the function and scheduling tracks, choose **Zoom timeline to this range** from the active Events time menu. Keyboard navigation moves to the timeline. **Back to view** restores the earlier viewport and returns focus to Events without changing its filters, selected row, or A/B.

要看区间里哪些事件最多，在同一菜单选 **Count event types in this range**。它沿用两端均包含的时间范围和 Events 的 CPU 选择，不用先展开函数时间轴。有多份记录时请先选一份。计数覆盖所选记录和 CPU 上的所有已记录事件，不受类型、任务或可见性筛选限制。用 **Back to Events** 返回原来的表格位置。

Choose **Count event types in this range** in the same menu to group recorded events by type. It uses the inclusive time range and CPU selected in Events without requiring an expanded function timeline. With multiple recordings, select one first. Counts include all recorded types and tasks on the selected recording and CPU, regardless of visibility filters. **Back to Events** returns to the previous table position.

计数范围如果已关联录制流，结果中的 **Browse range in Events** 和 **Browse matching events** 都会保留这个关联。沿用同一区间切换计数使用的 CPU 或记录流时，区间的时钟来源不变。 / If the counted range is tied to a recording clock, **Browse range in Events** and **Browse matching events** keep that binding. Changing the CPU or stream being counted for the same interval does not change the interval's clock source.

追加录制或调整时钟偏移后，当前区间和已固定的对照基线都会按原来源、CPU 和范围重新计算。全局范围保持原时间；绑定范围只跟随各自的录制流。替换录制文件则清除旧查询和基线。 / Appending a recording or changing a clock offset recounts both the current range and any pinned baseline for the same source and CPU. Global ranges keep their timestamps; each bound range follows its own recording clock. Replacing the recording clears the old query and baseline.

重算时保留分组筛选、排序和所选对照列。切换 **Baseline** 和 **Current** 时，两侧分别恢复自己的事件排序、分页、选中事件和分布桶。若某侧的范围相对计数来源的时钟变了，但选中事件仍在结果中，则切到这一侧时跳到它的新页，不再套用旧分布桶。若已返回分组，重算不会自动打开实例列表；再次打开同一分组时恢复阅读位置。 / Recounting preserves the group filter, sort, and selected comparison column. When you switch between Baseline and Current, each side restores its own event order, page, selection, and distribution bin. If a side's interval changes relative to the counted recording's clock but the selected event still matches, that side follows it to its new page without reusing the old bin. If you returned to Groups, recounting leaves you there; opening the same group's instances resumes your reading position.

Right-click a FuncGraph call or wait phase and choose **Browse events in this interval**. Events opens at the first matching row without selecting it or moving the timeline, A/B, or the linked call. Click that row to select it, or press `↓` to browse the next event. The same scope keeps your reading position when reopened. **Slice range** uses the full call or clicked phase, even if clipped on screen, and applies to all streams while keeping the other filters. Refine the results by recording, CPU, or event type; **Undo scope** still restores the filters, selection, and scroll position from before drilling down. Capturing a new time range makes the current drill-down the new Undo destination. To reset all local filters, use **Clear filters** in the arrow menu; native filters stay applied. `Alt+Left` returns to the previous details tab or, if details were collapsed, restores the collapsed pane and Timeline focus. It leaves the scope in place. Use **Original events** to jump to an exact entry, return, or scheduling record.

右击 FuncGraph 函数或等待阶段，选 **Browse events in this interval**。**Events** 从首条匹配记录开始显示，但不会自动选中它，也不改变时间轴、A/B 或已联动的调用。单击首行可选中，按 `↓` 则浏览下一条。重新打开同一区间会保留阅读位置。**Slice range** 使用完整调用或所点阶段的起止时间，即使切片只露出一部分；它作用于所有录制流，保留其他筛选。继续按来源、CPU 或事件类型筛选后，**Undo scope** 仍可恢复下钻前的筛选、选中项和滚动位置。手动捕获新时间范围后，**Undo scope** 会回到刚才的下钻范围。旁边箭头内的 **Clear filters** 可清除所有本地筛选，不影响原生筛选。按 `Alt+←` 可回到原详情页；若打开前详情区已收起，则恢复收起状态和时间轴焦点。这不会撤销下钻范围。只想跳到某条入口、返回或调度记录时，用 **Original events**。

Opening the scope at the first row and returning to your reading position also work in narrow Events panes, where some columns are hidden. If you capture the exact same bounds as a different time filter, it replaces the linked scope without rebuilding the event list or leaving an old **Undo scope** action.

窄栏隐藏部分列时，Events 也会从首条匹配记录开始，并能在撤销后回到原来的阅读位置。若切换时间筛选的来源但起止时间不变，旧的 **Undo scope** 会消失，事件列表不会重建。

Choose **Browse task events in this interval** to keep only rows with the slice task's original Events PID in the same recording stream. For a wait, a wake-up can be recorded under another task's PID; inspect it via **Original events**, or use **PID … range → Include all tasks in this interval** to widen the list without changing the time bounds. **Undo scope** restores your previous filters and reading position; sessions save the new scope.

只想看当前任务时，选 **Browse task events in this interval**。它按同一录制流和 Events 显示的原始 PID 筛选。唤醒可能由其他任务发起，查看这类事件可用 **Original events**，或在 **PID … range** 菜单中选 **Include all tasks in this interval**，保持时间范围不变。扩大后，**Undo scope** 仍会恢复下钻前的筛选和阅读位置；保存会话时会保存当前范围。

捕获区间后，时间筛选旁会显示实际可见的事件数和区间时长（如 **8,120 shown · 1.655 ms**），与查找命中数分开显示。如果查找控件会把事件数挤掉，查找导航和其他操作可一起换到下一行。窄栏放不下时长时优先显示事件数；悬停时间筛选可查看完整信息及精确边界。

With a captured interval, Events shows the filtered count and duration beside the time control, separately from search matches. If the search controls would otherwise hide the count, the navigation and other actions can move together to the next row. In a narrow pane, only the count is shown if the duration does not fit. Hover over the time control for the full summary and exact bounds. Widening a task interval retains **Undo scope** back to the pre-drill-down view.

After filtering by time, task, recording or CPU, open **All events** to see the count for each type. The counts include native visibility but ignore the selected event type so you can compare alternatives. Types with zero matches are grayed out; if the current type has become empty, it remains selected until you clear or change it. On large scopes the menu is usable while counting; close it to pause and open it again to resume. / 按时间、任务、录制来源或 CPU 筛选后，打开 **All events** 可查看各类型的条数。统计保留原生筛选，但忽略当前选中的事件类型。无匹配的类型显示为灰色；如果当前类型变为空，仍保留选中，直到主动清除或切换。范围较大时，菜单在统计期间仍可操作；关闭即暂停，再打开会继续统计。

From **Selection Details → Events**, choose **This task only** or **All tasks** to browse the inspected call or active wait phase. This also works when the slice is too narrow to right-click. Exact entry, return, and switch-event jumps stay in the same menu. `Alt+Left` takes you back to the details.

切片太窄或已经打开详情时，可直接用 **Selection Details → Events** 的 **This task only**（当前任务）或 **All tasks**（全部任务）浏览选中调用或当前等待阶段的原始事件。同一菜单仍可跳到精确的入口、返回或调度切换事件。`Alt+←` 返回详情。

**Events** searches only visible rows. You can still navigate the timeline while it searches. Use **Pause** and **Resume** to continue from the same row, or edit the query to stop the current search. Changing filters or reloading the trace also cancels the search. In narrow windows, search controls wrap and the lower pane grows as needed to keep the event table visible. Press `Esc` in the search field to close it and return to the table. **Events** 只搜索可见行，期间仍可操作时间轴。可用暂停和继续从原处接着查；修改搜索条件、切换筛选或重载记录会停止本次搜索。窄窗下搜索控件会换行，下方详情区按需增高，避免挡住事件表。在搜索框内按 `Esc` 可收起搜索并返回表格。

With **Move timeline** enabled, selecting an event within the visible time range (including both endpoints) moves the active marker without shifting that range. Selecting an event outside the range pans at the same zoom. Turn off **Move timeline** to browse by mouse, keyboard, or search without moving the timeline or A/B markers. The matching call is still highlighted in the Call Tree and the expanded task timeline. To locate one event at the current zoom without moving either marker, right-click it and choose **Show in timeline**.

开启 **Move timeline** 后，选择可见时间范围内的事件（含左右边界）只更新活动标记，不平移时间范围；选择范围外的事件会以当前缩放平移。关闭后，用鼠标、键盘或搜索浏览事件都不会移动时间轴或 A/B；**Call Tree** 和已展开任务中的对应切片仍会同步高亮。需要单次定位时，右击目标事件并选择 **Show in timeline**，保留缩放和 A/B。

如果在 **Events** 里滚离了选中行，点表格右下角的 **Bring selected event into view** 返回。它只滚动表格，不改选中行、当前列位置、筛选、时间轴或 A/B。 / If the selected row has scrolled out of the Events table, click **Bring selected event into view**. This scrolls the table vertically without changing selection, columns, filters, timeline, or A/B.

在 **All events** 中可同时勾选多个类型。表格保留任一勾选类型，再与 CPU、任务、时间等筛选取交集；菜单不会因勾选而关闭。点 **All events** 或取消最后一项，恢复不过滤事件类型。键盘可用方向键打开菜单并移动焦点，`Space` 或 `Enter` 勾选，`Esc` 关闭。滚轮只滚动已打开的列表，不改变勾选。 / Check one or more event types in **All events**. Rows can match any checked type and must still match the other filters. The picker stays open; choose **All events** to clear only the type filter. Arrow keys open and navigate the menu, `Space` or `Enter` toggles a check, and `Esc` closes it. Scrolling never changes checks.

在 Events 横向滚到 **Info** 后，用 `↑` / `↓` 或 `Page Up` / `Page Down` 翻阅时不会跳回前面的列，目标行已完全可见时也不滚动。`←` / `→` 仍用于浏览列。 / After scrolling across to **Info**, use `↑` / `↓` or `Page Up` / `Page Down` to browse rows without losing the visible columns. A fully visible destination does not scroll. `←` / `→` still navigate columns.

Click **Find events** or press `Ctrl+F` in **Events**. With search open, `F3` and `Shift+F3` step through matches from the table or query without moving keyboard focus. For matches just past an edge of the list, Events scrolls only far enough to show the row; distant matches still open near the center. `Esc` in the input closes search and returns focus to the table. Closing search, switching tabs, or hiding Events pauses any ongoing scan and keeps its results; return and press **Resume** to continue.

在 **Events** 点 **Find events** 或按 `Ctrl+F`。搜索栏展开后，在表格或输入框按 `F3` / `Shift+F3` 可查看下一条／上一条匹配，焦点留在原位。命中刚超出列表边缘时，只滚动到该行完整露出；跳往较远的命中时仍会居中。在输入框按 `Esc` 收起搜索并回到表格。收起搜索、切换标签页或隐藏 Events 都会暂停扫描并保留结果；回来点 **Resume** 继续。

搜索进度显示在匹配数下方；悬停可查看已扫描的百分比。空间足够时，结果和 **Move timeline**、**Inspect** 共用一行，为事件列表留出空间。 / Scan progress appears below the match count; hover for the percentage. When there is room, search results share a row with **Move timeline** and **Inspect**, leaving more space for the event list.

The `#` column keeps the original row number after filtering. Choose **# → full match** and enter that number to jump directly to the event. To find an event at an exact trace time, choose **Time Stamp → full match** and paste the displayed time, or enter a time such as `1.25 s` or `1250000000 ns`. Seconds are the default. Both exact lookups respect active filters without scanning the full table. If multiple events share a timestamp, use **Prev** / **Next** to review them.

`#` 列在筛选后仍显示原始行号。选择 **# → full match**，输入行号即可直接定位。按时间定位时，选择 **Time Stamp → full match**，可以粘贴显示值，也可以输入 `1.25 s` 或 `1250000000 ns`；不加单位时按秒解释。两种精确查找都遵循当前筛选，不扫描整张表。同一时间戳有多条事件时，用 **Prev** / **Next** 逐条查看。

Search jumps to a confirmed match without waiting for the whole scan. Use **Prev** / **Next** to step through confirmed matches, including while paused. The count ends in `…` until the scan finishes; only then do **Prev** / **Next** wrap. Selecting another event before the scan finishes keeps your new reading position. / 找到可确认的匹配就会定位，无需等整次扫描结束。扫描或暂停时，**Prev** / **Next** 可浏览已确认的匹配；计数末尾的 `…` 表示尚未扫完，扫完才会首尾循环。扫描期间手动选中另一条事件，完成后不会跳走。

追加记录或调整时钟偏移后，展开的 **Events** 查找会更新已提交查询的结果，不跳走当前选中项。暂停的查询仍需手动继续；只输入、未提交的关键词不会自动运行。 / After appending a recording or changing a clock offset, the open **Events** search refreshes submitted results without moving the selection. Paused searches stay paused, and unsubmitted edits do not run automatically.

Press `Ctrl+C` with the Events table focused to copy the selected event, or right-click any row and choose **Copy event**. The same button is available in a hidden event preview. The clipboard includes the original row number, nanosecond timestamp, stream ID, and display fields, including the full `Info` text. Copying does not change the selection, filters, viewport, or A/B. **Events** 表格聚焦时按 `Ctrl+C` 复制选中事件，也可右击目标行选择 **Copy event**。隐藏事件预览同样提供复制按钮。剪贴板包含原始行号、纳秒时间戳、流 ID 和包括完整 `Info` 在内的显示字段，不改变选择、筛选、视口或 A/B。

Double-click an Events row to read its full `Info` and metadata. Selecting a row no longer changes its height. You can also right-click and choose **Read event fields…**, or press `Shift+Enter` with the table focused. `Shift+F10` or `Menu` opens the action menu for the selected row, regardless of the pointer position. For a hidden event, click **Fields…** on its preview. The window wraps the complete text and can copy the event or its exact timestamp. Press `Esc` to return to the table.

双击 Events 的任意事件行即可读取完整 `Info` 和元数据；选中行不再突然增高。也可右击选 **Read event fields…**，或在表格中按 `Shift+Enter`。用 `Shift+F10` 或 `Menu` 键打开选中行的菜单，不受鼠标位置影响。隐藏事件可点预览上的 **Fields…**。窗口自动换行，可复制完整事件、选中的字段文本或精确时间戳；按 `Esc` 返回表格，保留筛选和阅读位置。

对 ftrace 和 `trace-cmd report` 文本，字段窗口会在 **Info** 上方单独列出可解析的调度字段，如切出和切入任务、任务状态、原始优先级、唤醒目标和目标 CPU。只显示记录中实际读到的字段，原始 **Info** 保持不变。 / For ftrace and `trace-cmd report` text, the fields reader shows parsed scheduling values above **Info**, such as switch participants, state, recorded priorities, and wake target or target CPU. It shows only values read from the record and keeps **Info** intact.

窗口较窄时，底部的复制和关闭按钮会分行显示。**Find in Info** 中按 `Enter` 只跳到下一处匹配，不会关闭窗口。 / In narrow windows, the copy and close controls can use separate rows. In **Find in Info**, `Enter` moves to the next match without closing the reader.

**Events** 跟随时间轴时，时间窗更新不会关闭字段窗口。正在阅读的事件即使移出视口也会保留，只有 **Previous event** / **Next event** 会按最新列表更新；空列表暂时禁用这两个按钮。 / In live Events, changes to the time window keep the displayed event and your reading position. **Previous event** / **Next event** use the latest list and are disabled when it is empty.

追加记录或调整时钟偏移导致事件重新排序时，已打开的字段窗口仍显示原始事件，即使它与 **Events** 的选中项不同。查找、文本选区和滚动位置不变，原始行号和时间戳会更新。打开另一份记录则关闭旧窗口。 / If appending a recording or changing a clock offset reorders events, an open fields reader keeps its own event, which may differ from the **Events** selection. Search, text selection, and scroll position stay in place while the row number and timestamp update. Opening a replacement trace closes the old reader.

`Info` 放不下时，鼠标悬停可预览，不改变选中行、时间范围或 A/B。滚动或更新列表会收起旧预览。特别长的字段在表格里只显示开头；双击可读完整原文，搜索和复制仍使用完整内容。 / Hover over clipped `Info` to preview it without moving the selection, visible range, or A/B. Scrolling or updating the list dismisses the old preview. The table shows only the beginning of unusually long fields; double-click to read the full payload. Search and copy still use the full text.

表格和悬停共用单独的 `Info` 预览缓存。`--compact-event-columns` 验证长字段全文不会挤掉预览，同时检查原文完整性和列表变动时旧预览的清理。

只查这条事件的长字段：点 **Find in Info** 或按 `Ctrl+F`，输入关键词；用查找栏的上下箭头（`Shift+F3` / `F3`）循环查看匹配。窗口窄时，**Filter Events** 和 **Inspect** 会另起一行，按钮仍可直接点击。焦点在查找栏时，按 `Esc` 只关闭查找栏并回到正文；正文中再按 `Esc` 才回 Events。查找不改变 Events 的筛选或选中行；切换事件时沿用关键词，从 **Inspect** 返回时也会恢复查找栏。

To search within the displayed event's `Info`, click **Find in Info** or press `Ctrl+F`. Use the find bar's up/down arrows (`Shift+F3` / `F3`) to cycle through matches. In a narrow dialog, **Filter Events** and **Inspect** move to their own row and remain directly clickable. With focus in the find bar, `Esc` closes just the bar and returns focus to the text; `Esc` from the text closes the fields reader. The search does not change Events filters or selection. The reader keeps the query while browsing events and restores the find bar when you return from **Inspect**.

字段窗口用 **Previous event** / **Next event**（`Alt+↑` / `Alt+↓`）连续读取当前筛选结果，不移动 Events 表格或时间轴，也不改 A/B。被筛选挡住的事件仍可从预览读取；切换时会找最近的可见相邻事件，遇到首尾不会循环。复制按钮始终针对窗口当前显示的原始事件。

Use **Previous event** / **Next event** (`Alt+Up` / `Alt+Down`) to browse the filtered rows without moving the table, timeline, or A/B markers. From a hidden event, these buttons go to the nearest visible event in that direction. They stop at the ends; copy always uses the displayed event.

要定位正在读的那条事件，点字段窗口内的 **Show in timeline**；Events 右键菜单也有这个操作。如果事件被筛选隐藏，可从预览直接点 **Locate**（按钮放不下时选 **More → Show in timeline**），不用打开字段窗口或清除筛选。预览优先保留 **Locate**，先把 **Copy event** 和 **Dismiss** 收进 **More**。如果定位移动了视口，用 **Back to view**（`Alt+Shift+←`）恢复先前的时间范围和滚动位置，不改变选中事件、筛选或 A/B。

Click **Show in timeline** in the fields window to close it and locate the event you are currently reading. The same action is available in the Events context menu. For a filtered-out event, use **Locate** in its preview (or **More → Show in timeline** if the button doesn't fit), without opening the fields window or clearing the filters. The preview moves **Copy event** and **Dismiss** into **More** before hiding **Locate**. If it moves the viewport, **Back to view** (`Alt+Shift+Left`) restores the previous time range and scroll position without changing the selected event, filters, or A/B markers.

字段窗口的 **Inspect** 与 Events 表格使用相同的检查动作，始终针对当前显示的事件，而不是最初打开的行。根据事件类型和记录内容，可查看调用、进入 **Call Tree** 或检查等待。不选择动作就关闭菜单，仍可继续阅读；检查完点 **Back to event fields** 或按 `Alt+←`，返回原字段窗口，继续查看选中的文字。按 `Esc` 回到 Events 表格。

The fields window's **Inspect** offers the same call, Call Tree and wait actions as the Events table, when available for the displayed event. Dismiss the menu without choosing to continue reading. After inspecting, use **Back to event fields** or `Alt+Left` to reopen the reader at the same event with the text selection intact. Press `Esc` to return to the Events table.

反查期间字段窗口仍可阅读、复制或换行，找不到完整调用或等待时会在窗口内说明。换行或关闭窗口会取消这次跳转，即使后台索引随后完成也不会切换到分析页。 The reader stays open while looking up related calls or waits, and explains missing records in place. Browsing to another event or closing the reader cancels the jump without discarding the background index.

If wait phases share a pixel, the gray pixel zooms in on click. At maximum zoom it opens a menu to pick the exact phase and its original event.

等待详情中的 **Call at switch-out** 可跳到该任务切出时仍在执行的最深层完整调用，继续查看调用栈和源码。它表示切出时的调用上下文，不一定是阻塞原因；**Blocked at** 仍单独显示 `sched_blocked_reason`。用详情区左上角的返回箭头 **Back to wait** 恢复原等待阶段、选中的事件、时间轴视口和摘要阅读位置，不移动 A/B，也不修改筛选。没有匹配调用（例如纯调度记录）时不显示该链接。

In wait details, **Call at switch-out** opens the deepest complete call that was still active when the task switched out. This is execution context, not proof of the blocking cause; **Blocked at** reports `sched_blocked_reason` separately. The **Back to wait** arrow restores the original phase, selected event, timeline viewport, and reading position without changing A/B or filters. The link is omitted when no matching call is recorded.

如果 `sched_waking` 可归因到任务且该任务有调用记录，**Call at wake request → Find enclosing call** 会查找发起侧调用。**Back to wait** 切回被唤醒任务的原等待详情。没有完整调用包含该请求时，保留原等待详情并提示；不为未归因的 IRQ 请求提供任务调用链接。 / If the wake request is attributed to a task with call records, **Call at wake request → Find enclosing call** locates the enclosing call on the request side. **Back to wait** returns to the wakee's original wait. A failed lookup returns to the wait with a message. Unattributed IRQ requests do not link to a task call.

切回被唤醒任务后，跳转前可用的 **Back to view** 仍可回到原先的时间范围。 / After returning to the wakee, any **Back to view** point from before the detour is still available.

连续跟随唤醒链接时，可用返回箭头逐步退回；找不到匹配的等待或调用时，会回到本次跳转前的详情，不丢失更早的返回入口。 / Follow several wake links and use the back arrow to retrace them one at a time. If a wait or call is missing, the earlier return path remains available.

追加记录或调整时钟偏移后，**Back to wait** 和 **Back to wake call** 仍可逐级返回。请求页和链接按原始事件恢复，返回视口随对应录制流的时钟偏移更新。 / After appending a recording or changing a clock offset, **Back to wait** and **Back to wake call** still retrace the same steps. Request pages and links follow the original events, and each saved viewport moves with its recording stream's clock offset.

直接选中发起侧切片，在详情标题栏打开 **Wake requests**，按目标 PID 和时间选择对应的等待。只有一条请求时，可直接选 **Open wake request in Events** 查看原始行；有多条时，选 **View requests in Context & Timing**，长列表则用 **More requests in Context & Timing** 和 **Next requests** / **Previous requests** 翻页。未归因的 IRQ 不会算作任务发起，某页没有任务请求时仍可继续翻页。**Back to wake call** 恢复原切片、页签和请求所在页。 / Select the waker slice and use **Wake requests** in the details header to open a wait by target PID and timestamp. For a single request, choose **Open wake request in Events** to read the original row directly. For multiple requests, choose **View requests in Context & Timing**, or **More requests in Context & Timing** and the paging controls for longer lists. Unattributed IRQ requests are excluded; a page without task requests can still offer a next page. **Back to wake call** restores the original call, tab, and request page.

在 **Context & Timing → Wake requests** 中，每条请求旁的 **Open in Events** 会打开准确的原始 `sched_waking` 行，即使没有匹配的等待也能使用。这不会移动时间轴或 A/B 标记；选择 **Back to Selection Details** 可回到原请求页。 / In **Context & Timing → Wake requests**, use **Open in Events** next to a request to open its exact `sched_waking` row, even if no wait matches. This leaves the timeline and A/B markers unchanged. **Back to Selection Details** restores the original request page.

如果最初从 Events 打开调用或等待详情，查看唤醒请求或 **Related events** 后，可先返回详情，再点 **Back to Events** 回到最初的事件行。被筛选隐藏的原始行会在 Events 中预览，不会清除筛选。 / If you opened call or wait details from Events, return to the details after reading a wake request or a **Related events** link, then use **Back to Events** to return to your original row. Events previews filtered-out rows without clearing the filter.

在被唤醒侧的 **Wait summary → Wake request from** 点 **Open in Events**，可直接查看原始 `sched_waking`，无需切到 **Related events**。未归因给任务的中断请求也能查看，但不会因此获得发起侧调用链接。 / On the wakee's **Wait summary**, use **Open in Events** next to **Wake request from** to view the original `sched_waking` without switching to **Related events**. Unattributed interrupt requests can still be viewed without linking them to a task call.

从等待详情点 **Find enclosing call** 后，**Context & Timing** 顶部的 **Followed wake request** 会显示刚才那条请求的时间、目标 PID 和 **Open in Events**，不必在发起侧的请求列表里翻页查找。 / After **Find enclosing call** from a wait, **Followed wake request** at the top of **Context & Timing** shows that request's timestamp, target PID, and **Open in Events**, even if the request is on a later page.

右击单个函数切片或等待段，可显式打开 **Selection Details**（即使详情区已收起），或选择 **Fit this interval** 放大该段。用 **Original events** 直接跳到记录中的入口、返回或调度事件；缺失的事件不会出现在菜单中。函数切片还可复制全名。打开菜单本身不改变选择或 A/B 标记。

Right-click an individual slice to explicitly open **Selection Details**, fit the interval, or jump to a recorded event via **Original events**. Function slices also let you copy the full name. Opening the menu does not select the slice or move A/B markers.

Names stay inside the visible part of each slice, even when selected. The timeline shows the full name where it fits, abbreviates it with an ellipsis where possible, and hides it on very narrow slices. Hover over the slice for the full name or double-click it to fit the recorded interval.

名称只显示在切片的可见部分内，选中时也不例外。空间足够时显示全名，放不下时用省略号截短，太窄则不显示文字。悬停在切片上可查看全名，双击可放大到该切片的时间区间。

要测量一段区间，右击切片并选择 **Set A/B to this interval**。函数使用入口和返回事件；等待使用所点阶段的端点（切出到唤醒，或唤醒到切入）。没有唤醒事件时，使用切出和切入。即使端点不全在屏幕内，也会设置到原始事件，不改变视口或当前选中事件。之后可用 **Find → Between A/B** 在这段时间内查找。

To measure an interval, right-click its slice and choose **Set A/B to this interval**. Calls use their recorded entry and return events. Waits use the endpoints of the clicked phase: switch-out to wake, or wake to switch-in. Without a wake event, the endpoints are switch-out and switch-in. Off-screen endpoints still work, without moving the viewport or selected event. Use **Find → Between A/B** to search that interval.

文本中折叠成一行的叶子调用没有独立返回事件，因此此操作和 `R` 不会覆盖已有 A/B。仍可用 **Fit this interval** 或 **Analyze this interval** 查看按打印耗时绘制的区间。 / A folded text leaf has no separate return event, so this action and `R` leave existing A/B markers alone. Use **Fit this interval** or **Analyze this interval** with its displayed duration instead.

If a filter hides the requested original row, **Events** previews the exact row and shows which filters hide it. If Events is closed, the selection stays linked to the timeline, but the preview is only generated when you open Events. **Show in Events** temporarily removes only the local filters hiding the row; **Undo reveal** restores your filters and reading position. If the reveal opened from a linked scope, **Undo scope** is still available after undoing the reveal. The reveal button is not shown if a native filter also hides the row. The preview itself never changes filters or A/B.

原始事件被筛选隐藏时，**Events** 会预览准确的原始行并说明原因。Events 未打开时仍同步选中项，打开后再生成预览。**Show in Events** 只临时解除挡住该行的 Events 页筛选，**Undo reveal** 可恢复之前的筛选和阅读位置。如果是在切片或分析结果的范围内打开事件，撤销临时显示后仍可用 **Undo scope** 回到原列表。原生筛选不会被改变；打开预览也不改筛选或 A/B。

如果只有类型筛选挡住这条事件，点 **Include this type**（窄栏中可能在 **More**）即可把它的类型加入原来的勾选，不必清空类型筛选。**Undo reveal** 会恢复原勾选。 / When only the type filter hides the event, **Include this type** (under **More** if needed) adds its type to the existing checks. **Undo reveal** restores the previous checks.

预览里的 **Inspect** 不必解除筛选，即可检查调用、等待或进入 **Call Tree**；用 **Back to Events** 或 `Alt+←` 返回原来的预览。窄栏下 **Copy event** 和 **Dismiss** 收进 **More**；空间再不足时，**Inspect** 也在 **More** 里。 / Use **Inspect** on the hidden-event preview to open the related call, wait, or Call Tree without clearing filters. **Back to Events** or `Alt+Left` returns to the preview. Narrow panes move **Copy event** and **Dismiss** into **More**, followed by **Inspect** if needed.

从切片菜单或 **Selection Details** 打开原始事件后，焦点会移到 **Events** 表格。如果跳转前打开的是 **Selection Details**，按 `Alt+←` 或点击 **Back to Selection Details** 可回到原来的详情子页；打开其他切片的原始事件也不会替换原有详情。否则，从切片菜单打开事件后可用 **Back to Timeline** 恢复之前的页签、焦点和详情区的展开状态。鼠标菜单和键盘菜单行为一致，不改变时间窗或 A/B。

Opening an original event from a slice menu or **Selection Details** focuses the **Events** table. If **Selection Details** was open before the jump, `Alt+←` or **Back to Selection Details** returns to the same detail pane, even when you opened an event from a different slice. Otherwise, use **Back to Timeline** after opening a slice's raw event to restore the previous tab, focus, and expanded or collapsed state. The mouse and keyboard menus behave the same way and leave the time window and A/B unchanged.

In the **Events** table, select a supported event and press `Enter` or click **Inspect** to focus its call or wait details. For `sched_switch`, choose the switch-out or switch-in task. While **Back to Events** is available, click it or press `Alt+←` to return to the exact original row (or its preview if filtered out). The shortcut works even after following a **Find** result or focusing the timeline. Returning leaves the search settings, timeline view, and A/B unchanged.

在 **Events** 表格选中支持的事件后，按 `Enter` 或点 **Inspect**，即可查看调用或等待详情。对 `sched_switch`，可选择切出或切入的任务。只要 **Back to Events** 可用，就可以点击它或按 `Alt+←` 返回原来的事件行；如果该行已被筛选隐藏，则显示预览。即使刚从 **Find** 跳到结果，或焦点已移到时间轴，快捷键仍可用。返回时不改变搜索条件、时间轴视图或 A/B。

追加记录或调整时钟偏移后，**Back to Events** 和 **Back to event fields** 仍按原始事件返回，不使用重排前的行号。返回时恢复原来的表格位置；返回字段窗口还会恢复查找和选区。 / After appending a recording or changing a clock offset, **Back to Events** and **Back to event fields** return to the original event, not its old row number. They restore your reading position, including search and text selection in the fields window.

追加记录或调整时钟偏移不会清除 **Back to view**。返回范围随跳转前所属录制流的时钟偏移变化；若未指定录制流且有多份记录，则保留原时间范围。打开另一份记录会清除返回点。 / Appending a recording or changing a clock offset keeps **Back to view** available. The saved range follows the original recording stream's clock offset, or keeps its absolute times when several streams are shown without a specific source. Replacing the recording clears the return point.

调整时钟偏移后，**Selection Details** 保留当前调用或等待阶段及所选页签。时间和事件链接随记录更新，**Events** 选中项和 A/B 仍指向原始事件。 / A clock offset keeps the inspected call or wait phase and its selected details tab. Times and links reflect the reordered recording, while the Events selection and A/B stay on their original events.

追加记录或调整时钟偏移会保留详情，但不会重新高亮已清除的切片。即使在索引重建时选中另一事件，重建完成后也会优先跟随新选择。 / Appending a recording or changing a clock offset keeps the details available without reviving a cleared slice highlight. Events selected during indexing take precedence over the earlier inspection when indexing finishes.

索引重建期间从 **Events** 点 **Inspect**，再次重排后仍会检查原始事件，并保留 **Back to Events**。如果在检查完成前改选其他事件，旧请求不会再打开。 / **Inspect** requests made from **Events** while indexing survive another reorder and keep **Back to Events**. Selecting a different event before the inspection finishes cancels the earlier request.

从 **Call Tree** 点 **Inspect** 后，如果时间轴还在索引，追加记录或调整时钟偏移仍会打开原来的调用入口或返回事件，并保留 **Back to Call Tree**。改选事件或切走页签会取消尚未完成的检查。 / **Inspect** from **Call Tree** keeps the original call entry or return and **Back to Call Tree** when a recording is appended or a clock offset changes during timeline indexing. Selecting a different event or leaving the Call Tree tab cancels the pending inspection.

追加记录或调整时钟偏移后，**Call Tree** 按原始事件恢复仍在当前查询范围内的分页位置和 **Earlier** 历史，并保留已缓存页面的聚焦分支、展开项、选中调用及滚动位置。重建期间的新选择优先；打开另一份记录会清除这一阅读状态。 / After appending a recording or changing a clock offset, **Call Tree** keeps the current page and **Earlier** history for anchors still in the current range. It restores the focused branch, expanded items, selected call, and scroll position on cached pages by original event. A newer event selection takes precedence; replacing the recording clears this reading state.

唤醒跳转和返回需要等待目标任务索引时，追加记录或调整时钟偏移不会丢掉目标原始事件、已查看的唤醒请求和返回路径。改选事件、切走页签或收起详情会取消待处理跳转；切回来也不会再触发。 / Appending a recording or changing a clock offset preserves pending wake jumps and returns, including the original event, the wake request being viewed, and the return path. Selecting a different event, switching away from Selection Details, or collapsing the panel cancels the pending navigation. Switching back does not restart it.

从 **Call Stack** 或 **Call Graph** 跳转后，即使追加记录或调整时钟偏移，**Back to previous call** 仍能逐步返回原调用、原始入口或返回事件，以及所读页签和页码。打开另一份记录会清除这条路径。 / After following a Call Stack or Call Graph link, **Back to previous call** still restores the original invocation, entry or return event, and reading tab and page after append or a clock offset. Replacing the recording clears this path.

首次展开任务时分批建立索引。切回任务会恢复该任务的 CPU、深度、时间轴纵向位置、上次检查的函数或等待段，以及当时打开的详情子页。**Call Stack** 也会回到上次的页码和滚动位置，打开时才加载。不会改动水平时间范围、原始事件选中行、A/B 标记或详情面板的开合。调用和等待索引最多缓存三个非当前任务，估算上限 64 MiB；索引被淘汰后返回该任务，查看状态仍会在重新索引后恢复。切换任务时还会复用同一记录中已验证的调度切换 PID，避免重复读取无关切换；缓存满后仍会读取后续事件。重载记录会清空这些状态。

The first visit indexes a task in batches. Returning restores its CPU and depth filters, vertical timeline position, last inspected call or wait, and detail tab. **Call Stack** loads when opened and resumes at the same page and scroll position. The horizontal viewport, event selection, A/B markers, and panel visibility stay unchanged. The cache holds up to three inactive task indexes within an estimated 64 MiB; view state survives index eviction. Reloading the trace clears both.

追加记录或调整时钟偏移后，切回其他任务仍可恢复其筛选和详情页，包括唤醒请求页码与原始事件链接。收起的时间轴不会因重排自动展开。 / Appending a recording or changing a clock offset preserves saved filters and detail pages for other tasks, including wake request pages and links to the original events. Reordering does not reopen a collapsed timeline.

指针在轨道或标尺上移动时，竖向参考线跟随指针，标尺显示该像素列起点的时间（纳秒精度），不吸附到附近事件。拖选或移出绘图区后隐藏，不改变 A/B 标记。 The pointer guide spans the tracks, and the ruler shows the start time of the pointed-at column in nanosecond precision, without snapping to nearby events or changing A/B.

时间标尺固定在轨道顶部。鼠标放在轨道的时间区域或标尺刻度上，用 `W` / `S` 或 `Ctrl` + 滚轮，都以鼠标指向的时间为锚点缩放；鼠标位于左侧轨道标签或标尺留白上时，`W` / `S` 锚定时间轴的左边缘。缩放不改变 A/B 标记或当前选择。轨道上不按 `Ctrl` 滚动可查看更深的调用。 The ruler stays above the scrolling tracks. Use `W` / `S` or `Ctrl` + wheel over the plot or ruler to zoom around the pointer without changing A/B or the selection. Over the left track labels or left ruler margin, `W` / `S` anchors to the left edge of the timeline. Wheel alone scrolls the tracks.

`Ctrl` + 滚轮的缩放量随滚动幅度变化：轻推小幅缩放，连续滚动多格则放大更多。到达记录边界或纳秒精度上限时自动停下。 Fine wheel input makes smaller adjustments; a coalesced multi-notch event applies the full zoom in one update, subject to the recording bounds and nanosecond resolution.

在时间轴或 Events 表格按 `G`，或选 **Tools → Go to time…**。只填一个时间（如 `2.5 ms`）会保留缩放并平移；同时填 **End** 会精确显示该区间。默认使用相对记录开头的偏移，也可切换为时间轴上的录制时间戳。支持 `ns`、`us`、`µs`、`ms`、`s`；不写单位时，偏移默认按 `ns`、时间戳默认按 `s`。不改变原始行选择、筛选或 A/B 标记。

Press `G` on the timeline or in the Events table, or use **Tools → Go to time…**. Enter a single time to center at the current zoom, or fill **End** to show exact bounds. Use trace-start offsets (default unit `ns`) or recorded timeline timestamps (default `s`). Selection, filters and A/B stay in place.

**全局导航条**：打开 **View → Trace overview**，标尺上方的柱条标出整份记录的事件密度，便于区分事件密集区和没有采到事件的区间。柱高按对数缩放，悬停可查看该段的时间和原始事件数。统计覆盖所有已加载的流，不随任务或 CPU 筛选变化，也不代表 CPU 利用率。蓝框标出当前时间窗：点击其他位置或拖动蓝框可平移并保留缩放；按住 `Shift` 拖动可直接放大到选定区间。两种拖动都只预览位置，松手才更新时间轴，按 `Esc` 可取消。导航条聚焦时也可用方向键小步平移、`Home` / `End` 跳到记录首尾。**Back to view** 恢复原视口，选中事件、筛选和 A/B 不变。开关会记住；不需要时可从 **View** 关闭。

**Trace overview**: Enable it from **View** to see where the recording has dense runs of events or gaps. The bars use a logarithmic scale; hover for the exact recorded count and time range. Counts cover all loaded streams, ignore task and CPU display filters, and do not measure CPU utilization. The blue outline shows the visible window alongside the A/B markers. Click or drag to pan without changing zoom, or `Shift`-drag to zoom into a range. Dragging previews the destination and commits on release. `Esc` cancels, the arrows step, and `Home` / `End` go to the recording edges while the strip has focus. Use **Back to view** to restore the original viewport. The visibility preference persists across restarts.

需要分析视野之外的区间时，从 **Analyze range ▾ → Select on overview…** 进入框选模式（也可在导航条上右键），直接拖动并松手；不移动原视口，也不改动选中事件或 A/B。**Analysis** 使用当前任务和分析设置，不等同于导航条上所有流的密度统计。当前区间是导航条下方的青色线，固定基线后会在上方显示紫色线。按 `Esc` 取消框选。

To analyze an interval outside the viewport, choose **Analyze range ▾ → Select on overview…** (also available by right-clicking the overview), then drag and release. This leaves the viewport, selected event, and A/B unchanged. The **Analysis** tab uses the selected task and analysis settings, unlike the all-stream density bars. A teal line below the strip marks the current range; a purple line above it marks a pinned baseline. Press `Esc` to cancel the pick.

**沿调用关系浏览**：单击时间轴上的函数切片后，`↑` 跳到父调用，`↓` 跳到第一个子调用，`[` / `]` 跳到同级的上一条／下一条调用。右击切片也可以从 **Navigate call** 菜单选择。导航按实际调用而不是函数名定位，跳过缺少返回的调用，到头不循环。Events、Call Tree 和详情随选择同步，当前页签、A/B 标记及筛选保持不变。目标在屏外时只平移，不改变缩放，可用 **Back to view** 返回原时间窗；如果筛选隐藏了目标，仍可检查它的详情。

**Navigate recorded calls**: Click a timeline slice, then press `↑` for its parent, `↓` for its first child, or `[` / `]` for the previous or next sibling (or task root). The same actions are in the slice's **Navigate call** context menu. Incomplete calls are skipped. The active tab, A/B and filters are preserved. An off-screen call pans the viewport at the current zoom; **Back to view** returns to the previous viewport. Filtered calls can still be inspected without changing filters.

**沿同一轨道浏览**：选中函数切片后，用 `,` / `.` 跳到同一深度轨道上、符合当前 CPU 筛选的上一条／下一条切片，可以跨越父调用；`[` / `]` 仍按调用关系浏览。两种操作都可在 **Navigate call** 菜单找到。 / **Browse a depth lane**: Press `,` / `.` on a selected function slice to step to the previous or next slice on that lane, even across parent calls. The CPU filter applies; `[` / `]` still navigate by call hierarchy.

时间轴有焦点时，按 `Shift+F10` 或 `Menu` 可打开当前选中的调用或等待阶段的菜单。即使选中项不在视野里，也不用移动鼠标或先滚动到该项。用 **Original events** 查看原始记录，或用 **Show in Call Tree** 打开同一次调用；`Esc` 返回时间轴。 / With Timeline focused, `Shift+F10` or `Menu` opens actions for the selected call or wait phase, even when it is off-screen. Use **Original events** for raw rows or **Show in Call Tree** for the same invocation. Press `Esc` to return to Timeline.

从时间轴菜单打开 **Selection Details** 或跳到 **Call Tree** 后，点 **Back to Timeline** 或按 `Alt+←`，即可恢复原页签（或原先收起的详情区）和时间轴焦点，不改时间范围或 A/B。若先跳到 Call Tree 再打开 Events，按两次可逐级返回。 / After using a Timeline menu to open Selection Details or Call Tree, **Back to Timeline** (`Alt+Left`) restores the previous tab or collapsed pane and returns keyboard focus to Timeline. It does not rewind the viewport or markers. From Timeline → Call Tree → Events, press it twice to go back one step at a time.

在时间轴按 `Enter` 打开 **Selection Details** 也支持逐级返回，但键盘焦点仍留在时间轴，方便继续导航或缩放。详情已打开时再次按 `Enter` 不会增加返回步骤。 / `Enter` opens Selection Details with the same return path while keeping Timeline keyboard focus. Reopening the active details page does not add a back step.

**直接滚到某一深度**：打开 **View → Go to call depth…**，从列表双击一个层级，或输入轨道上显示的原始深度。列表只列出当前 **Call depth** 筛选下存在的层级，不会为了跳转自动放宽筛选。定位只改变纵向滚动位置；时间窗、A/B 和原始事件选中项保持不变。点 **Back to view** 可回到跳转前的位置。

**Go to call depth**: Open **View → Go to call depth…** and double-click a recorded depth, or enter its exact value. The picker respects the Call depth filter. The jump only changes vertical scroll, and **Back to view** restores the prior view.

工具栏的 `<`、`>`、`+` 和 `-` 单击移动一步；按住连续移动，缩放会逐渐加快。鼠标点击不抢走 Events 或其他面板的键盘焦点。 Click `<`, `>`, `+` or `-` for one step, or hold to repeat and gradually speed up zooming. Mouse clicks leave keyboard focus where it was.

**查找函数**：展开任务后，点工具栏的 **Find** 或按 `Ctrl+F`。在 **All calls** 模式输入部分函数名，或从 **Any duration** 选择最短耗时，即可查找当前任务、入口 CPU 和深度范围内的完整调用，不限于屏幕上的时间范围。点 **Results**（或在输入框按 `↓`）查看匹配；单击或用方向键预览，双击、点 **Open** 或按 `Enter` 跳转。也可用 **Next** / **Previous**（输入框内 `Enter` / `Shift+Enter`）逐条定位。`Esc` 先关闭结果列表，再按一次关闭查找。跳转不移动 A/B 标记。

**Find** (`Ctrl+F`) searches the whole selected task, including events outside the viewport. In **All calls**, enter part of a function name or choose a minimum duration from **Any duration**. The current entry CPU and depth filters apply. Open **Results** (or press `↓` in the search field). Click a row or use the arrow keys to preview it. Double-click a row, click **Open**, or press `Enter` to jump. **Next** / **Previous** or `Enter` / `Shift+Enter` in the field steps through matches. Jumps leave A/B unchanged. `Esc` closes the list first, then the search bar.

查找栏打开时，按 `F3` / `Shift+F3` 可从时间轴或查询框跳到下一条／上一条匹配，焦点留在原处。结果列表、菜单和 Events 保留各自的键盘操作。 With Find open, press `F3` / `Shift+F3` from the timeline or query field to step through matches without moving focus. The results list, menus, and Events keep their own keyboard behavior.

**Find more calls to this function:** choose **Find this function** from a call slice's context menu. In **Selection Details**, you can also right-click the function title or open the arrow next to **Analyze**. Find opens with `=FULL_NAME`, a case-sensitive match against the recorded symbol, including any compiler suffix hidden on the slice. Existing scope and filters still apply. The view and selection stay put until you choose a result. To search by part of the name again, remove `=` and edit the query.

**查找同一个函数的其他调用**：右键切片或 **Selection Details** 中的函数标题，点 **Find this function**；也可以从详情区 **Analyze** 旁的下拉箭头进入。查找栏会填入 `=完整函数名`，按记录中的完整符号区分大小写精确匹配，切片上隐藏的编译器后缀也参与匹配。原有范围和筛选仍然生效，选中结果前不会跳转。想改回模糊查找，可去掉 `=` 再编辑名称。

窄窗口仍可直接选择任务和 CPU。空间不足时，任务框先收窄，为 **Find** 和 **HTML report** 留出位置；悬停任务框可查看完整名称。**Find** 在第一行保留输入框、结果按钮和前后跳转。第二行显示筛选条件和匹配数；当大字体或窄窗口让它们放不下时，范围筛选、**Use current view** 和匹配数换到第三行。**No matches** 或 **Set A and B** 等短提示仍可悬停查看完整说明。结果列表避开整个查找栏，靠近屏幕底部时改在上方打开。调用深度和配色收进 **View** 菜单。拉宽窗口会恢复单行布局，不改变当前筛选或查找。

中等宽度下，指针读数与平移、缩放按钮共用一行。窗口更窄、A/B 差值放不下时，差值优先与指针读数同排，为轨道留出一行空间。指针时间始终可见；事件摘要被省略时，悬停看全文。 At medium widths the pointer readout shares a row with pan and zoom. When the delta no longer fits next to A/B, it shares the pointer row if there is room. The pointer timestamp stays visible; hover over a shortened event summary for the full text.

In narrow windows, the task picker can shrink to keep **Find** and **HTML report** within reach. Hover over the picker to read the full task name. **Find** keeps the query, Results, and navigation on the first row, with filters and match status below. When space is tight, short messages like **No matches** or **Set A and B** keep the next action readable; hover over the status for the full message. Results leave both rows of Find visible, opening above the bar near the bottom of the screen. Widen the window to return to one row without changing the query, filters, or results.

配色、重调度标记开关，以及函数和等待详情分隔线的位置会在重启后保留。选 **View → Reset display preferences** 恢复默认值，不改变当前任务筛选、内核预设或 A/B。

Slice colors, the reschedule overlay and both detail divider ratios persist across restarts. **View → Reset display preferences** restores their defaults without changing filters, the kernel preset or A/B.

打开 **View → Reschedule samples**，可在切片上定位记录到重调度请求的事件：左上角琥珀色标记是入口，右下角是返回。标记不代表这段时间一直有请求，也不表示任务被切出。灰色调用组需放大后查看单次调用；单独的版本相关 `0x02` 不添加标记。默认关闭，不改变配色或筛选。

**View → Reschedule samples** adds amber marks to calls with an observed reschedule request: upper left for entry, lower right for return. These marks are individual samples, not intervals or switch-outs. Zoom into gray groups for individual calls. The overlay is off by default and does not change filters or slice colors. The version-dependent `0x02` bit does not produce a mark on its own.

要在整段记录中定位，不必先开启标记或反复缩放。打开 **Find**，在下拉框选择 **Resched: any / entry / return**，用 **Results** 或 **Next / Previous** 跳到当前任务、入口 CPU 和调用深度范围内的原始事件。列表中的 CPU 是该事件的 CPU；如果调用期间任务迁移，它可能与筛选所用的入口 CPU 不同。函数名可留空，也可与下拉筛选组合。入口和返回各算一个事件；只匹配已配对调用中明确记录的请求。

To navigate rather than scan visually, choose **Resched: any / entry / return** in **Find**. **Results** or **Next / Previous** takes you to the original events, including those outside the viewport. The name is optional; the current task, entry CPU, and depth filters still apply. The list shows the matched event's CPU, which can differ from the entry CPU if a task migrates. Entry and return count separately, and only complete calls with recorded requests match.

**找长等待**：选择 **Find → Off-CPU: any**，再从 **Duration** 选一个门槛，例如 **≥ 1 ms**。也可限定为 **blocked**（阻塞）、**preempted**（抢占）或 **runnable**（未被标记为抢占的可运行等待）。输入框可选填已记录的阻塞位置。结果显示切出 CPU、状态和从切出到切入的总耗时；选择结果会打开完整等待和精确的切出事件。纯调度 trace 同样可用，不需要函数调用数据。

**Find long waits:** Choose **Find → Off-CPU: any**, then select a minimum such as **≥ 1 ms**. Narrow the search to **blocked**, **preempted**, or **runnable** (not marked as preempted), or enter a recorded blocked location. Results show the switch-out CPU, task state, and full switch-out-to-switch-in duration. Selecting a result opens that interval and the exact switch-out event. No function trace is required.

文本记录使用本地时钟或时钟声明冲突时，若切出和切入在不同 CPU，整段耗时显示 **Unverified**。不设耗时门槛时仍可打开原始切出事件；设正值门槛则排除。**Longest first** 将这类结果按记录顺序放在所有可验证结果之后。如果切出和切入在同一 CPU，即使唤醒事件在其他 CPU，仍可对整段耗时筛选和排序。 / With a local text clock or conflicting clock declarations, waits with switch-out and switch-in on different CPUs show **Unverified**. They remain navigable without a minimum duration, are excluded by positive thresholds, and appear after verified results in trace order under **Longest first**. A wake-up on a different CPU does not invalidate a total measured between switches on the same CPU.

**查找同一位置的阻塞**：右击等待切片，或打开等待详情中 **Analyze** 旁的箭头，选 **Find waits at this location**。这会切到 **Off-CPU: blocked** 并填入 `=完整位置`。只匹配记录中完全相同的位置，包括符号偏移；缺少阻塞位置时不显示此命令。不改变已有筛选、时间窗、选中的原始事件或 A/B；选中结果才跳转。

**Find recurring blocks:** Choose **Find waits at this location** from a wait slice or the arrow next to **Analyze** in wait details. This selects **Off-CPU: blocked** with `=FULL_LOCATION`. It matches the recorded location exactly, including any symbol offset. The action is unavailable when the recording provides no location. Search leaves the filters, view, original selection, and A/B markers in place until you open a match.

不确定 Off-CPU 或阻塞位置为何没有显示？点击时间轴上的 **Coverage**、**No switches** 或 **Partial data**，也可通过 **View → Recording coverage…** 打开同一份说明。它区分当前记录流是否含切换、唤醒和阻塞原因事件，以及当前任务匹配了多少完整等待。丢失事件和不完整调用会单独提示；记录中没有某类事件，不代表运行时没有发生。

Click the timeline's **Coverage**, **No switches**, or **Partial data** badge (also available under **View → Recording coverage…**) to check why an Off-CPU or blocked-reason track is missing. The dialog separates events seen in the stream, waits matched to the selected task, and data-loss or pairing warnings.

**Find** starts in **Off-CPU: any** for a task with waits but no calls. Search types that the selected task cannot provide are disabled. Returning to a task that supports your chosen type restores that type; function names and blocked-location queries are kept separately.

任务只有等待、没有完整调用时，**Find** 默认进入 **Off-CPU: any**，不可用的搜索类型会置灰。切回支持所选类型的任务时，会恢复该类型；函数名与阻塞位置的查询文本分别保留。

Choosing a **Find** result opens its details without moving keyboard focus out of **Find**. If a row was selected in the visible **Events** table before the jump, use **Back to Events** or `Alt+←` to return to that row. This is separate from **Back to view**, which restores the timeline position.

选择 **Find** 结果会打开详情，键盘焦点仍留在 **Find**。如果跳转前在可见的 **Events** 表格中选中了事件，可点 **Back to Events** 或按 `Alt+←` 回到原行。想恢复时间轴位置，请用独立的 **Back to view**。

**限定查找时间**：默认 **Whole task**。选 **In view** 保存当前视口范围；平移、缩放或跳转结果都不会改范围，需用旁边的刷新按钮重新取当前视口。选 **Between A/B** 则使用两个标记之间的范围，移动标记会更新结果，A/B 先后不限。边界时间也计入：调用或等待只要与范围相交就会匹配，耗时仍按完整区间；重调度只看入口或返回事件本身的时间。

**Limit the time range:** **Whole task** is the default. **In view** snapshots the viewport; pans, zooms and result jumps do not change the search range. Use the adjacent refresh button to capture the current view again. **Between A/B** follows both markers in either order. Boundaries are inclusive: calls and waits match on overlap and keep their full duration, while reschedule samples match by the entry or return event time.

A folded text leaf can match even when only its measured tail overlaps the range. Opening the result still selects its one recorded row. / 折叠为单行的文本叶子调用，即使只有按打印耗时绘制的尾部与范围重叠，也能被找到；打开结果仍定位到唯一的原始事件行。

查找结果、**Inspect**、**Locate**、`F`、双击切片、**Fit this interval** 或定位屏外原始事件改变时间轴的范围或滚动位置后，点击主时间轴工具栏里的左箭头 **Back to view**，可回到第一次跳转前的视图。它在 FuncGraph 轨道未展开时也可用，例如从 Events 启动分析后使用 **Zoom to bin**。多次跳转共用一个返回点；返回保留当前事件、详情、手动设置的筛选和 A/B。关闭 **Find** 后仍可返回；切换任务、关闭 FuncGraph 时间轴或重新加载记录会清除返回点。

After a search result, **Inspect**, **Locate**, `F`, a slice double-click, **Fit this interval**, or locating an off-screen original event changes the time range or scroll position, use the **Back to view** arrow in the main timeline toolbar. At wider sizes the label can stay visible even when the A/B controls sit on their own row. In a narrow window the arrow and **View → Back to view** are both available. It also works without an expanded FuncGraph track, for example after **Zoom to bin** in an analysis opened from Events. Multiple jumps share the same return point. Going back preserves the selected event, details, manually set filters, and A/B, even after closing **Find**. Switching tasks, closing the FuncGraph Timeline, or reloading the trace clears the return point.

宽窗下，A/B 控件换到单独一行时，**Back to view** 仍可显示文字。窄窗可用左箭头，或选 **View → Back to view**。

拖动详情分隔线或缩小窗口时，Timeline 会尽量保住原本完整可见的选中轨道，不改变时间范围或 A/B。手动滚离该轨道后，调整布局不会把它拉回来。 When resizing the window or details pane would clip a previously visible selected lane, the timeline scrolls just enough to keep it visible without moving the time range or markers. It does not bring back a lane you have scrolled away from.

在 **Results → Order** 中选择 **Longest first**，可把耗时最长的调用或等待放到列表顶部。排序在后台进行，期间仍可按事件时间浏览或打开结果。耗时相同的结果保持原顺序，**Next** / **Previous** 始终按时间导航。排序结束后仍会高亮刚预览的结果；按 `Ctrl+Home` 可查看排序后的第一条。排序不改变匹配范围或 A/B 标记。

Choose **Results → Order → Longest first** to put the longest calls or waits at the top. While sorting runs in the background, you can still browse and open results in trace order. Ties retain trace order, and **Next** / **Previous** still navigate chronologically. Sorting keeps the previewed result highlighted; press `Ctrl+Home` to preview the first row in the new order. Sorting does not change the matches or A/B markers.

结果已按耗时降序排列时，切换 **Longest first** 会立即完成，不再扫描。关闭列表或切回 **Trace time** 会停止未完成的排序；匹配结果不变时，可复用已排好的顺序。 If results are already ordered by descending duration, **Longest first** switches immediately without scanning again. Closing the list or switching back to **Trace time** stops unfinished sorting. A completed order is reused as long as the matches stay the same.

按 `Esc` 收起 **Results** 后，再按 `↓` 会回到上次的滚动位置。如果原高亮行仍在屏内，就保留高亮；否则预览第一条可见结果。打开列表中可见的结果后，只要排序未变，重新打开 **Results** 也会保留该行和滚动位置。若已用 **Next** 或 `F3` 跳到其他匹配，列表会定位到新条目。重新打开列表本身不跳转时间轴。

Close **Results** with `Esc`, then press `↓` to resume at the same scroll position. If the previous highlight is off-screen, the first visible row becomes the preview. Opening a visible result also preserves its row and scroll position when you return to **Results** in the same order. If you moved to another match with **Next** or `F3`, the list highlights that match instead. Reopening the list does not move the timeline.

窄窗口的 **Results** 优先显示名称、时间和耗时。时间和耗时列按记录的时间范围分配宽度，时间戳较短时把空间留给名称。选中一行后，底部第一行显示原始函数符号或阻塞位置，较长时只省略中间，保留函数名开头和编译器后缀；悬停可读到完整名称。第二行显示 CPU、调用深度和入口／返回，或等待状态。可以连续预览多条结果，不必离开列表或移动时间轴。宽窗口会把这些字段分列显示。

In narrow windows, **Results** prioritizes the name, time, and duration. The time and duration columns size to the recording's time range, leaving more room for names when timestamps are short. The footer gives the recorded symbol or blocked location its own line. Long names are shortened in the middle to keep their beginning and suffix visible; hover to read the full text. The second line shows the highlighted row's CPU, depth, and entry/return event (or wait state). You can preview several results without moving the timeline. Wider windows show the metadata in separate columns.

在 **Results** 中右键可复制函数名、阻塞位置（有记录时）、时间或整行。选中一行按 `Ctrl+C` 也可复制整行，字段用制表符分隔；窄窗口隐藏的列和原始符号后缀都会保留。复制不跳转。

Right-click a result to copy its function name, recorded block location, trace time, or full row. The copy shortcut (`Ctrl+C`) copies the selected row as tab-separated fields, including hidden columns and the original symbol suffix. Copying does not navigate.

### Trace Details / 详情面板

**Events**, **Call Tree**, **Selection Details**, and **Analysis** share one resizable panel. By default, details appear on the right in a wide window or a short window with room for both panes. This lets the timeline and details use the full height. Narrow windows stack them instead. Choose **Tools → Details on the right** or the arrow in the details header to change your preference. Moving the panel keeps the page, selection, time range and A/B markers. Sessions remember the placement and the preferred split for each layout.

**Events**（原始事件）、**Call Tree**（调用树）、**Selection Details**（当前调用或等待）和 **Analysis** 共用一个可调大小的面板。宽窗和能容纳两栏的矮窗默认把详情放在右侧，让时间轴和详情都能用满纵向空间；更窄的窗口仍上下排列。用 **Tools → Details on the right** 或详情区标题栏的箭头更改偏好。切换布局不改变页签、选中项、时间范围或 A/B。会话记住面板位置和两种布局各自的分栏比例。

点击页签或从窄窗下拉框选定页面，会将键盘焦点交给该页上次使用的控件。用方向键浏览页签或下拉框时，焦点留在选择器；按 `Enter` 进入当前页。 Clicking a tab or choosing a page from the compact dropdown restores that page’s last focused control. Arrow keys stay in the selector; press `Enter` to enter the current page.

首次进入 **Call Tree** 时，焦点默认落在调用列表，`↑` / `↓` 可立即浏览调用，不会改变范围筛选。若已在该页使用过其他控件，切回时仍还原其焦点。 / On first entry to **Call Tree**, the call list takes focus so the arrow keys browse calls rather than change the scope. Returning to the page restores its last focused control.

空间不足时，**Back to …** 先缩为返回箭头；页签仍放不下时才换成下拉框。悬停箭头可查看返回位置，`Alt+←` 仍然可用。 / In a narrow pane, **Back to …** becomes an arrow before the tabs move into the dropdown. Hover over the arrow to see the destination, or press `Alt+Left` to go back.

下拉框关闭时，滚轮不会误切详情页、展开面板或清除 **Back to …** 返回路径。返回时若原控件已不可用（例如 Events 的查找框已关闭），焦点回到该页可用的阅读控件，不用从标题栏重新按 `Tab`。 / Scrolling over the closed dropdown leaves the current page and Back path alone. When the original control is unavailable, Back restores focus inside the page where possible.

直接打开 `.dat` 文件后，手动切换位置或拖动分隔条会成为下次打开录制时的默认布局，重启后也保留。打开已保存的会话时优先用会话里的布局；在会话里调整不会修改个人默认值。双击分隔条只重置当前方向的比例。 / When you open a `.dat` file directly, moving or resizing the details pane becomes your default for recordings, even after a restart. Saved sessions use their own layout without changing your defaults. Double-click the divider to reset the split for the current orientation.

**键盘调整分栏：** 时间轴有焦点时按 `Tab`，高亮的分隔条可用 `↑` / `↓`（上下布局）或 `←` / `→`（左右布局）调整；按住 `Shift` 微调，按 `Home` 只重置当前布局。收起再展开时保留微调后的尺寸。再按 `Tab` 进入详情区。 / From the timeline, press `Tab` to focus the divider. Use the arrows in the split direction, hold `Shift` for fine adjustment, or press `Home` to reset this split. Collapsing and reopening Details keeps the adjusted size. Press `Tab` again to enter Details.

当前时间范围包含至少 50 万条记录时，拖动分隔条会先预览位置，松开鼠标再应用大小。上下分栏只在时间轴画布会随高度变化时启用预览；放大到事件较少的区间后，恢复实时调整。 / With at least 500,000 events in view, dragging the divider previews its position and applies the resize on release. Stacked panes defer only when the timeline canvas depends on viewport height. Zoom in to a sparse range to resize live again.

实时调整分栏时，布局会立即更新，偏好则在停止调整后保存，不会每移动一步就写配置。立即关闭窗口或打开另一份记录也会保留刚调整的个人布局；会话内的改动不覆盖个人布局。 / Live resizing updates the panes immediately and saves preferences after the movement stops. Closing the window or switching recordings keeps the final personal layout; saved sessions remain independent.

Use **Hide details** to give the timeline more room. Click a tab or choose a page in the dropdown to reopen it. **Tools → FuncGraph Call Tree** opens the call tree directly. / 点 **Hide details** 给时间轴腾出空间；点击标签或在下拉框选择页面即可重新打开。**Tools → FuncGraph Call Tree** 可直达调用树。

默认给时间轴保留约三分之二的可用高度。拖动横向分隔条调整比例；收起再展开会恢复原高度，若收起期间缩放了窗口则按原比例恢复。 By default the timeline gets about two-thirds of the available height. Drag the divider to change it; reopening details restores the previous height or its share if the window was resized while collapsed.

上下分栏时，**Events**、**Call Tree** 和 **Analysis** 会利用时间轴下方的空白多显示几行，不遮挡轨道。有可见轨道时，**Events** 最多扩到工作区的一半；点 **Collapse CPUs** 后如果没有其他可见轨道，**Events** 可扩到约六成，仍保留时间轴控件和折叠提示。记录只有几行或轨道很多时，保留正常比例。更换筛选不会调整表格高度。手动拖过分隔条后，折叠轨道或切换页签也会保留你的比例；双击分隔条恢复自动布局。

With the default split, **Events**, **Call Tree**, and **Analysis** use the spare height below short timelines. **Events** can use up to half the workspace while there are visible tracks. If **Collapse CPUs** leaves no visible tracks, **Events** can use up to 60%, leaving the Timeline controls and collapse hint visible. Recordings with just a few rows or with many visible tracks keep the usual split. Changing filters does not resize Events. Drag to set a split that persists when collapsing tracks or switching pages, or double-click the divider to restore automatic sizing.

会话保存的是正常分栏比例，不是临时放大、收起或矮窗口下的实际高度。若打开会话时详情区处于收起状态，下次展开会使用该会话的比例。 Sessions save the preferred split, not the pane's temporary height. If you open a session with details collapsed, its split takes effect when you reopen the pane.

想多看几行源码或调用栈，可点 **Expand details**，或按 `Ctrl+Shift+D`。详情区在底部时，轨道较少会优先利用轨道下方的空白；在右侧时则临时加宽。操作不改变时间范围或选中项。再按一次恢复原比例；也可拖动分隔线设定新比例。 Click **Expand details** or press `Ctrl+Shift+D` to temporarily give the bottom panel more height or the side panel more width without changing the time window or selection. When there are few tracks, the bottom panel uses the space beneath them. Use it again to restore the previous split, or drag the divider to set a new one.

调整详情区高度时，如果时间轴变高、靠底部的轨道暂时无法留在顶部，时间轴会记住原位置。高度调回后即可继续阅读；如果期间手动滚动，则保留新的位置。 / If making the timeline taller temporarily forces the vertical scroll position toward the bottom, restoring the pane height restores the previous position unless you scrolled in the meantime.

详情区较矮时会减少留白，并在宽度足够时把摘要标签和值排在一起，为源码或调用栈留出更多空间。窄窗会把耗时与返回值、CPU 与任务信息分行，不再由摘要撑宽工作区。 When the details pane is short, it reduces padding and places summary labels beside their values if they fit. In narrow windows, timing and return values wrap separately from CPU and task information instead of forcing the workspace wider.

长函数标题空间不足时只省略中间，保留首尾。悬停可查看完整符号，右击标题可复制原始函数名，包括编译器后缀，不改变当前选中项。 Long function titles keep their beginning and end visible. Hover for the full symbol or right-click the title to copy it, including compiler suffixes, without changing the selection.

收起详情后仍可选中切片或等待段；重新打开 **Selection Details** 时才加载最后选中的详情。 You can still select slices and waits while the panel is collapsed. **Selection Details** loads only the latest selection when reopened.

切片或等待段滚出视野后，点 **Selection Details → Locate** 可回到对应轨道。只在需要时缩放，并将键盘焦点交还时间轴；保留详情阅读位置、原始事件选中项和 A/B 标记。

如果目标被筛选隐藏，详情会注明被排除的 CPU 或调用深度。窄栏空间不足时，按钮移到提示下方。**Locate** 不改筛选；需要立即查看时，点 **Show on timeline**，只调整挡住目标的筛选。 Use **Locate** to return to the inspected call or wait without changing filters. If the target is filtered out, **Selection Details** identifies the excluded CPU or depth and moves the button onto its own row when space is tight. **Show on timeline** adjusts only the blocking filters and preserves the current details, event selection, and A/B markers.

想保留当前缩放，选 **View → Center selection**，或把焦点放在时间轴上按 `C`。它把选中的函数调用或等待阶段移到当前时间窗中间（靠近记录边界时会贴边），并滚到对应轨道。不切换页签、不改筛选，也不重新选择事件。点 **Back to view** 回到原视图；要放大到整个选中区间则用 `F`。 / **Center selection** (`C` on the timeline) pans and scrolls to the selected call or wait without changing zoom, filters, or selection. Use `F` to fit the interval instead.

从事件表反查时，选中函数入口或返回事件，再点工具区的 **Inspect**；也可在目标行右键选择 **Inspect call in FuncGraph**。它会展开对应任务并打开该次调用的详情，保留时间窗、原始事件、A/B 标记和筛选。要定位调用，再点详情区的 **Locate**；定位后可用 **Back to view** 恢复原时间窗。若入口或返回缺失，状态栏会提示没有完整调用。 In **Events**, select a function entry or return and click **Inspect**, or right-click the row and choose **Inspect call in FuncGraph**. It opens the task and call details without changing the time window, exact event, A/B markers or filters. To move to the slice, use **Locate** in the details; **Back to view** restores the previous viewport. Unpaired events report that no complete call was recorded.

**Events、Timeline 和 Call Tree 联动的是同一次调用，不只是同名函数。** 在 **Events** 中浏览或定位到入口、返回行时，已展开的任务时间轴和调用树都会选中对应调用；从切片或树节点反查时，已选中的同一次调用的返回行不会被换成入口。普通选择不切换页签，也不会改 CPU 或深度筛选。**Move timeline** 只控制是否自动移动视口和活动标记，不影响高亮。要单次定位又不移动 A/B，用右键 **Show in timeline**；要切换到另一个任务，用 **Inspect**。

**Events, Timeline, and Call Tree link to the same invocation, not just the same function name.** Browsing or jumping to an entry or return selects the exact call in the expanded timeline and the tree. Reselecting that call in the slice or tree keeps the original return row. Ordinary selection leaves your tab and filters alone. **Move timeline** controls automatic navigation and movement of the active marker, not highlighting. Use **Show in timeline** for a one-off jump without moving A/B, or **Inspect** to switch tasks.

Right-click an entry or return in **Events** and choose **Go to return event** or **Go to entry event** to select the other endpoint of that invocation without opening the timeline or moving the time window or A/B. If a filter hides the target, Events shows a preview and keeps the filters intact. The **Inspect** menu in **Fields…** also offers the reverse jump. 在 **Events** 右击入口或返回行，选 **Go to return event** 或 **Go to entry event**，直接跳到同一次调用的另一端（包括跨 CPU 返回）。不展开时间轴，不移动时间窗或 A/B；目标被筛选隐藏时只显示预览，不清除筛选。也可从 **Fields… → Inspect** 反向跳转。

Choose **Browse events in this call** from the same menu to replace only the time filter with the exact entry-to-return interval, even if one endpoint is hidden. The table starts at the first matching row without selecting it or changing the timeline or A/B. **Undo scope** restores the previous range and reading position. 在同一菜单选 **Browse events in this call**，按入口到返回的真实区间筛选，即使一端被隐藏也能查找；只更改时间筛选。不自动选中首行，也不移动时间轴或 A/B。用 **Undo scope** 恢复原范围和阅读位置。

关闭隐藏事件预览（**Dismiss**）会清除 Events、Timeline 和 Call Tree 的联动高亮，不改变筛选、时间窗或 A/B。`Ctrl+D` 也会清除联动选择，并移除活动标记（如有）。 **Dismiss** clears the linked selection without changing filters, the time window, or A/B. `Ctrl+D` also clears the selection and removes the active marker if set.

**Set A/B to this interval** 和移除非活动标记只更新分析范围，不会替换三个视图的选中项或恢复已清除的高亮。要选择标记对应的事件，用 `Ctrl+A` 或 `Ctrl+B`：Events 保留原始行（被筛选隐藏时显示预览），Timeline 和 Call Tree 同步到对应的调用或等待上下文。 **Set A/B to this interval** and removing the inactive marker change the range, not the linked selection. Use `Ctrl+A` or `Ctrl+B` to select the marker's exact event, even if Events must preview a filtered row, and update the corresponding slice and call context.

在 FuncGraph Timeline 点选切片后按 `R`，可直接将 A/B 设为该次调用或该等待阶段的真实起止点，不用手动对齐，也不会改变时间窗。 / With a slice selected and timeline focus, press `R` to set A/B to the recorded bounds of that call or wait phase without moving the viewport.

选择其他事件时，如果它不对应等待阶段，时间轴会和 **Call Tree** 一样高亮同一记录流、同一任务中包含该事件的最内层完整调用。**Events** 保留原始行；再次点击该切片或树节点，或从 **Call Tree** 打开详情，都不会把它替换成函数入口。没有匹配则不高亮调用。 For other Events rows that don't map to a wait phase, the timeline and **Call Tree** highlight the innermost complete call enclosing the event in the same stream and task. Reselecting the same slice or tree row, or inspecting it from **Call Tree**, keeps the original Events row. If there's no match, no call is highlighted.

从普通事件查调用不必先展开时间轴。选中事件后按 `Enter` 或点 **Inspect**，也可右键选 **Find enclosing call in FuncGraph**。只在主动查找时按需索引，找到后打开同一记录流、同一任务的最内层完整调用的详情，不移动时间窗；没有匹配会留在 Events 并说明原因。已索引时右键显示 **Inspect enclosing call in FuncGraph**。按 `Alt+←` 返回原事件。已匹配的等待阶段仍优先打开等待详情；调度切换仍可选择切出或切入的任务。

For other events in recordings with function graph data, use `Enter`, **Inspect**, or **Find enclosing call in FuncGraph** without first expanding the timeline. Only an explicit request starts indexing. It opens details for the innermost complete call in the same task and stream without moving the time window, or stays in Events with a message if none is recorded. On an indexed task, the menu reads **Inspect enclosing call in FuncGraph**. `Alt+Left` returns to the original event. Matched waits and switch-in/switch-out choices keep their existing behavior.

A folded text leaf can supply this context when an event on the same CPU falls inside its printed duration, even if the trace has no separate return records. Its calculated end is excluded; recorded entry/return pairs still use original event order. / 同一 CPU 上的事件若落在折叠文本叶子的打印耗时内，即使整份记录没有独立返回行，也可定位到该叶子；推算的结束时刻不计入。成对记录的调用仍按原始入口、返回事件顺序判断。

唤醒事件的菜单可分别查找发起侧的 **enclosing call** 和被唤醒侧的等待。发起侧无需预先索引；主动查找才开始索引。/ For a wake event, the menu can find the enclosing call on the recorded execution side or inspect the wakee's wait. You can request the enclosing call without indexing the task first.

如果只想看调用树，选中事件后点击 **Inspect** 旁的箭头，或右击该事件，选 **Find enclosing call in Call Tree**（已索引时为 **Show enclosing call in Call Tree**）。对于函数入口或返回行，则选 **Show in Call Tree**。它直接选中那次调用，不打开详情、不缩放、不移动 A/B；调用在 A/B 范围外时会单独列出。按 `Alt+←` 返回原事件。直接点 **Inspect** 或按 `Enter` 还是打开详情；调度切换事件则打开切出/切入任务菜单。 / Use the **Inspect** arrow or Events context menu to go to **Call Tree** without opening Selection Details or moving the viewport or A/B markers. `Alt+Left` returns to the original event. Clicking the main **Inspect** button or pressing `Enter` keeps the existing action.

索引期间可以继续浏览。选中别的事件或离开 Events 后，旧请求不会再自动打开详情；索引继续准备，下次查看同一个任务可以复用。 / Keep browsing while the task is indexed. Choosing another event or leaving Events cancels the automatic jump, not the index. The finished index is available for the next inspection of that task.

**Back to Events** (`Alt+←`) restores the original row, vertical and horizontal scroll positions, and keyboard focus. It leaves the current filters, timeline view, and A/B markers alone. / **Back to Events**（`Alt+←`）恢复原始行、横纵滚动位置和键盘焦点，不回退当前筛选、时间窗或 A/B 标记。

等待轨道也支持这两种定位方式：切出和阻塞原因对应阻塞阶段，唤醒和切入对应就绪阶段。即使唤醒来自其他任务或 CPU，**Call Tree** 也选中等待任务切出时的调用，而不是唤醒者的调用；没有匹配调用就不高亮。再次点击该树节点，**Events** 仍停在原事件。 Wait tracks also follow Events: switch-out and blocked reason select the first phase; wakeup and switch-in select the runnable phase when a wakeup was recorded. The tree shows the waiting task’s switch-out call, not the waker’s, and clears the highlight if no call matches. Reselecting the tree row keeps the original event.

切回任务时，如果原始事件没变，会恢复离开时正在阅读的等待阶段和详情页；如果选了同一等待的新事件，会跟随新事件对应的阶段。 Returning to a task preserves the wait phase and details page you were reading if the original event is unchanged, and follows a newly selected event to its phase.

如果当前选择被时间轴的 CPU 或深度筛选隐藏，状态栏会显示 **Reveal hidden selection**。悬停可查看原因；点击它或详情里的 **Show on timeline** 才会调整相关筛选并定位，保留 Events 选中行、当前页签和 A/B。即使时间轴没移动，也可以点击 **Back to view** 撤销自动调整；之后手动改过的筛选项会保留。

如果选中切片未被筛选隐藏，但平移或滚动后已完全离开时间轴可见范围，状态栏会显示 **Bring selection into view**。点击只移动需要调整的方向：轨道被滚出屏幕但时间仍可见时，只纵向滚动，不重算水平视口。缩放、筛选、页签和 A/B 保持不变；用 **Back to view** 回到先前的视口。切片重新可见时，按钮自动收起。

If timeline filters hide the current selection, hover over **Reveal hidden selection** in the status bar to see why. Click it or **Show on timeline** in Selection Details to adjust the blocking filters and locate the selection without changing the Events row, active tab, or A/B markers. **Back to view** undoes the automatic filter changes even if the timeline didn't move. Any filter you changed manually afterward is kept.

选中函数后，顶部摘要固定显示执行上下文、耗时、返回值、CPU、调用深度和任务／PID。宽窗口中，左栏可查看参数、时间和调用栈；右栏的 **Source** 合并了 **Call Site** 和 **Definition**，优先显示调用位置；调用位置不可用时，自动定位到可用的函数定义。顶部按钮可在两段之间跳转。每处最多显示目标行前后各 12 行。调用位置用记录的返回地址减 1 解析；没有记录返回地址时，**Call Site** 会提示，不用函数定义冒充调用位置。窄窗口将 **Source** 放入全宽标签组。

点击 **Source** 工具栏的文件位置或 **Open on GitHub**，即可在浏览器打开当前的调用行或定义行。也可以直接点击源码片段的行号。链接沿用 FuncGraph HTML 的 `source-browser`、`source-browser-rev` 和 `base-url`，默认指向 GitHub 上的 `torvalds/linux`。建议把 `source-browser-rev` 设为与 `vmlinux` 对应的 tag 或 commit；厂商内核可用 `base-url` 覆盖内置站点，指向对应仓库的 `/blob/<ref>`。没有本地源码时，只要能解析出仓库相对路径和行号，仍可点击 **Open this line online**。

The function name and execution context sit above a summary of elapsed time, selectable raw return value, CPU, depth, and task/PID. The summary stays visible when switching tabs or scrolling. In a wide window, **Arguments** separates parameter names from captured values. Parent, return address, and timing are in **Context & Timing**; recorded frames are in **Call Stack**. **Source** opens the **Call Site** if resolved, or **Definition** if only that location is available, with syntax coloring and full-line highlighting. Click the file location, **Open on GitHub**, or an individual line number to open that line. If the local file is missing but the location is resolved, use **Open this line online**. Links use the same preset options as the HTML report: pin `source-browser-rev` to the traced kernel's tag or commit. A custom `base-url` overrides the built-in browser; for a GitHub fork, point it to the repository's `/blob/<ref>`. Use **Copy** to copy the resolved location. Drag the divider to resize the panes; narrow windows use one full-width tab group. Use **Original events** to reveal the entry or return record without moving A/B.

When the regular preset picker and the full title do not fit side by side, **Preset** can become a compact menu with the current choice checked. **Locate** and **Events** remain available. The actions wrap below the title only if the compact controls also do not fit. 标题和完整预设选择框并排放不下时，优先改用紧凑的 **Preset** 菜单，并勾选当前预设。**Locate** 和 **Events** 仍可直接使用；紧凑操作也放不下时才换行，为详情正文留出空间。

When debug info resolves an inline chain, **Call Site** lists the frames from the containing function to the innermost inlined function. Click a frame to jump to its source excerpt and update the location, **Copy**, and online link. Enable **View → Inline frames** or press `I` with the timeline focused. As in HTML, the frames appear above the recorded callee, outermost first, with muted fill, a dashed outline, and an `inl` tag where space permits. At overview zoom, narrow frames use only the fill. Inline frames have no independently measured duration. Click a frame or its track label to inspect its source without changing the time window, recorded selection, or A/B markers.

调试信息能够解析内联链时，**Call Site** 会按从外层到内层的顺序列出各帧。点函数名可查看该帧源码。时间轴聚焦时按 `I`，或通过 **View → Inline frames** 打开内联轨道。与 HTML 一样，内联帧从外到内插入实测被调用函数的上方，使用虚线边框、淡色填充，空间足够时显示 `inl`；缩小时只保留填充，不代表独立测得的耗时。点击切片查看它自己的源码；从内联轨道拖框则只缩放，不打开源码。两种操作都保留原始事件选中项和 A/B。 Dragging from an inline frame zooms the timeline without opening its source or changing the selection.

内联帧只把所在分支及其子调用下移；不经过内联帧的同级调用留在原位，可以和内联切片共用一行。 / Inline frames shift only their own branch and its descendants. Direct siblings stay at their recorded depth and can share a row with inline slices.

嵌套调用沿用同一记录返回地址时，符合共享条件的 Inline 源码上下文只显示一次。实测调用和原始事件仍分别保留；源码共享本身不能证明执行了尾跳转。[在桌面端核对原始入口](preview-guide.md#看起来有重复调用时怎么核对)，或[在 HTML 的堆栈 CSV 中核对共享来源](../../docs/examples.cn.md#导出带内联上下文的调用栈)。

Nested calls that inherit a recorded return site can share one displayed inline context. This does not merge recorded calls or prove a tail jump. [Check the original entries in the desktop UI](preview-guide.en.md#check-apparent-duplicates-against-the-recorded-calls) or [verify the shared source in the HTML stack CSV](../../docs/examples.md#export-a-stack-with-inline-context).

桌面端在后台分批查询当前视野的内联位置，不用先选中调用，也不读取源码正文。密集总览会抽样；放大后可查看更多切片。切换预设会清除旧结果。旧版元数据助手仍可通过选中调用并打开 **Source** 解析。 / The desktop discovers inline locations in the visible time range without selecting a call or reading source text. Dense overviews sample call sites; zoom in to see more. Switching presets discards old locations. Older metadata helpers still resolve frames when you select a call and open **Source**.

文本记录也会自动查询内联位置，前提是调用行保留了 `/* <-symbol+0x偏移/0x大小 */`，而且使用了与采集匹配的内核预设。缺少返回位置时不会猜测调用点。 / Automatic discovery also works for text captures with printed `/* <-symbol+0xoffset/0xsize */` return sites and a matching kernel preset. Calls without a printed return site do not get a guessed call site.

相邻的同级调用如果共享外层内联源码路径，外层会合成一个切片，即使返回地址不同；分叉的内层仍分开显示。放大到调用间隔时，桌面端会补查视野两侧的相邻调用，让被裁剪的共享切片仍可悬停和双击定位。悬停可区分实测调用耗时和调用间隔。 / Consecutive sibling calls with the same outer inline source path share one outer slice even if their return addresses differ. Distinct inner paths stay separate. When zoomed into the gap, the desktop checks nearby siblings outside the view so clipped shared slices can still be inspected and fitted. Hover to distinguish recorded call time from time between calls.

Hover over an inline frame to see its source location, enclosing call site when known, and the exact start and end of its traced extent even if the slice is clipped. The preview separates time recorded inside traced calls from time between them; neither measures the inline frame itself. As in HTML, double-clicking selects the frame and fits its full interval. **Back to view** restores the previous window without changing the selected frame. 悬停内联帧可查看源码位置、已知的外层调用点，以及裁剪前实测范围的精确起止时间。提示区分实测子调用时长和调用之间的空档，不将两者当作内联帧本身的耗时。与 HTML 一样，双击会选中该帧并聚焦完整区间；**Back to view** 返回原视图，保留该帧的选中状态。

Right-click an inline slice to list the recorded calls inside it in trace order, including calls outside the visible window. Select a row and press **Enter** to inspect that call without moving the time window or A/B markers. 右击内联切片可按记录顺序查看其中的实测调用，包括视口外的调用。选中一行按 **Enter** 即可检查该调用，不移动时间窗或 A/B 标记。

When multiple thin inline frames share a pixel, the tooltip shows their count. Hover, click, and right-click use the first frame in trace order; zoom in to inspect the others. 多个窄内联帧落在同一像素时，提示会注明数量。悬停、点击和右击均指向记录顺序中的第一帧；放大后可分别查看。

Picking an inline frame reveals its highlighted line, not just the excerpt heading, and outlines that frame on the timeline even after the pointer leaves. This does not select a different recorded event. Shrinking **Source** keeps the line in view if it was already visible; it does not jump back after you scroll away. 选择内联帧时直接定位到高亮源码行，而不是片段标题。鼠标移开后，时间轴仍为该帧保留描边，但不会改选原始事件。缩小 **Source** 会尽量保住已经可见的高亮行；手动滚开后不会跳回。

Overlapping excerpts from nearby inline frames in the same file share one listing when their common lines agree. Each frame still has its own jump target and line link. 不同内联帧的源码片段若来自同一文件且重叠内容一致，就只展示一份上下文；每一帧仍可独立跳转到对应高亮行或在线源码。

Inline tracks follow each call’s entry CPU and recorded depth. Filtering out a call hides its inline slice but keeps its source open in **Selection Details**. When you switch back to a task, its resolved inline tracks can reappear without leaving **Events** or opening **Selection Details**. 内联轨道按各调用的入口 CPU 和实测深度筛选；隐藏调用时，其内联切片也会隐藏，**Selection Details** 仍保留已打开的源码。切回任务时，已解析的内联轨道可以恢复，不会切走 **Events** 或自动打开 **Selection Details**。

When inline information arrives later, the timeline keeps its scroll position. Use **View → Jump to inline tracks** to bring the tracks into view without changing the time range. 异步解析出内联轨道时，时间轴不会自动滚动。可用 **View → Jump to inline tracks** 定位，只滚动纵向轨道，不改变时间范围。

When two recorded calls share a resolved call site, the inline chain stays available while the new function definition loads. Reuse requires the exact recorded site and the same preset; changing the metadata configuration discards the old results. 切换到同一调用点的另一条记录时，已解析的内联链不会因加载新函数定义而消失。只有调用点和预设都相同才复用，元数据配置变更后会重新解析。

连续子调用若属于同一父调用、同一 CPU 和上下文，且记录的返回地址完全相同，则共用一段内联切片。悬停可以区分实测子调用时长和它们之间的空档；双击可放大整段。 / Consecutive children of the same recorded parent on the same entry CPU and in the same context share one inline slice when their recorded return addresses match exactly. Hover distinguishes recorded child time from time between those calls; double-click fits the whole span.

From **Source**, click **Inline tracks** (or **More → Inline tracks** in a narrow pane) to enable and reveal the selected call’s inline tracks in one step. The timeline takes keyboard focus, but keeps the current time window, event selection, and A/B markers. If a CPU or depth filter hides the call, the action explains why without clearing any filters.

也可从 **Source** 点 **Inline tracks**（窄栏中为 **More → Inline tracks**），一步显示并定位当前调用的内联轨道。焦点回到时间轴，时间窗口、选中事件和 A/B 标记保持不变。如果 CPU 或深度筛选隐藏了该调用，只提示原因，不会擅自改变筛选条件。平移或缩放后，内联高亮会重新判断鼠标下是否仍有内联帧，无需重新移动鼠标。

When the **Source** column is narrow, **More** groups **Copy** and the online action; clicking the file location still opens it in the browser. If there is room, **Call Site** and **Definition** remain direct buttons, with the file location on its own row when needed. If the column is both narrow and short, **More** also contains the two jump actions, leaving one toolbar row and more code visible. **Source** 分栏较窄时，**More** 收纳复制和在线打开操作，点击文件位置仍可打开浏览器。空间足够时仍可直接点击 **Call Site** 和 **Definition**；当栏位又窄又矮时，这两项也移入 **More**，让工具栏只占一行，多显示一行源码。

With **More** focused, use `Space` to open it and `Enter` to choose an action. The menu keeps its actions in place while the pane reflows; the toolbar updates after the menu closes. / 焦点在 **More** 上时，按 `Space` 打开菜单，按 `Enter` 执行所选操作。窗格重排不会收走菜单中的操作，关闭菜单后再更新工具栏。

To read long source lines without horizontal scrolling, choose **Wrap long lines** from the code area's context menu or **More** in a narrow column. Turning wrapping off restores the previous horizontal offset without returning to an earlier source line. Resizing the Source column or switching between wide and compact layouts keeps the same source line at the top when possible. Wrapping changes only the display; copied text and line links are unchanged. 想在窄栏里读长行，可以从源码右键菜单或 **More** 启用 **Wrap long lines**。关闭折行会回到原横向位置，同时保留当前读到的行。拖动源码分隔线或切换宽窄布局时，会尽量保留顶部的源码行；折行不改复制的源码和行号链接。

Press `Ctrl+F` in **Source**, or choose **Find in source…** from the code area's context menu or **More**. Search matches the displayed excerpts, not the whole source tree. Use `Enter` or `F3` for the next match, `Shift+F3` for the previous one, and `Esc` to return to the code. The selected call and timeline range stay unchanged. 在 **Source** 内按 `Ctrl+F`，或从源码右键菜单或 **More** 选择 **Find in source…**。查找只在当前展示的片段内进行；`Enter` 或 `F3` 跳到下一处，`Shift+F3` 回到上一处，`Esc` 关闭并回到源码。不会切换调用或改变时间窗口。

Source locations use the theme’s text color, and clickable line numbers stay muted like an editor gutter. Neither is underlined. A muted **↗** marks the linked caption above an excerpt, or the **Open this line online** action if the excerpt is unavailable. Hover over a link to see what it opens; the toolbar location also shows the full path. 源码位置跟随主题文字色，行号使用编辑器式的灰阶；两者都不加下划线。源码片段上方的外链标题用淡色 **↗** 标识，没有本地片段时则把标识放在 **Open this line online** 入口。悬停可查看打开提示，工具栏里的位置还会显示完整路径。

切换调用或预设时，参数名继续在后台解析。**Arguments** 和 **Source** 各自在可见时才排版；重复检查同一次调用的入口或返回事件时，如果配置没变，会复用已加载的详情和阅读位置。 Parameter names resolve in the background as you change calls or presets. **Arguments** and **Source** render when visible; inspecting either endpoint of the same call preserves your place if the config is unchanged.

如果当前预设能确定参数数量，多采集的寄存器槽默认折叠；点击 **Extra slots (not parameters)** 可查看原始值。 When the preset identifies the parameter count, surplus captured slots are collapsed by default; click **Extra slots (not parameters)** to inspect their raw values.

在 **Context & Timing → Scheduling samples** 中，可比较函数入口和返回事件记录的抢占深度、`Need resched` 与 `Preempt resched`。深度是追踪器采样值，可能包含追踪自身的开销；这些值不代表整个调用期间的状态，也不同于 **Off-CPU → Preempted**（调度切出观察）。缺少字段时显示 **Not recorded**，不把未知当成零或未设置。版本相关的 `0x02` 位只显示原始状态，不猜测它是延迟重调度还是旧版 IRQ 标志。

**Context & Timing → Scheduling samples** compares recorded preemption depth and the `Need resched` and `Preempt resched` flags at function entry and return. These are event snapshots, not continuous state or evidence of a scheduler switch-out. The sampled depth can include tracer overhead. Missing fields show **Not recorded**, and the version-dependent `0x02` bit is shown without guessing its meaning.

**Context & Timing** 在打开时才排版。重复选中同一次调用，或切换标签后再回来，不会重置该页的阅读位置。 **Context & Timing** renders on demand. Reselecting the same invocation or switching tabs preserves your place in the pane.

参数值保留十六进制原值。**Recorded slot** 表示目前无法对应到参数名，仍可查看 `argN`；已知原型但只有部分槽位能命名时显示 **Parameter / slot**。超出已解析形参数量的槽位单列。即使有源码，也不代表 BTF 能为此次调用提供参数名。同一函数在不同位置被调用时可复用参数元数据，调用点源码仍分别解析。经过时间来自事件时间戳，与追踪器记录的耗时分别显示。

Argument values are kept in hexadecimal. **Recorded slot** labels raw `argN` values; **Parameter / slot** appears when only some captured parameters have names. Slots beyond a known parameter count are listed separately. Source may be available even when BTF cannot name the arguments. Calls to the same function can share argument metadata while their source locations remain separate. Event elapsed time and tracer-reported duration are shown separately.

在 **Context & Timing** 或 **Call Stack** 中，点有链接的父调用或栈帧可直接查看该次调用，并同步时间轴和原始事件选中项。打开新的调用栈时会定位到选中帧；用标题旁的返回箭头可回到上一条调用原来的标签、页码和滚动位置。CPU 和深度筛选保持不变；若目标切片被隐藏，仍可查看详情，状态栏会提示。未完整记录的帧只显示名称，不提供跳转。

返回上一条调用时，如果预设和源码未变，**Source** 也会回到之前的源码段落和滚动位置。 The back arrow also restores the **Source** excerpt and scroll position if the preset and source are unchanged.

同一份记录里切回先前任务时，若 **Events** 的选中事件没变，会恢复原来的详情页和阅读位置；若选了该任务的新事件，则跟随新选择。保持 **Events** 打开时，不会在后台排版源码。 Switching back to a task resumes its detail page and reading position if the Events selection is unchanged. A newly selected event for that task takes priority. Source stays unrendered behind **Events**.

如果当时正在阅读 **Source**，窄窗会恢复到 **Source**；再拉宽时，左栏也会回到原标签（如 **Context & Timing**）。 When resuming **Source** in a narrow window, widening also restores the previous left-hand tab.

切换宽窄布局时，详情记住上次浏览的窗格，包括源码和等待的 **Related events**，即使焦点已回到时间轴也一样。空间不足时，调用详情使用更短的标签名（如 **Args** 和 **Callees**），让 **Source** 保持可直接点击；悬停可看全名。调用栈只在查看新调用时自动定位；来回切换标签或收起详情，不会打断手动滚动后的阅读位置。

When space is tight, call details shorten labels such as **Args** and **Callees** so **Source** remains directly reachable. Hover for the full names. Resizing preserves the pane you were reading.

If **Selection Details** is both narrow and short, its actions become icon buttons to leave more room for the values. Hover for their labels or for the full task name when only the PID and stream are shown. Drag the divider upward to give the labelled actions their own row without widening the window. If even that row is too narrow, widen the window.

**Selection Details** 又窄又矮时，操作按钮会缩成图标，为参数值留出空间。悬停可查看按钮名称；任务仅显示 PID 和流编号时，悬停可查看全名。向上拖动分隔线，按钮可另起一行并恢复文字标签，不必加宽窗口。如果一整行仍放不下，再加宽窗口。

Click a linked parent or frame in **Context & Timing** or **Call Stack** to inspect that invocation and select it in the timeline and event list. A new stack scrolls to the selected frame. The back arrow next to the title restores the previous call's exact entry or return event, tab, page and scroll position. The time window stays in place when the call overlaps it. CPU and depth filters stay unchanged; the status bar indicates when they hide the target slice. Incomplete frames are shown without a link.

点击 **Context & Timing** 或 **Call Stack** 中的调用链接，会同步 Timeline 和 Events。标题旁的返回箭头恢复原入口或返回事件，以及页签、页码和滚动位置；若调用与当前时间窗重叠，不会把时间轴拉到区间另一端。

**Call Stack** loads up to 64 frames per page, starting at the selected invocation. Use **Older frames** and **Newer frames** to page through the stack, or open the **Frames … of …** menu to jump to the outermost recorded frames or back to the selected frame. Press `Space` when the range button has focus to open its menu. Paging does not change the selected invocation. If recording started inside a call, earlier frames are marked unavailable and only recorded frames are counted.

**Call Stack** 每页最多显示 64 帧，打开时先显示选中的调用。可用 **Older frames** 和 **Newer frames** 逐页浏览，也可打开 **Frames … of …** 菜单，直接跳到最外层已记录帧或返回选中的帧。帧范围按钮获得焦点后，按 `Space` 可打开菜单。翻页不会改变选中的调用。若记录从调用中途开始，会提示更早的帧不可用，且只计入实际记录的帧。

**Direct Calls** lists the selected function's complete immediate child calls in trace order, with elapsed time. Click a child to inspect that exact invocation, or use the back arrow to return to the parent's page and scroll position. Returning to a task also resumes its reading position. Incomplete calls and deeper descendants do not create blank pages. Long scans run in batches and pause while the tab is hidden. The detail links leave A/B and the timeline filters unchanged.

**Direct Calls** 按记录顺序列出已完整记录的直接子调用和经过时间。点函数名查看该次调用，点标题旁的返回箭头恢复上一次调用的原始事件和阅读位置，不改变 A/B 标记或时间轴筛选。切回任务时也会恢复阅读位置。更深层或不完整的调用不会产生空页；扫描较长时分批进行，隐藏标签页时暂停。

选中等待段后，**Wait summary** 显示总离 CPU 时长、已记录的阻塞位置及 I/O wait。有唤醒记录时，比例条沿用时间轴配色，旁边的按钮显示「切出到唤醒」「唤醒到切入」各自的时长。单击按钮或聚焦后按 `Space` 切换检查阶段，不移动视口、原始事件选中项或 A/B；要定位所选阶段，再用 **Locate** 或 `F`。**Related events** 按事件、时间和 CPU 分列，点击事件名可跳到原始记录。宽屏可拖动分隔线调整两栏，窄屏切换全宽标签。缺失的事件标为未记录，不推测原因或阶段。

For an off-CPU interval, **Wait summary** shows elapsed time, recorded blocked location, and I/O-wait status. An observed wake-up adds a proportional bar and duration buttons for both phases. Click a button or press `Space` while it has focus to inspect that phase without moving the viewport, selected raw event, or A/B. Use **Locate** or `F` to bring the chosen phase into view. **Related events** aligns event names, timestamps, and CPUs; click a recorded event to open it in **Events**. Drag the divider to resize both panes in wide windows. Narrow windows use full-width tabs.

选中 **Off-CPU** 切片后，轨道下沿用紫色线标出唤醒过程：虚线从 `sched_waking` 到 `sched_wakeup`，实线从 `sched_wakeup` 到实际切入。只有 `sched_waking` 时，用虚线连到切入，不划分就绪阶段。**Related events** 可分别打开请求、唤醒和切入。仅在请求来自已知任务上下文时显示发起 PID；不会把中断上下文或 `sched_wakeup` 的记录者当作唤醒任务。

The selected **Off-CPU** interval shows a purple line: dashed from wake request to wake-up, solid from wake-up to switch-in. With only a request, the line stays dashed to switch-in and no runnable phase is inferred. **Related events** links each recorded event separately. A requester PID is shown only for a request recorded in known task context.

轨道上方的紫色圆点标出每个事件实际记录的 CPU。圆点与 **Off-CPU** 行按时间对齐，只在两处都可见时绘制；折叠 CPU 后仍可保留固定轨道上的圆点。选择等待不会改变轨道布局、缩放或 A/B。 / Purple dots link the selected wait to the CPUs that actually recorded each event, including pinned tracks. Hidden tracks and out-of-view events are not drawn. Selecting a wait leaves the layout, zoom, and A/B unchanged.

悬停圆点可看事件名、CPU 和时间。单击在 **Events** 打开原始行；多个端点重叠时，先按名称和时间选择。原有筛选保留，筛选隐藏的事件以预览显示。从圆点开始拖动仍可缩放。 / Hover over a dot for its event, CPU and timestamp. Click to open the original row in **Events**, or choose an event from the menu if dots overlap. Existing filters are preserved, and a filtered-out row appears in the selection preview. Dragging from a dot still zooms.

切到其他任务再回来时，仍可从同一等待阶段、页签和滚动位置继续查看，无需重新找到原始事件。 Returning to the task restores the inspected wait phase, tab, and reading position in both panes without replacing the selected raw event.

轨道较少时，**Selection Details** 会借用时间轴下方的空白，最多占工作区高度的一半。轨道较深时仍用常规比例；拖动分隔条后尊重手动比例，双击可恢复自动布局。 **Selection Details** uses spare height below short timelines, up to half of the workspace. Deep tracks keep the regular split, and dragging the divider overrides automatic sizing until you double-click to reset.

阶段按钮在详情标题区，窄窗下查看 **Related events** 时也能直接切换。详情区较矮时，**Locate**、**Events** 和 **Analyze** 缩成图标，为事件行留出空间；悬停可查看按钮说明。切换阶段保留当前标签和阅读位置，不移动原始 **Events** 选中行。 The phase buttons stay in the header even when **Related events** is open. In a short, narrow pane, **Locate**, **Events**, and **Analyze** use icons to leave more room for the rows; hover for their labels. Switching phases keeps your tab, reading position, and selected row in **Events**.

在 **Events** 中选中阻塞原因、唤醒或 `sched_switch` 事件，再点 **Inspect**，也可用右键菜单的 **Inspect wait in FuncGraph**。唤醒事件定位被唤醒的任务；`sched_switch` 可选择切出或切入的 PID。必要时调整时间范围以显示对应阶段，而非只跳到事件时间。反查保留点中的原始事件和 A/B 标记；没有完整配对时会提示。 In **Events**, select a blocked-reason, wake-up, or `sched_switch` event and click **Inspect**, or use **Inspect wait in FuncGraph** in the context menu. Wake-up follows the target task, not the waker. For `sched_switch`, choose the outgoing or incoming PID. The view fits the relevant phase if needed, keeps the selected event and A/B markers, and reports when there is no complete recorded interval.

### Kernel preset / 内核预设

Use the same kernel build as the recording. Create a preset with `fgreport init`, then use it at launch or choose **Preset** in **Selection Details** when inspecting a function:

```bash
./fgreport init my-kernel --vmlinux /path/to/vmlinux --kernel-src /path/to/linux
./fgreport kernelshark --preset my-kernel /path/to/trace.dat
```

The picker updates source locations (function and recorded return site), the BTF prototype, and available argument names for the selected slice without changing the trace selection, viewport, or A/B markers. Lookup runs in the background; captured values remain available if metadata cannot be resolved. Native lookup uses `vmlinux`, BTF and source settings, not HTML-specific filters or render options. **Analyze with FuncGraph** starts with the same preset choice and lets you override it.

切换调用时，详情先显示记录到的原始值；旧调用的慢查询不会挡住新调用的源码和参数名。 When browsing calls, recorded values are available immediately. A slow lookup for an earlier call does not hold up source and argument names for the new selection.

请为记录选择同一次内核构建对应的 `vmlinux`。可以在启动时选择，也可以在 **Selection Details** 查看函数时通过 **Preset** 切换；当前切片的调用位置、函数定义、BTF 原型和可用的参数名会后台更新，不改动选中事件、视口或 A/B 标记。元数据无法解析时，仍可查看原始字段。HTML 专用的过滤和显示选项不会应用到原生视图。打开 **Analyze with FuncGraph** 时会带入当前选择，也可为该次导出单独修改。

**Arguments** 不需要等 **Source**：原型和参数名解析完就会显示，即使源码仍在查找。源码查找失败也不影响已解析的参数。 **Arguments** shows the prototype and parameter names as soon as they resolve, without waiting for **Source**. A source lookup failure leaves the resolved arguments available.

在窄窗口中，如果 **Source** 页没有打开，只解析参数和原型。打开 **Source** 或点击内联切片后才查询源码。宽窗口同时显示 **Source** 时会照常加载；已解析的结果可直接复用。 In the compact layout, a hidden **Source** tab only requests parameter names and prototypes. Opening **Source** or clicking an inline slice starts the source lookup. The visible Source pane in a wide window loads as usual, and resolved previews are reused.

源码查询报错时，可直接点 **Source → Retry source**，不用切换预设或重选切片。重试不会移动选中事件、视口或 A/B；同一配置下，已解析的参数和源码片段会保留。 If a lookup fails, choose **Source → Retry source** without switching presets or reselecting the call. This leaves the original event, viewport and A/B markers unchanged, and keeps resolved arguments and excerpts while retrying the same configuration.

切换 **Preset** 时，旧预设尚未完成的查询会取消，新预设不必排队等待。配置没变时，切回 **Selection Details** 会保留已加载的参数和源码；如果在其他页修改了配置，切回来时会重新查询，不用重选调用。重新打开 trace 会清空预览缓存。 Switching **Preset** cancels a pending lookup for a different preset. Reopening **Selection Details** reuses loaded arguments and source when the config is unchanged, or refreshes them if it changed while you were on another page. Opening a trace clears the preview cache.

连续查看同一预设的多个函数时，会复用符号索引和 `addr2line` 进程。解析器空闲后会自动退出以释放调试信息占用的内存；已解析的预览仍可直接显示。切换预设或修改配置会重新初始化。 Consecutive lookups reuse a symbol index and `addr2line` process for the active preset. The process exits when idle to free debug-data memory; cached previews remain available. Changing the preset or config starts a new session.

如果大 `vmlinux` 的源码首次打开较慢，可以在对应预设中加 `llvm = 1`，使用已安装的 `llvm-addr2line`。若工具名带版本后缀，例如 `llvm-addr2line-20`，则用 `llvm = -20`；也可用 `llvm = /opt/llvm/bin/` 指定目录。该设置同时适用于原生详情和 `--fast` HTML 报告。未配置时仍用 GNU 工具链（包括 `cross-compile`）。如果所选工具未安装，**Source** 会指出缺少的命令，**Arguments** 仍可使用。

For a slow first lookup on a large `vmlinux`, set `llvm = 1` in its preset to use an installed `llvm-addr2line`. Use `llvm = -20` for `llvm-addr2line-20`, or `llvm = /opt/llvm/bin/` for a specific tool directory. The same setting applies to native details and `--fast` HTML reports. Without it, the GNU toolchain (including `cross-compile`) remains the default. If the chosen tool is missing, **Source** names it and **Arguments** remains available.

**Configured default** follows `FG_PRESET` or the `[fgreport]` default. **No preset** (or `run.sh --no-preset`) skips the named preset but still uses `[default]`. To use a different config file, pass `run.sh --config FILE`. **Configured default** 遵循 `FG_PRESET` 或 `[fgreport]` 默认值；**No preset**（或 `run.sh --no-preset`）只跳过命名预设，仍读取 `[default]`。如需指定其他配置文件，使用 `run.sh --config FILE`。

Restoring a session also restores its Timeline preset choice, including **Configured default** and **No preset**. If the named preset is missing from the current config, KernelShark falls back to **Configured default** and shows a notice. Explicit launch flags `--preset NAME` and `--no-preset` take precedence over the session; older sessions without a saved choice leave the current preset unchanged.

恢复会话时也会恢复 Timeline 的预设选择，包括 **Configured default** 和 **No preset**。如果当前配置中已没有原先选中的命名预设，会回退到 **Configured default** 并提示。启动时显式传入的 `--preset NAME` 和 `--no-preset` 优先于会话；未保存预设的旧会话不改变当前选择。

### Timeline Shortcuts / 时间轴快捷键

Opening a recording focuses the timeline, whether you launch with a trace, pick a recent recording, use **Open Trace File…**, or drop a file. You can use shortcuts immediately without clicking the graph or expanding a FuncGraph track. In **Events** and **Call Tree**, use `W`/`S` to zoom, `A`/`D` to pan, and `0` to fit the timeline without leaving the list. Arrow keys and `Home` still navigate the list; `+`/`-` expand or collapse calls in **Call Tree**. Search fields and menus keep their normal keyboard behavior.

启动时直接加载 trace、打开最近记录、通过文件对话框打开或拖入文件，都会在打开成功后将焦点交给时间轴。不必点击主图或展开 FuncGraph 轨道，就能使用快捷键。在 **Events** 和 **Call Tree** 的列表中，可用 `W`/`S` 缩放、`A`/`D` 平移、`0` 回到全图，不必切走焦点。方向键和 `Home` 仍用于列表导航；在调用树里，`+`/`-` 仍用于展开或折叠分支。搜索框和菜单不受影响。

Press `?` to open **Keyboard Shortcuts** on the **Timeline**, **Events**, **Call Tree**, or **Workspace** tab, depending on where you are working. The **Call Tree** toolbar also has a **?** button. Arrow keys switch tabs; `Esc` closes the guide and returns focus to the original control. The menu entry **Help → Timeline Shortcuts** starts on **Timeline**.

按 `?`，帮助会根据焦点打开 **Timeline**、**Events**、**Call Tree** 或 **Workspace** 页签。调用树工具栏也有 **?** 按钮。方向键切换页签，`Esc` 关闭并回到原来的控件。也可以从 **Help → Timeline Shortcuts** 打开时间轴快捷键。

不记得菜单位置时，按 `Ctrl+Shift+P`（**Tools → Command Palette…**）搜索当前可用的命令。可搜 `时间` 跳到时间点、`CPU` 或 `类型` 打开 Events 筛选、`分析` 统计当前时间窗。方向键选择，`Enter` 或双击执行，`Esc` 返回原控件。 / Use `Ctrl+Shift+P` to search available commands for navigation, Events filters and analysis. Try `time`, `CPU`, `type` or `analyze`.

搜索 `可见 时间`，可在 **Follow visible time in Events**（缩放、平移时自动更新）和 **Capture visible time for Events**（固定当前区间）之间切换。搜索 `全部 时间` 可解除时间限制，保留 CPU、事件类型等其他筛选。这些命令只改 Events，不移动时间轴或 A/B。 / Search `visible time` to follow or capture the timeline's visible range in Events, or `all time` to remove the time limit without clearing the other filters. These commands leave the timeline and A/B unchanged.

| Keys | Action / 用途 |
| --- | --- |
| `W` / `+` / `=` · `S` / `-` | Zoom at the pointer, or at the center if it is outside the plot · 以鼠标指向的时间点放大／缩小；鼠标不在绘图区时用视口中心。 |
| `A` / `←` · `D` / `→` | Pan left / right · 向左 / 右平移；可长按。 |
| `F` | Fit the inspected FuncGraph slice or wait phase and reveal its lane; otherwise fit A–B · 聚焦当前检查的切片或等待阶段并滚动到对应轨道；没有活动选区时放大 A–B 区间。 |
| `Ctrl+F` | Open Find for the focused view: the timeline or **Events** · 打开当前视图的查找：时间轴或 **Events**。 |
| `Ctrl+K` | Find a timeline track by task name, PID, or CPU · 按任务名、PID 或 CPU 查找时间轴轨道。 |
| `F3` / `Shift+F3` | With Find open, step to the next / previous match from the timeline or query field · 查找栏打开时，从时间轴或查询框跳到下一条 / 上一条匹配。 |
| `F6` / `Shift+F6` | Switch focus between the timeline and the current details page. Reopens details if collapsed and returns to the last focused control · 在时间轴和当前详情页之间切换焦点；详情收起时会展开，并回到上次聚焦的控件。 |
| `0` / `Home` | Fit the entire trace · 显示全图。 |
| `Enter` | On the timeline, open **Selection Details** for the selected call or wait without changing the view or A/B. In **Events**, inspect the selected event · 在时间轴上打开选中切片的详情，不改变时间范围或 A/B；在 **Events** 中查看选中事件。 |
| `,` / `.` | Previous / next function slice on this depth lane · 跳到当前深度轨道上符合 CPU 筛选的上一条／下一条函数切片。 |
| `Alt+←` | In Events or Selection Details, use the visible **Back to …** action · 在 Events 或 Selection Details 中触发当前可见的返回按钮。 |
| `Alt+Shift+←` | **Back to view** restores the timeline before a jump. If you started in **Analysis**, it also returns focus to the original control when it is still visible · 恢复跳转前的时间轴；若从 **Analysis** 发起且原控件仍可见，键盘焦点也回到原控件。 |
| `?` | Open shortcuts for the focused view · 查看当前视图的快捷键。 |

找不到某条轨道时，按 `Ctrl+K` 或打开 **Plots → Find track…**。输入任务名、`pid42` 或 `cpu4`，按 `↑` / `↓` 选择，再按 `Enter` 定位。定位不改变时间窗、Events 选择或 A/B。勾选 **Include unplotted tasks** 可搜索尚未绘制的任务；结果边读边显示，可以提前选择，后续结果不会顶掉当前高亮项。只有确认 **Add and show track** 才会添加轨道；用 `Ctrl+Enter` 可打开该任务的 **FuncGraph Timeline**，无需添加永久轨道。

Press `Ctrl+K` or choose **Plots → Find track…** to search by task name, `pid42`, or `cpu4`. Use `↑` / `↓` and `Enter` to locate a track without changing the time window, Events selection, or A/B. **Include unplotted tasks** streams results as they are found without replacing the current highlight. Confirm **Add and show track** to add a track, or use `Ctrl+Enter` to open **FuncGraph Timeline** for the task without adding a permanent track.

在时间轴上按住左键横向拖动，可放大指定时间段，包括纳秒级短区间。拖框只改变时间窗，不会替换选中项或滚动 **Events**。平移、缩放和回到全图都不会移动 A/B 标记。`Ctrl+A`、`Ctrl+B` 用于切换活动标记；追加记录使用 `Ctrl+Shift+O`（**File → Append**）。 Drag horizontally with the left mouse button to zoom into a range. This leaves the selected event, Events scroll position, and A/B markers unchanged.

宽窗中，缩放、平移和 A/B 标记共用一行；窄窗分行显示，仍保留 **Marker A**、**Marker B** 的完整时间戳和差值。Events 的 **Move timeline** 和 **Inspect** 也可以独立换行，查找进度和结果不被挤掉。 Narrow windows wrap the A/B controls without hiding the timestamps or delta. Events can move **Move timeline** and **Inspect** to their own row without hiding search progress or results.

从详情跳到同一次调用的入口、返回，或同一等待阶段的原始事件后，可直接在 **Events** 里按 `F`，无需切回时间轴。选择无关事件后，`F` 恢复为聚焦 A–B；如果活动切片被筛选隐藏，则提示原因，不改变视口。 From the related original event in **Events**, `F` still fits the inspected call or phase without stealing table focus. An unrelated event restores A–B fit.

阅读 **Selection Details** 正文（包括调用栈、源码和等待详情）时，可以直接用 `W` / `S` 缩放、`A` / `D` 平移、`0` 回到全图。按 `F` 聚焦详情当前显示的调用或等待阶段，即使 **Events** 当前选中的是其他行。焦点和阅读位置留在详情；方向键、`Home` 与翻页键仍用于阅读。 In **Selection Details** text panes, `W` / `S`, `A` / `D`, and `0` still control the timeline. `F` fits the call or wait phase shown in the pane, even if Events has a different row selected. Focus and reading position stay in the pane, and arrows, `Home`, and page keys still navigate the text.

时间轴放大到 **1 ns / 逻辑像素** 后还能继续放大，最窄可显示 **1 ns 的时间窗口**；标尺到达上限会显示 **Max · 1 ns**。双击切片或选中后按 `F`，可以直接放大该次调用；有足够空间时，函数名会从旁边移回切片内部。放大不改变记录的时间戳或耗时，也不会把时间戳相同的事件分开。零时长调用仍可通过悬停或详情读取全名。

The timeline keeps zooming past **1 ns/px**, down to a **1 ns window**. Double-click a slice or select it and press `F` to fit it. Its name moves inside the slice when there is room. Recorded timestamps and durations are unchanged, and events with identical timestamps stay together.

灰色块表示多个调用挤在同一个像素里。单击通常会继续放大；如果调用的时间戳完全相同，或者已经放到最细，单击会列出块内的调用。列表显示函数名、耗时和 CPU；选中后直接查看该次调用的详情，不改变时间范围或 A/B 标记。

## Range analysis / 区间分析

**只想知道某个 CPU 在一段时间内记录了哪些事件？** 在 **Events** 中右击该 CPU 的任一事件，选 **Analyze events → Count event types on CPU N**。不用展开 FuncGraph 任务。两个 A/B 标记有效且时间不同则统计两者之间，否则统计当前可见时间窗。要统计该行所属的整个记录流，选 **Whole stream → Analyze**，不用缩放时间轴。可进入 **Instances… → Distribution** 查看事件集中在哪一段，或按 `Alt+←` 回到右击的原始行。

从 Events 发起计数时，扫描期间焦点在 **Cancel**；有结果后焦点自动到结果表。按方向键选类型，按 `Enter` 打开首条原始事件，按 `Alt+←` 回到刚才的结果。扫描时主动换焦点则不自动跳转。

独立事件分析左上角显示文件名和命名缓冲区，悬停可看完整路径。打开多条流时，可直接从下拉框切换并重新统计，不用返回 **Events**。切换沿用已分析的起止时间；若选的是 **Whole stream**，则改为新流的完整范围。目标流有原 CPU 时保留，否则回到 **All CPUs**。旧流的基线不会沿用，时间轴和 A/B 不动。

**从异常区间找原因。** 先展开目标任务，再用时间轴上的 **Analyze range**（窄窗中显示为 **Analyze**）汇总当前可见时间窗。要分析一小段，按住 `Shift` 拖动时间轴，或在下拉菜单选择 **Select on timeline…** 后直接拖动。松手后选择查看原始事件、分析函数调用或分析 Off-CPU 等待。未展开任务时也可以查看事件；其他 Events 筛选不变，点 **Undo scope** 恢复原范围。普通拖动仍用于缩放；`Esc` 取消框选，不改时间窗或 A/B。

**复用同一段时间。** 在 **Analysis** 点 **Browse range in Events**，用当前分析结果的时间范围查看原始事件。在 **Events** 的时间菜单里，选 **Analyze expanded task in this range** 可将当前范围交给已展开的任务分析。两种跳转都不改变时间轴，按 `Alt+←` 返回原页。任务分析使用时间轴的 CPU／深度设置，不使用 Events 的筛选条件。

从 **Call Tree**、任务的 **Analysis**、调用／等待切片或轨道时间列打开的 Events 区间，校时时会跟随原记录流。从展开的 FuncGraph 任务轨道开始框选再打开 Events，也是如此；从其他轨道或标尺框选仍使用全局时间。**Undo scope** 会恢复校时后的区间，会话保存也保留区间所属记录流。用于校时的记录流不会额外筛掉其他流的事件。

想看这段时间内的调用层级？框选后选 **Open range in Call Tree**，从 **Events → 时间菜单 → Analyze expanded task in this range → Call Tree** 打开，或直接点 **Analysis** 结果旁的 **Call Tree**。调用树锁定原区间和当时展开的任务，平移、缩放、移动 A/B 或追加记录都不会改范围。在任务轨道上框选的范围随该录制流的时钟偏移移动；全局框选保持原时间。经 **Analysis** 或 **Events** 中转也保留原来的时钟来源，不会因换了分析任务而改变。打开替代记录会清除区间。点 **Captured range** 可查看同一区间的原始事件，或在该任务仍展开且有调度记录时分析 Off-CPU 等待；点 **Use timeline or A/B range** 恢复调用树原来的取范围方式。调用树保留完整调用层级，不套用 Events 的类型筛选。

较长且工作量已知的扫描会显示进度；其他扫描仍显示正在分析。总览中已完成的项目可以先打开。切到其他页签时，Analysis 暂停扫描，回来从原进度继续；也可以点 **Cancel** 停止。 Long scans show progress when the amount of work is known. Open completed overview results without waiting for the remaining scans. Switching away from Analysis pauses its work; returning resumes it, or use **Cancel** to stop.

要分析两个事件之间的区间，在 **Analysis** 选择 **Between A/B**，放好 A/B 后点 **Analyze**。也可以右击函数或等待切片，选 **Analyze this interval**，直接用该切片的完整范围，不占用 A/B。**Whole task** 覆盖当前任务的完整记录。工具栏空间不足时，可从 **Tools → FuncGraph Range Analysis** 打开。

已打开 **Selection Details** 时，点标题旁的 **Analyze**，即可汇总当前调用或正在查看的等待阶段，不用回到时间轴右击。按 `Alt+←` 回到原详情和按钮焦点；时间轴、A/B 和 Events 阅读位置不变。

在同一任务中再次分析近期区间时，若起止时间、指标和相关 CPU、调用深度筛选相同，会复用已完成的分组结果，不重扫记录。单区间视图还会恢复筛选、排序、页码、选中行和滚动位置；对比视图不会套用单区间的阅读位置。重载或重建任务索引会清除缓存。

追加录制或调整时钟偏移后，函数调用、Off-CPU 等待、CPU 活动和事件计数会在原任务索引完成后重新计算。当前区间和已固定的基线分别保留自己的时钟来源与分析筛选；恢复 CPU 分析沿用原等待阶段和实际恢复的 CPU。仍在结果里的实例可继续定位到原始事件。换任务或打开替代录制会清除旧分析。

**不确定从哪个指标入手？** 用 **Analyze range ▾ → Range overview** 查看当前可见区间；也可以在 **Analysis** 中选择 **Range overview**，用已框选的区间或 **Between A/B** 运行。总览把函数调用、Off-CPU 等待、CPU 运行段和事件计数并列在同一个时间范围内，标出每项最靠前的组以及已知的数据缺口。调用和等待仍按当前任务的筛选统计，CPU 活动沿用时间轴的 CPU 筛选，事件统计覆盖当前记录流的所有 CPU。

任一指标算好后，就可以点 **View groups**，不用等其余指标。明细沿用原先捕获的时间范围，即使已经平移；优先复用已算好的分组，超过缓存容量才单独重算该指标。定位原始记录后，**Back to view** 恢复时间窗；**Back to overview** 保留已完成的结果，并从暂停处继续未完成的指标。也可以用 **Cancel** 停止总览。

在明细左上角可直接切换到已经算好的其他指标，无需先返回总览。每项保留自己的文本和类别筛选、排序、页码、选中组及滚动位置；只有在重新捕获区间时才开始新的结果视图。

追加录制或调整时钟偏移后，总览会按原区间和筛选重算四项指标。全局区间保持原时间，绑定区间只跟随自己的录制流。重算后返回原来的总览或分组；仍匹配的实例继续链接到原始事件。重算不会切换当前详情页签，打开替代录制则清除旧总览。

分组结果超过 300 条时，表格底部的 **Previous page / Next page** 可以浏览全部结果，并显示当前名次和匹配总数。翻看相邻页会复用近期的排序结果，不重读 trace，也不移动时间轴或 A/B 标记。排序和筛选作用于全部分组并从第一页开始。区间对比同样支持分页，包括仅在其中一侧出现的分组。追加录制或校时后，仍匹配的选中组会按新名次回到所在页；若它不再匹配，则优先返回原页首分组所在页，不会打开其他组的实例。

如果校时打断了正在处理的翻页请求，分析完成后会从原页首分组的新位置继续翻页；若已没有对应的相邻页，则保留恢复后的当前页。

在事件实例列表中，如果分析范围相对于被统计录制流的时钟保持不变，重新索引会用实际的边界事件继续尚未完成的翻页；其他录制流的记录移入或移出该边界附近不会造成漏页或跳过事件。如果校时改变了**整个区间**的匹配结果，翻页会按新结果重新定位原页；若对应方向不再有相邻页，则停在恢复后的页，保留滚动位置，以及仍在该页的选中实例。此规则也适用于调用、等待和 CPU 运行段的实例列表。

**Function calls** 表与时间轴一样省略已知编译器后缀，但同名变体仍分开统计。悬停或复制表格可查看原始符号；在 **Filter** 输入 `=完整符号`（例如 `=worker.isra.0`），可区分大小写、只看该变体。

想知道某个热点函数还在哪里被调用，右击分组或实例行，选择 **Find this function**。它用原始符号在整个当前任务中精确查找，保留当前 CPU、深度和 Find 的时长筛选。打开查找不跳转；选择匹配后，`Alt+←` 回到原来的分组或实例行。用 **Back to view** 单独恢复时间窗。

结果表的数字列不会因翻到短数值而缩窄。可拖动表头分隔线设定列宽，或双击分隔线适配当前页；单区间、对比总量和按时间归一化对比各自记住列宽。列太窄时，悬停可查看完整数值。

右击分组或实例行即可查看可用的跳转操作，不必先去工具栏。选 **Copy row**（表格聚焦时也可按 `Ctrl+C`）或 **Copy page**，可复制带列标题的制表符分隔文本。**Copy page** 只复制当前页，保留显示顺序和单位，不重读 trace。

- **Function calls** 按函数统计次数、总耗时、最长耗时；统计完整调用与所选范围的重叠部分，含子调用和等待，不能当作 CPU 耗时，各行也不能直接相加。沿用时间轴的入口 CPU 和调用深度筛选。
- **Off-CPU waits** 按等待阶段或阻塞位置汇总，可区分“阻塞至唤醒”和“唤醒后等 CPU”。记录未提供位置时显示 **unknown location**。CPU 筛选按切出 CPU；调整调用深度不影响等待分析。
- **CPU activity** 查看当前记录流内各 CPU 在该区间运行了哪些任务，按 CPU 和 PID 汇总运行段数、调度时长及最长运行段，单列 **Idle**。分析栏默认用 **Timeline CPU**；也可选 **All recorded CPUs** 或具体 CPU，点 **Analyze**，不用改时间轴。右击 **Woken**、**Runnable** 或 **Preempted** 切片，选 **Analyze resume CPU**，直接看该任务恢复运行的 CPU 在等待期间运行了谁；这个快捷入口不改普通范围的 CPU 选择。恢复 CPU 不一定是任务整个等待期间所在的队列，结果也不是阻塞原因。统计只使用同 CPU 上可配对的 `sched_switch`，丢失、不匹配或没有边界的时段不作推算。用 **Whole stream** 可分析该记录流，不混入其他已打开的流。
- **Trace events** 按 `子系统:事件名` 统计选中区间内的原始记录。比如想知道卡顿期间哪个事件最密集，框选区间后选 **Trace events → Analyze**；也可以点 **Analyze range ▾ → Analyze event types** 汇总当前可见区间。**All CPUs** 下拉框只列出当前记录流中实际有记录的 CPU；不受时间轴或 Events 页筛选影响，也不会修改它们。两端时间戳均包含；若区间内报告丢失，结果会提示计数不完整。用 **First in Events** 查看该组首条原始记录；进入 **Instances…** 后可按 **Earliest first** 或 **Latest first** 浏览，每页 300 条，包含时间戳、CPU 和 PID。在分布图选中时间桶时，只翻阅桶内记录。

  主动选中事件后切换时间顺序，会跳到该事件在新顺序中的页并保持选中；如果只有默认高亮，则从新顺序的第一页开始。如果在新页加载完成前切回原顺序，会立即恢复原页、选中项和滚动位置，不必重读记录。

  已有完整分布统计时，翻页会跳过不含该事件的桶间记录；没有可用统计时仍按原始记录扫描，不影响结果或丢事件提示。
- 在事件分析页切换 CPU 会按同一时间段更新，并清除旧 CPU 的基线；改时间轴上的 CPU 或深度则保留独立的事件分析结果、基线和当前实例。切回最近分析过的同一记录流、CPU 和时间段时，直接复用完整结果；要重新取当前视口或 A/B，才点 **Analyze**。
- 在窄窗里，如果摘要和对比控件并排会占用更多高度，控件会换到下一行。完整时间戳和数据丢失提示仍直接显示，不用悬停查看。
- 想找出事件在哪一段突然变密，进入 **Instances… → Distribution**。悬停柱子可看起止时间和计数；点击柱子或用下拉框选一段，实例列表只显示该段，主时间轴标尺用橙色标出可见部分。选中时间段不会自动缩放；要看这段前后的调度或函数切片，点 **Zoom to bin**，再用 **Back to view** 恢复原时间窗。全程不改 A/B；再点同一根柱子或选 **Entire range** 可取消分段筛选。图表按需计算，已知丢失会标为 **partial data**。
- 不用逐根比较柱子：点 **Peak** 选择计数最高的时间桶。并列时选最早一桶。它只筛选实例，不缩放时间轴，也不改 A/B。
- 调用、Off-CPU 等待阶段和 CPU 运行段也支持 **Distribution**。图表统计每段的开始次数，不是这一段内的总耗时。原分析区间开始前已在进行的实例单独提示，仍可在 **Entire range** 查看。选择柱子后直接定位到对应时段的开始记录，不必从分析区间开头重扫；列表中的耗时仍按原分析区间计算。
- 想知道同一段时间还发生了什么，点 **Analyze bin**。它只分析选中柱子的时间段，显示函数调用、等待、CPU 活动和事件总览；事件总览统计该记录流的所有 CPU。用 **Back to distribution** 返回原分布图，不改变选中的实例、时间窗、A/B 或已固定的基线。在同一次下钻中，再次打开最近分析的桶会恢复原页面；未完成的扫描从离开处继续，不从头读取。

追加录制或校时后，若分布区间相对被分析录制流的时钟不变，**Analyze bin** 会按新索引重算，保留原桶、桶内页面和筛选；双区间两侧分别恢复。若校时改变了对应分布区间的相对位置，则退回该区间的实例列表，不沿用旧桶。
- 在 **Analysis** 内，`Alt+←` 可逐层返回到当前页的上一级，恢复之前的控件焦点。若顶部仍显示从 **Events** 或 **Selection Details** 返回的入口，快捷键优先执行那条跨页返回。
- 在结果区，用 **All phases** 选等待阶段、**All CPUs** 选要显示的 CPU 活动组，或用 **All subsystems** 选 `sched`、`ftrace` 等事件子系统。可以同时用 **Filter groups…** 搜索组名。例如：选 `sched` 后输入 `wakeup`，只看该子系统中的唤醒事件。结果筛选只过滤已分析出的组，与上方的扫描 CPU 范围不同；对比模式会列出任一侧出现的类别。
- 想排除只有短调用或短等待的组，用 **Filter…** 旁边的 **Duration** 选择门槛，例如 **≥ 100 µs**。只要组内有一个实例在分析范围内的耗时达到门槛，就保留该组；总耗时、次数和实例列表不变，也不用重新点 **Analyze**。对比时任一侧达到门槛即可；如果只有基线达到，**Show longest** 和 **Instances…** 会先打开基线。
- 选中分组后点 **Show longest**、双击或按 `Enter`，定位该组在分析范围内耗时最长的实际事件。若当前 CPU 或深度筛选挡住目标，只临时调整挡住它的筛选。按 `Alt+Shift+←` 或点 **Back to view** 恢复原时间窗、滚动位置和临时改动的筛选，保留 A/B 和当前选中项。从表格按 `Enter` 跳转再返回后，可以直接用方向键选择下一项。
- 分析保留已捕获的范围和筛选；平移、移动 A/B 或切换时间轴 CPU / 深度都不会改写现有结果。点 **Analyze** 才重新取值。固定的基线会保留，但调用和等待分析只在相关筛选一致时显示对比。
- 想比较同一组内的多次调用、等待或运行段，选中结果点 **Instances…**。列表仍使用原分析范围，显示原始起止时间与区间内耗时，按 **Longest first** 或 **Earliest first** 每页浏览 300 条。首次翻到未缓存的页时，一次按需扫描最多准备四页，连续翻页不用逐页重扫。选中分布图的时间桶后，只浏览在桶内开始的区间，耗时仍按原分析范围裁剪。用 **Show on timeline** 或双击定位具体事件；**Back to groups** 保留分组筛选和排名，**Back to view** 恢复时间窗。
- 用 **Back to groups** 返回后，再打开同一已完成的实例列表（对比时同一侧），可回到原页、选中行、滚动位置和分布桶，不重扫记录。标尺上的桶标记只在下钻时显示；离开尚未完成的实例扫描仍会取消扫描。
- 想读函数参数、源码或等待原因，不必先在时间轴找切片。点 **Show longest** 或 **Show on timeline** 右侧的箭头，选 **Inspect call** 或 **Inspect wait**，直接打开对应详情，不缩放、不改 A/B。按 `Alt+←` 回到原分组或实例列表。
- 在 **Trace events** 中，用 **First in Events**、**Open in Events** 或在结果行按 `Enter` 查看原始字段；要跳到时间轴，再从右侧箭头选 **Show first on timeline** 或 **Show on timeline**。其他指标仍从箭头菜单选择 **Open in Events**。查看原始字段不移动时间轴、不改 A/B；如果筛选隐藏了该行，Events 会显示预览，不清除筛选。用 **Back to Analysis** 或 `Alt+←` 回到刚才的结果和键盘焦点。
- 想在 **Events** 接着浏览同类型记录，从结果右侧箭头选 **Filter Events to this type**。这会设置 Events 的事件类型下拉框，范围与手动选下拉项相同，不限于分析区间或当前记录流。原有 CPU 和原生筛选继续生效；返回分析不清除新设的类型筛选。如果最初从 Events 启动分析，还可从分组页返回启动时的原始事件。
- 想查看某个统计结果中的全部原始记录，选 **Browse matching events**。它把分析的来源、CPU、类型和时间范围一次带入 Events；如果选了分布图中的时间桶，则只查看该桶。原生筛选继续生效，所以表中可见条目可能少于统计数。按 `Alt+←` 返回原分析位置，Events 筛选会保留。即使调过来源、CPU 或事件类型，点 **Undo scope** 仍可恢复下钻前的四项筛选、选中事件和滚动位置，不影响原生筛选或时间轴。箭头内的 **Clear filters** 是清空这四项，不是撤销。
- 已在 **Selection Details** 查看等待时，切到 **Woken**、**Runnable** 或 **Preempted** 阶段，点 **Analyze resume CPU**（窄窗口显示为 **CPU**），即可查看任务恢复运行的 CPU 在这一阶段运行了谁。**Back to Selection Details** 或 `Alt+←` 回到原阶段，不改时间轴、A/B 或 CPU 筛选；**Blocked** 阶段不提供此操作。
- 文本记录声明本地时钟或时钟声明冲突时，只有阶段两端都记录在恢复 CPU 上才提供 **Analyze resume CPU**；切换阶段和查看原始事件仍可用。 / With a local text clock or conflicting clock declarations, **Analyze resume CPU** requires both phase boundaries to be recorded on the resume CPU. You can still select the phase and open its original events.
- **Off-CPU waits** 统计排除上述时钟条件下两端位于不同 CPU 的阶段，并显示排除数量。同 CPU 阶段仍计入统计。 / **Off-CPU waits** excludes phases with endpoints on different CPUs under those clock conditions and reports how many it omitted. Same-CPU phases still contribute.
- 时间轴悬浮提示和聚合列表也把这些跨 CPU 时长标为 **Unverified**。原始阶段仍可选中，但 **Select longest** 不会按这些时长排序。 / Timeline tooltips and grouped wait lists label those cross-CPU durations **Unverified**. You can still select the recorded phase, but **Select longest** ignores its duration.
- 如果再从结果打开原始事件，按两次 `Alt+←`：第一次回到刚才的 **Analysis** 分组或实例，第二次回到原等待阶段。手动切换顶层标签会清除这条返回路径。

Expand the task and click **Analyze range** (shown as **Analyze** when space is tight). To use a smaller interval, `Shift`-drag across the timeline or choose **Select on timeline…** and drag. On release, pick **Browse Events in this range**, **Analyze function calls**, or **Analyze off-CPU waits**, depending on what the recording contains. Browsing Events also works without expanding a task. It sets a fixed time range and preserves the other Events filters; **Undo scope** restores the previous range. Press `Esc` to dismiss the menu without starting an analysis or changing the viewport or A/B.

Use **Browse range in Events** to see raw events for the current Analysis result. In the opposite direction, choose **Analyze expanded task in this range** from the Events time menu. Task analysis uses the timeline's CPU and depth settings rather than Events filters. Press `Alt+Left` to return to the originating page.

Ranges from a call or wait slice, a resume-CPU phase, or a track column follow the originating recording when its clock offset changes. The same applies when a range drag starts on the expanded FuncGraph task track. Drags started elsewhere and ordinary fixed time filters use global time. **Analysis**, **Call Tree**, and **Events** preserve the range's original clock source as you move between them; it can differ from the recording being analyzed. **Undo scope** restores the adjusted range, and saved Events scopes retain the clock source. The clock source does not filter out other streams.

To see the call hierarchy for that interval, select **Open range in Call Tree** after dragging a range, use **Analyze expanded task in this range → Call Tree** from the Events time menu, or click **Call Tree** beside a completed task analysis. Panning, zooming, moving A/B, and appending a recording preserve the captured bounds and task. A global range keeps its original times; a range bound to a recording moves only when that recording's clock changes. Replacing the recording clears the captured range. Use **Captured range** to browse the same interval in Events or analyze Off-CPU waits when that task is still expanded and has recorded waits. Choose **Use timeline or A/B range** to go back to automatic scoping. The Call Tree shows the full call hierarchy rather than applying Events type filters.

Right-click a slice and choose **Analyze this interval** to use its full range. In **Analysis**, **Function calls** shows inclusive elapsed time, not CPU time; **Off-CPU waits** groups waits by phase or blocked location. Totals are clipped to the chosen range and use the applicable timeline CPU and depth filters captured when you ran the analysis. Changing the timeline does not edit the results; click **Analyze** again to recapture the scope. A pinned baseline stays available, but its relevant filters must match for comparison.

**Show longest**, **Show on timeline**, or `Enter` reveals the exact result without leaving Analysis. If the timeline CPU or depth filter hides it, the jump adjusts only the filter that blocks it. **Back to view** (`Alt+Shift+Left`) restores the viewport and any automatic filter changes, leaving the result and A/B selected. When the jump started from a result row, use the arrow keys to select another result after returning.

**Back to view** shows its label when the toolbar has room. In a narrow window, use the back arrow, **View → Back to view**, or the same shortcut. Hover over the action to see which CPU or depth settings it will restore. 宽窗直接显示 **Back to view**；窄窗可用返回箭头或 **View → Back to view**。悬停可查看将恢复的 CPU 或深度。

In **Selection Details**, click **Analyze** beside the heading to summarize the inspected call or the active wait phase. No need to find the slice again. Use `Alt+Left` to return to the same details and button focus. The timeline, A/B, and Events reading position stay in place.

Reopening a recent call or wait analysis in the same task reuses the completed groups when the bounds, metric and relevant CPU and depth filters match. A single-range analysis also restores its filters, sorting, page, selected group and scroll position. Comparisons do not reuse that reading position. Reloading or rebuilding the task index clears the cache.

After appending a recording or changing a clock offset, call, Off-CPU wait, CPU activity, and event results refresh once the same task is reindexed. The current range and pinned baseline each keep their clock source and captured analysis filters. Resume-CPU analysis keeps the original wait phase and recorded resume CPU. Instances that still match remain linked to the original records. Switching tasks or replacing the recording clears the old analysis.

When more than 300 groups match, use **Previous page / Next page** below the table to browse the full ranking, including groups found on only one side of a comparison. Nearby pages reuse recent rankings without rereading the trace or moving the timeline or A/B markers. Sorting and filtering apply to all groups and return to page one. After an append or clock change, the selected group follows its new rank. If it no longer matches, the table returns to the page containing the previous first group when possible, without opening another group's instances.

If a clock change interrupts a page turn, the table continues from the page containing the previous first group in the new ranking. If there is no adjacent page in that direction, it stays on the restored page.

In the event instance list, reindexing resumes a pending page turn from the actual boundary event when the analyzed range is unchanged relative to the counted recording's clock. Nearby records from other streams can move without causing skipped events. If a clock change alters matches in the **Entire range** list, a pending turn starts from the original page's position in the new ranking. If the neighboring page no longer exists, the restored page keeps its scroll position and any selected instance still on that page. This also applies to call, wait, and CPU run instances.

The **Function calls** table hides known compiler suffixes just like the timeline, but still counts each recorded variant separately. Hover or copy a row for the full symbol. In **Filter**, enter `=FULL_NAME` (for example, `=worker.isra.0`) for an exact, case-sensitive match.

To find other invocations of a hot function, right-click a group or instance and choose **Find this function**. It searches the whole current task for the exact recorded symbol, respecting CPU, call depth and the Find duration filter. Opening Find does not jump. After choosing a match, use `Alt+Left` to return to the original Analysis row, or **Back to view** to restore the timeline separately.

Numeric columns keep their width when later pages contain shorter values. Drag a column divider to set its width or double-click it to fit the current page. Single-range, raw comparison, and per-elapsed-time views keep separate widths. Hover a cell to read its full value if the column is narrow.

Right-click a group or instance to see its available navigation actions without going to the toolbar. Use **Copy row** (or `Ctrl+C` with the table focused) or **Copy page** for tab-separated text with column headings. **Copy page** copies only the displayed page, in its current order and units, without rereading the trace.

Choose **Analyze range ▾ → Range overview** to summarize all four metrics over the visible range, or select **Range overview** in Analysis and use your existing selection or A/B markers. The overview reports the top group and known coverage gaps for each metric. Use **View groups** as soon as a metric is ready. It uses the captured range, even after panning, and reuses the grouped results when they fit in the cache. **Back to overview** keeps completed results and resumes unfinished work where it paused. Calls and waits follow task filters, CPU activity follows the timeline CPU, and event counts include all CPUs in the current stream.

While viewing groups, use the metric dropdown to switch directly to another finished metric. Each metric keeps its filters, sort order, page, selected group, and scroll position for the captured range.

**CPU activity** ranks scheduled time by CPU and PID within the selected stream, including Idle. The scan defaults to **Timeline CPU**. Choose **All recorded CPUs** or a specific CPU in the Analysis toolbar, then click **Analyze**; this does not change the timeline filter. Use **Analyze resume CPU** on a runnable wait phase, either from **Selection Details** or the slice's right-click menu. The scan uses only that phase and the CPU recorded at switch-in. It does not infer where the task queued or why it waited. From a details-driven scan, use **Back to Selection Details** or `Alt+←` to return without moving the timeline or changing A/B or CPU filters. Only matching switch pairs contribute; gaps and unbounded edges are reported as partial coverage.

If you then open a raw event from the results, press `Alt+←` twice: first to return to the same Analysis group or instance list, then to return to the inspected wait phase. Switching top-level tabs manually clears the return path.

**Trace events** counts recorded events by `system:name` on the selected stream, including both range endpoints. **Analyze range ▾ → Analyze event types** runs it for the visible window. The **All CPUs** dropdown offers only CPUs with records in that stream, regardless of the timeline or Events tab filters, and does not change those filters. Loss markers in the range trigger a partial-count warning. Use **First in Events** to read the group's first raw record, or open **Instances…** and choose **Earliest first** or **Latest first** to browse 300 events per page, with timestamp, CPU and PID. Selecting a distribution bin limits paging to the bin's recorded events.

If you select an event before reversing the order, it stays selected on its new page. If you haven't selected a row yourself, reversing starts on the first page in the new order. Switching back before the new page finishes loading immediately restores the original page, selection, and scroll position without rereading records.

When a complete distribution is available, paging skips records between bins that contain matching events. Without it, paging scans the original records as before. Neither mode changes the results or recorded-loss warnings.

事件计数时会保留最多 8 个类型的精确分布；**Instances… → Distribution** 对已有分布不再重扫记录。超过容量的类型仍按需统计，因此图上的计数和原始事件跳转不受影响。 / Event counts retain exact distributions for up to eight types. **Instances… → Distribution** reuses them without a trace rescan. Other types are counted on demand, with the same bin counts and raw-event navigation.

Once a range has been analyzed, choosing another CPU updates the counts for the same interval and clears the old CPU's baseline. Returning to a recently analyzed stream, CPU and exact interval reuses the completed result. Use **Analyze** to capture the current viewport or A/B again after moving them.

In narrow windows, comparison controls move onto a separate row when that leaves more room for the results. Exact timestamps and loss warnings remain visible in the summary.

To count events without expanding a task, right-click an **Events** row and choose **Analyze events → Count event types on CPU N**. It uses that row’s stream and CPU. If A and B are set to different timestamps, it counts between them; otherwise it uses the visible time range. Choose **Whole stream → Analyze** to count the entire stream without moving the timeline. Open **Instances… → Distribution** to see when the events occurred, or press `Alt+←` to return to the row you right-clicked.

When you launch counts from Events, keyboard focus starts on **Cancel** and moves to the results once available. Use the arrow keys to choose a type, `Enter` to open its first recorded event, and `Alt+Left` to return to the result. Moving focus during the scan prevents the auto-focus.

The source control shows the recording file and named buffer, with the full path on hover. When multiple streams are open, pick another one there to rerun the analysis without returning to **Events**. The analysis keeps the captured timestamps, except **Whole stream** uses the new stream's bounds. It keeps the CPU if it exists in the new stream; otherwise it uses **All CPUs**. A baseline from the old stream is cleared. The viewport and A/B markers are unchanged.

To find a burst in the middle of the range, choose **Instances… → Distribution**. Hover over a non-empty bar for its exact bounds and count and a dashed preview on the time ruler. The preview does not change the instance list, even over the other lane in a comparison. Click the bar or select a bin from the dropdown to scope the list and leave a solid mark. With the chart focused, `Left` / `Right` step through non-empty bins and `Home` / `End` select the first or last. **Zoom to bin** fits the interval without changing A/B or rerunning the analysis; **Back to view** restores the original viewport. Click the same bar again or select **Entire range** to clear the bin. The chart flags known data loss in the captured range.

在 **Distribution** 悬停非空柱时，时间标尺用虚线预览该桶；对比视图里也可以悬停另一侧，不会切换实例列表。点击才会筛选桶内实例，并在标尺留下实线。

在 **Trace events** 中右击非空柱，或选中柱后按 `Enter`，可直接打开该桶的第一条或最后一条原始记录，也可用 **Browse matching events** 按该桶的时间、记录流、CPU 和类型筛选 Events。右击另一侧的柱不会切换当前实例表的对比侧；按 `Alt+←` 回到原来的分布图。时间轴和 A/B 保持不变。

In **Trace events**, right-click a non-empty bar or press `Enter` on the focused chart with a bin selected. Open its first or last raw event, or choose **Browse matching events** to apply its time, stream, CPU and type to Events. Right-clicking the other comparison lane does not switch the instance table's active side. Use `Alt+Left` to return to the chart without moving the timeline or A/B markers.

Use **Peak** to select the highest-count bin (earliest on a tie). Like clicking the bar, this scopes the instance list without zooming or changing A/B.

Call, Off-CPU wait phase and CPU execution groups also have a **Distribution** chart. Bars count starts, not elapsed time. Intervals already in progress at the beginning of the analysis are disclosed separately and remain available under **Entire range**. A bin preview seeks directly to its time window rather than replaying the range prefix. Instance durations remain clipped to the original analysis range, not the bin.

Right-click a non-empty bar, or select it and press `Enter`, to inspect the longest call or wait that starts there, show it on the timeline, or open its raw event. For CPU execution, use the timeline or Events actions. The chart ranks durations within the original analysis range, not the bin; opening details does not rescan the trace, move the timeline or change A/B. Press `Alt+←` to return to the same chart and instance list. / 右击非空柱，或选中后按 `Enter`，可直接检查从该桶开始的最长调用或等待，也可定位时间轴或打开原始事件。CPU 运行段支持后两项。时长按原分析区间计算，不按桶截断；打开详情不会重扫、移动时间轴或改动 A/B，按 `Alt+←` 回到原图和实例列表。

Use **Analyze bin** to see what else happened in that exact interval: function calls, waits, CPU activity and recorded events across the stream's CPUs. **Back to distribution** restores the selected bin and instance row without changing the viewport, A/B markers or pinned baseline. Reopen the most recently analyzed bin in the same drill-down to return to the same page and resume any unfinished scan from where it paused.

After an append or clock change, the bin analysis rebuilds from the new index and restores its page and filters if the distribution range is unchanged relative to the analyzed recording's clock. In a comparison, each side is restored independently. If a clock change alters that relative range, the instance list opens without the old bin.

Press `Alt+←` to go back one level inside **Analysis** and restore focus. If the details header offers a return to another tab, that linked return takes priority.

Use **All phases**, **All CPUs**, or **All subsystems** beside **Filter groups…** to narrow the existing results by wait phase, activity CPU, or event subsystem. The dropdown and group search work together across all pages. Neither changes the analyzed range or rereads the trace. In comparisons, the dropdown includes categories recorded on either side.

Choose a threshold under **Duration** next to **Filter…**, such as **≥ 100 µs**, to keep groups with at least one interval that long inside the analyzed range. It works with text and category filters without rereading the trace or changing counts, totals, or the instance list. Either side can qualify in a comparison; **Show longest** and **Instances…** open the baseline when it alone meets the threshold.

Choose **Instances…** on a group to compare intervals from the captured range, even after panning. The list shows original start and end timestamps and clipped duration. Browse 300 intervals per page, ordered by **Longest first** or **Earliest first**. When you reach an uncached page, one on-demand scan prepares up to four adjacent pages. A selected distribution bin shows only intervals starting in that bin, with duration still clipped to the analysis range. **Show on timeline** jumps to the exact occurrence; **Back to groups** preserves the group filter and ranking.

After **Back to groups**, reopening the same completed instance list on the same comparison side restores its page, selection, scroll position and distribution bin without rescanning. The ruler hides the bin while groups are open. Leaving an unfinished instance scan still cancels it.

To read the call or wait details without finding the slice, choose **Inspect call** or **Inspect wait** from the arrow beside **Show longest** or **Show on timeline**. This opens Selection Details without changing zoom or A/B. Use `Alt+Left` to return to the same group or instance list.

In **Trace events**, use **First in Events**, **Open in Events**, or press `Enter` on a result row to read the raw fields. Use the arrow menu to choose **Show first on timeline** or **Show on timeline** instead. For other metrics, **Open in Events** is still in the arrow menu. Reading the raw fields leaves the timeline and A/B markers unchanged; if a filter hides the event, Events previews the row without clearing the filter. **Back to Analysis** or `Alt+Left` restores the original result and keyboard focus.

Choose **Filter Events to this type** from the arrow menu to browse matching records in Events. This sets the Events type dropdown just like selecting it manually: it is not limited to the analyzed range or stream. CPU and native filters still apply, and the type filter persists when you return to Analysis. If you started Analysis from Events, you can still return from the groups page to the event you started from.

Choose **Browse matching events** instead to apply the result's recording stream, CPU, type, and captured time range to Events together. A selected distribution bin narrows the range further. Native filters still apply, so the table may show fewer rows than the analysis count. `Alt+Left` returns to the analysis without removing the Events filters. Even after changing the source, CPU, or type, **Undo scope** restores all four settings, the selected event, and the scroll position from before the drill-down without changing native filters or moving the timeline. **Clear filters** in the arrow menu resets those four settings instead of restoring them.

### Compare two ranges / 对比两个区间

1. 选一段正常区间并运行分析，然后点 **Pin as baseline**。
2. 选一段异常区间，用相同指标与 CPU 范围再点 **Analyze**。可以用可见时间范围、拖选或 **Between A/B** 选择区间；固定基线不会占用 A/B，也不会随平移或重新设置 A/B 而移动。
3. 看 **Baseline / Current / Change**。**Totals** 比较事件次数或区间内总耗时；时间窗长度不等时，可改用 **Per elapsed time**，按每侧自己的时间窗长度换算：事件用每秒次数，调用、等待和 CPU 活动用总耗时占时间窗的百分比，差值用百分点。函数耗时包含子调用和等待，可能超过 100%，不是 CPU 使用率。两种模式均按所选单位排序，切换不重扫记录。**—** 表示该侧无匹配记录，而非确认未发生；有已知数据缺口时会提示。
4. 点 **Instances…**，用 **Current / Baseline** 切换到任一侧的原始实例。首次打开另一侧时沿用当前排序，从该侧的完整区间开始；之后两侧分别保留选中的分布柱、实例、排序和滚动位置。**Clear baseline** 恢复单区间视图且保留当前结果。换任务、记录、指标或相关筛选会清除不再适用的基线。

时间标尺用紫色和青色分别标出基线与当前范围。在对照表上方，悬停 **Baseline** 或 **Current** 时长按钮查看精确起止时间；点击按钮就把时间轴缩放到该段。想同时看两段，选 **Analyze range ▾ → Zoom to both ranges**。用 **Back to view** 返回；这些操作不改变已选事件或 A/B 标记。

在 **Instances… → Distribution** 勾选 **Compare rates**，将 **Current** 和 **Baseline** 按各自区间的相对进度上下对齐。两行共用事件数/秒或开始次数/秒刻度，柱高按每个桶的实际时长换算。鼠标悬停可核对绝对起止时间和计数；点柱子后焦点留在图上，`↑` / `↓` 切换到另一侧相同相对时间上最近的非空桶，`←` / `→` 浏览本侧。切换不会移动主时间轴或 A/B。对照侧按需计算，有缓存时直接复用。两侧都用过 **Analyze bin** 后，可用桶内页顶部的 **Baseline bin / Current bin** 直接回到另一侧最近分析的桶，保留各自的明细和筛选。

双图都就绪后，**Peak** 会选择两侧速率最高的桶，必要时自动切换 **Current / Baseline**。速率并列时，优先选当前正在查看的一侧，再选该侧最早的桶。

Analyze a normal range and choose **Pin as baseline**, then analyze a different range with the same metric and CPU scope. **Totals** ranks changes in recorded counts or clipped durations. For unequal-length ranges, **Per elapsed time** ranks changes in events per second or duration divided by the full range length, with duration differences in percentage points. Inclusive call time is not CPU usage. Known gaps remain flagged in either view. Switch units without rescanning the trace, choose **Instances…** to inspect either side, or **Clear baseline** to keep only the current analysis. On the first visit to the other side, **Instances…** carries over the sort order and shows that side's entire range. After that, each side restores its own bin, selected instance, sort order and scroll position.

对照表中，双击 **Baseline** 或 **Current** 的数值（或选中后按 `Enter`），可直接定位该侧的最长区间；事件分析会打开该侧的首条原始事件。该数值的右键操作和 **Instances…** 也跟随所选侧。`—` 表示这一侧没有记录，不会跳到另一侧。选中名称或 **Change** 时仍按整组的默认行为打开。

Double-click a **Baseline** or **Current** value, or select it and press `Enter`, to locate the longest interval on that side (or open its first raw event in event analysis). The context menu and **Instances…** also follow the selected side. An empty `—` never falls back to the other range. The name and **Change** cells still use the group's default range.

切换 **Totals / Per elapsed time** 时，只要排序不变，就原地刷新当前页数值，保留所选单元格和滚动位置。只有按 **Change** 排序且两段时长不同，才需要按新差值重新排名；两种情况都不重新读取原始记录。

Switching between **Totals** and **Per elapsed time** updates the current page in place when the order is unchanged. It also keeps the selected cell and scroll position. Sorting by **Change** across unequal ranges requires a new ranking, but still does not reread trace events.

The ruler marks baseline in purple and current in teal. Above the comparison table, hover over either duration button for exact timestamps, or click it to fit that range. Use **Analyze range ▾ → Zoom to both ranges** to fit both and **Back to view** to restore the viewport. The selected event and A/B markers are unchanged.

In **Instances… → Distribution**, enable **Compare rates** to align Current and Baseline by relative time on a shared events/s or starts/s scale. Each bin uses its own duration. Hover to read both absolute time bounds and counts. Focus the chart with Tab or by clicking a bar. Press Up or Down to cross to the nearest populated bin at the same relative position, or Left or Right to browse the active row. Switching lanes keeps focus and does not move the timeline or A/B. The other side is scanned on demand and reused when cached. **Baseline bin / Current bin** on the bin-analysis page returns to the last analyzed bin on the other side, with its own details and filters intact.

When both rows are ready, **Peak** selects the highest-rate bin across them and switches sides if needed. Equal rates favor the selected side, then its earliest bin.

## Native call tree / 原生调用树

1. 在仓库版 KernelShark 打开含 `function_graph` 事件的 `.dat`，选择 **Tools → FuncGraph Call Tree**。不需要启动 `fgreport` 或浏览器。
2. 默认跟随时间轴的可见范围。设置 A、B 两个标记后只分析标记之间的区间，顺序不限；缩放不会改变 A/B 分析范围。
3. 用 **Selected task** 或 **Selected CPU** 跟随选中的事件；没有选中事件时跟随活动标记。也可用 **All tasks** 查看整个区间。选中跨 CPU 调用的返回行时，调用树仍按入口 CPU 定位，Events 则保留原返回行及其 CPU。
4. 单击调用或用方向键换行会同步 Events 和已展开轨道中的切片，不移动时间窗。默认选中入口，重复选中同一次调用时保留原返回行。用 **Go to entry** 或 **Go to return** 显式跳到对应事件。不移动 A/B；若原始行被筛选隐藏，Events 会显示该行的预览。
5. 选中完整调用后，按 `Enter` 或点 **Inspect call**，打开对应任务的时间轴和 **Selection Details**。如果已选中这次调用的返回行，就保留该行，包括被筛选隐藏的返回。切片太小或未完整显示时才缩放，不改变 A/B、CPU 或深度筛选。

The Call Tree tab follows the viewport, or the A/B interval when both markers are set. Choose a task or CPU scope, or all tasks. Click a call or use the arrow keys to select the invocation in Events and in the expanded timeline without moving the time window. Reselecting it keeps an already selected return. Use **Go to entry** or **Go to return** to jump to either event explicitly. A/B stays in place; Events previews a hidden target without changing its filters.

Folded text leaves can appear when their printed duration overlaps the range, even if their only recorded row precedes the normal context scan. If the enclosing call was not recovered, the leaf appears at the top level. These leaves have no separate **Go to return** target. / 文本中折叠成单行的叶子按打印耗时判断是否与范围相交，即使唯一的原始行早于常规上下文扫描窗口也可以显示。未恢复父调用时，该叶子显示在顶层。这类叶子没有独立的 **Go to return** 目标。

**Later** continues at the first omitted call, including entries before the selected time range. **Earlier** returns to the previous page without moving the timeline. / **Later** 从第一条未显示的调用继续，即使它的入口早于所选时间范围；**Earlier** 返回上一页，不移动时间轴。

鼠标悬停时，**Call Tree** 高亮当前行，时间轴标出窗口内的入口时间，并给已显示的对应切片描边。滚动列表时，两处预览都跟随鼠标下的新行，无需移动鼠标。同名调用按原始入口行区分。悬停不改变选中项、时间窗、筛选或 A/B，也不自动展开轨道。离开列表或切换页签会清除预览。 Hover highlights the Call Tree row under the pointer and previews its entry time and visible slice on the timeline. The highlights follow the row under a stationary pointer when the list scrolls. Hover leaves selection, the time window, filters, tracks, and A/B unchanged. Leave the list or switch tabs to dismiss the preview.

反过来，把鼠标停在时间轴的单条函数切片上，也会高亮 **Call Tree** 当前可见的同一次调用。调用树不自动翻页、滚动或展开；灰色聚合块不会误高亮某一次调用。 / Hovering an individual timeline slice highlights that exact invocation if it is visible in **Call Tree**. The tree does not page, scroll, or expand, and grouped slices do not highlight an arbitrary call.

窄窗或大字体下，入口和返回操作会合并到 **Go to** 菜单；工具栏放不下时自动换行，不会撑宽整个工作区。 / In a narrow window or with larger text, both endpoint actions move into **Go to**. The toolbar wraps as needed rather than widening the workspace.

右击函数切片或 **Events** 中的函数入口／返回，选择 **Show in Call Tree**，无需先展开任务时间轴，也不会移动时间窗或 A/B。从 Events 进入后，即使在树中改选了其他调用，按 `Alt+←` 也会回到最初打开的事件。 Right-click a function slice or its entry or return in **Events**, then choose **Show in Call Tree** to focus the matching invocation without moving the time window or A/B. The Events action works even with the timeline collapsed. Press `Alt+Left` to return to the original event even if you selected another call in the tree.

在 **Call Tree** 右击调用行，或选中后按 `Shift+F10` / `Menu`，再用 **Open entry in Events / Open return in Events** 打开原始事件，不移动时间轴或 A/B。被筛选隐藏的行会显示预览；按 `Alt+←` 返回原调用并恢复键盘焦点。 In **Call Tree**, right-click a call or press `Shift+F10` / `Menu` on the selected row, then choose **Open entry in Events** or **Open return in Events**. The timeline and A/B markers stay put. Hidden rows open in the filtered-event preview. Use `Alt+Left` to return to the same invocation with keyboard focus restored.

在 **Selection Details** 顶部点击 **Call Tree**，可查看当前调用所在的树节点，即使 CPU 或深度筛选隐藏了时间轴切片。按 `Alt+←` 回原调用详情和原始事件。等待详情不显示该入口。 In **Selection Details**, choose **Call Tree** to focus the inspected call even when a CPU or depth filter hides its timeline slice. `Alt+Left` restores the original call details and event. Wait details do not show this action.

先在 **Events** 选中入口或返回，再展开对应任务的 **FuncGraph Timeline**，时间轴会高亮该次调用，**Call Tree** 同步选中对应行。收起期间选了另一次调用，重新展开时以最新选中的原始事件为准，不跳页、不改变时间窗或 A/B。 Select an entry or return in **Events**, then expand that task’s **FuncGraph Timeline** to highlight the same invocation in Timeline and **Call Tree**. Reopening the track follows the latest original event without switching tabs or changing the time window or A/B markers.

如果 **Events** 改选了另一个任务的事件，切回原任务时仍可继续阅读之前的详情，但不会恢复已经清除的切片高亮。 After selecting an event from another task in Events, returning to the original task restores its inspection for reading without reviving the cleared highlight.

在同一次调用的入口和返回之间切换，**Events** 会更新原始行，**Call Tree** 不会把你拉回选中行。切换到另一次调用时，树才会滚动以显示目标。 Switching between the entry and return of one call updates the original Events row without disturbing your reading position in Call Tree. Selecting a different call brings it into view.

在 **Call Tree** 中手动滚过选中行，或折叠了它所在的分支时，可点右下角 **Bring selected call into view**。它只滚动调用树，必要时展开该行的祖先，不改变当前分支范围、Events 原始行、时间轴或 A/B。 If you scroll past the selected call or collapse one of its ancestors, click **Bring selected call into view** in Call Tree. It scrolls only the tree and expands the necessary ancestors without changing branch scope, the original Events row, the timeline, or A/B.

选择调度等非函数事件时，**Call Tree** 在当前页定位同一记录流、同一任务中包含该行的最内层完整调用；没有匹配就不高亮。只要范围和筛选条件不变，就复用当前页，不必重建。 For scheduling and other non-function events, Call Tree highlights the innermost complete call on the current page that contains the original row for that task and stream. If none matches, it leaves no call highlighted.

Select a complete call and press `Enter` or choose **Inspect call** to show it on the task timeline and in **Selection Details**. If that call's return row is already selected, it stays selected, even when hidden by an Events filter. Inspection zooms only if the slice is too small or not fully in view, and leaves A/B and the CPU/depth filters unchanged.

即使在 **Call Stack** 或 **Direct Calls** 中跳到了其他调用，点 **Back to Call Tree** 或按 `Alt+←` 也会恢复原调用、原入口或返回事件及键盘焦点。Timeline 和 Events 同步选择，不改变筛选、A/B 标记或当前视口。要恢复跳转前的视口，用独立的 **Back to view**。 Use **Back to Call Tree** or `Alt+←` to restore the original invocation, entry or return event, and keyboard focus after following other calls. Timeline and Events update the selection without changing filters, markers, or the viewport. Use **Back to view** to restore the earlier viewport.

若选中的完整调用完全落在时间范围外，调用树会在 **Selection outside time range** 下单独显示它，不纳入范围内的调用统计。时间范围再次覆盖该调用时，它会回到树中的原位置。 A selected complete call outside the tree’s time range appears separately under **Selection outside time range** and does not count toward the results. It returns to its place in the tree when the range includes it again.

窄窗口或大字体下，调用树依次收起入口时间、CPU 和 PID 列，优先保留函数名和耗时。悬停任意调用行仍可查看完整函数名、PID、入口 CPU、入口时间和原始行号。**Go to** 合并入口和返回跳转，**Inspect call** 仍可直接点击。拉宽窗口会还原列和跳转按钮，再次聚焦原来的跳转操作。

In narrow windows or with larger fonts, Call Tree hides entry time, CPU, and PID in that order to keep function names and durations readable. Hover a row for its full function name, PID, entry CPU, entry time, and original row number. **Go to** combines the event jumps, and **Inspect call** stays visible. Widening the window restores the columns and jump buttons, keeping keyboard focus on the corresponding jump.

Right-click the Call Tree header and choose **Show all columns** to read entry metadata without widening the pane. Use the horizontal scrollbar to reach the extra columns; following a selection or using the arrow keys keeps your horizontal position. Right-click again and uncheck the action to return to the adaptive layout. / 右击 **Call Tree** 表头，选择 **Show all columns**，不用拉宽也可横向滚动查看 PID、入口 CPU 和入口时间。联动选中和方向键翻行都保留横向位置；取消勾选恢复自适应布局。

翻页区默认和摘要并排。如果换行能为树多留空间，窄侧栏会把 **Earlier / Later** 移到摘要下方。拖动分隔线不会换页，也不会移走翻页按钮的键盘焦点。 / The pager normally sits beside the summary. It moves below when this gives the tree more space. Resizing keeps the current page and keyboard focus.

**Entry time (s)** 保留 trace 原始时间戳的纳秒精度，即使时间值很大或跨整秒，相邻调用也不会被显示成同一个时间。该列与 **Selection Details → Context & Timing** 的入口时间一致。**Entry time (s)** preserves the trace's nanosecond precision, even at large offsets or across second boundaries, and matches the entry time in **Selection Details → Context & Timing**.

深调用的缩进挤掉选中行的函数名时，调用树上方会显示选中名称和 **Focus branch** 按钮。也可右击该行或按 `Ctrl+Shift+Enter`。聚焦后保留分支头及其子调用，隐藏无关的同级分支；在叶节点上操作会聚焦其父分支。用 **Parent branch**（`Alt+↑`）逐层查看上游调用，用 **Show full tree** 恢复全树。分支浏览不改变 Events 选中行、时间窗或 A/B 标记。选中分支头的入口或返回会高亮该行，不退出分支；选中分支外的调用时会恢复全树。

When indentation clips the selected function name, Call Tree shows its name and a **Focus branch** button above the rows. You can also right-click the row or press `Ctrl+Shift+Enter`. Focus keeps the branch head and its children visible and hides unrelated sibling branches. On a leaf, this focuses its parent. Use **Parent branch** (`Alt+Up`) to show one more caller, or **Show full tree** to remove the branch focus. Branch navigation preserves the Events row, timeline viewport, and A/B markers. Selecting the head's entry or return highlights its row without leaving the branch. Selecting outside the branch restores the full tree.

宽度不足时，分支操作移到函数名下方，长名从中间省略，悬停可查看全名。窗口变宽后恢复一行。 When space is tight, the branch actions move below the name. Long names elide in the middle and remain available in the tooltip. Widening the window restores the single-row layout.

缩进占满 **Function** 列时，行首的 `…` 表示省略了部分缩进，不是缺少函数名。点击该名称仍选中同一次调用；要展开上下文，可用方向键或 **Focus branch**。 When indentation fills the **Function** column, a leading `…` marks compressed indentation. The label still selects the same invocation; use the arrow keys or **Focus branch** to inspect the hierarchy.

CPU scope follows the call's entry CPU, even after selecting a return recorded on another CPU. Events still shows the original return row and its CPU. Each page scans at most 50,000 rows in the selected interval, plus bounded context on each side, and shows at most 5,000 calls. A scheduling-only trace has no call tree.

When the range spans multiple pages, **Later** and **Earlier** browse it without moving the timeline, A/B, or the Events selection. The page indicator shows the page number from the start of the range and marks the end. After a jump into the middle, it shows **Mid-range**; use **First page** to start from the beginning. Hover the indicator for the exact start of the current and next pages. Continuation pages do not repeat calls that entered earlier. Missing or incomplete calls are reported separately from paging.

范围包含多页时，点击 **Later** 或 **Earlier** 翻页，不改变时间轴、A/B 或 Events 选中行。从起点浏览时会显示页码，末页有单独标记；自动跳到中间时显示 **Mid-range**，可点 **First page** 回到开头。悬停页码可查看本页和下一页的起点。续页不重复展示更早进入的调用；调用缺失或不完整会单独提示，不与分页混淆。

焦点在 **Call Tree** 列表时，`Alt+Page Up` / `Alt+Page Down` 切换记录页，新页就绪后焦点仍在列表。普通 `Page Up` / `Page Down` 只在当前页翻屏。 / With focus in the call list, `Alt+Page Up` / `Alt+Page Down` switches recording pages and keeps focus in the list. Unmodified page keys browse the current page.

手动翻到其他页后，点列表右下角的 **Return to selected call**，可直接回到选中调用所在的页并定位到该行。追加记录或调整时钟偏移后，只要原目标仍在查询范围内，返回链接仍可用；改选事件后不再返回旧调用。返回不会改变 Events 原始行、A/B 或时间窗。 / After browsing away from a selected call, **Return to selected call** reopens its page and reveals the call without changing the Events row, markers, or time window. The link survives append and clock offsets if the original target is still in range, and new event selections replace the old target.

Within the same recording, range and scope, revisiting a recent page restores that page's scroll position, expanded calls and focused branch. New pages start at the top. Selecting a different event still follows that event.

在同一份记录、同一范围和筛选条件下，翻回最近浏览过的页会恢复该页的滚动位置、已展开的调用和聚焦分支；新页从顶部开始。选择其他事件时，调用树仍跟随新事件。

在最近三页间往返时，**Call Tree** 复用已准备的表格行。当前页之外只保留最近两页，每页最多 5,000 次调用；切换范围、作用域或记录后不会复用旧行。 / **Call Tree** reuses prepared rows when revisiting its three most recent pages. At most two extra pages of up to 5,000 calls each are retained. Rows are not reused across range, scope, or recording changes.

翻页或变更范围时，**Building call tree… · Previous page shown** 表示上一页仍可见，但里面的行和导航暂时不可操作。新结果就绪后一次替换；换录制文件时立即清除旧结果。 During paging or a range change, **Building call tree… · Previous page shown** keeps the last page visible but read-only until the new one is ready. Loading a different recording clears the old rows immediately.

来回翻阅大范围时，调用树在范围及任务等条件一致时最多复用最近两个原始扫描结果，避免再次扫描相同的记录。已索引的任务仍使用任务索引；重新载入记录会清空缓存。 When revisiting a large window, Call Tree can reuse either of two recent raw scans with matching bounds and scope. Indexed tasks still use their task index; reloading the recording clears the cache.

**Selected task** 优先跟随选中的事件或活动标记；两者都没有时，跟随已展开的 FuncGraph 时间轴任务，不用先设标记。没有任务可跟随时，状态栏会明确显示 **All tasks**。任务索引就绪后，调用树也能显示早于可见范围进入、但在范围内仍未结束的父调用。 **Selected task** follows the selected event or active marker first, then the expanded FuncGraph timeline task. When none is available, the summary explicitly says **All tasks**. A ready task index can recover enclosing calls that started before the visible range.

平移或缩放后，只要原调用还在新范围内，就保留展开状态、选中调用和顶部可见行；主动选择原始事件或切换活动标记时，调用树仍会定位对应调用。仅在 **Events** 隐藏原始行的筛选不会重建调用树。 After panning or zooming, the tree keeps surviving branches, selection, and top visible row. Selecting a raw event or changing the active marker still brings its call into view. Filters that only hide rows in **Events** do not rebuild the tree.

显示 **Building call tree…** 时仍可操作时间轴和切换范围。**Reading events** 显示分批读取的进度；数据就绪后，**Preparing rows** 表示正在组装可展开的调用树，旧页仍不可操作。切到 Events 等页签会暂停当前工作，返回时如果范围与筛选没变就从原处继续。变更范围、筛选或重新载入记录后只显示新的结果。 While **Building call tree…** is shown, you can still navigate the timeline or change scope. **Reading events** shows scan progress; **Preparing rows** assembles the new tree while keeping the old page read-only. Switching tabs pauses the work; returning with the same range and scope resumes it. Changing the range, scope or recording starts the matching page instead.

CPU 筛选按函数入口所在 CPU 判断，退出可能发生在另一个 CPU。每页最多扫描选区内 50,000 行，并在两边读取有限上下文，最多显示 5,000 个调用；遇到截断或缺失会提示。只采集调度事件的记录不会产生调用树。

维护者可用含嵌套函数调用的记录，以及含 `sched_blocked_reason` 的纯调度记录，复跑调用树和时间轴联动测试（把示例中的文件名换成实际路径）：

```bash
ks="$PWD/build/kernelshark"
cmake -S integrations/kernelshark -B "$ks/plugin" -DFG_KERNELSHARK_SMOKE=ON \
  -DKERNELSHARK_SOURCE="$PWD/third_party/kernel-shark" \
  -DKERNELSHARK_GENERATED_DIR="$ks/src" -DKERNELSHARK_LIBRARY_DIR="$ks/lib"
cmake --build "$ks/plugin"
"$ks/plugin/model-smoke"
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/sched.dat").write_bytes(container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/trace-function-graph.dat" "$PWD/build/sched.dat"
```

`model-smoke` checks bin placement and counts for tied timestamps, window endpoints and out-of-range events, including after resizing or moving a window with nonuniform bins. `model-smoke` 验证同时间戳、窗口端点和范围外事件的分箱及计数，也覆盖非等宽分箱下的尺寸调整和平移。

将最后一个参数换成 `--recent-traces`，可用同一份有效记录验证启动页、键盘打开、跨进程历史记录、失效路径和清空历史。还会关闭一个空窗口，再从启动页恢复上次会话，检查流身份、原始事件顺序、Events 筛选、选中行和 A/B 标记。用 `container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000, instance='session-wait', empty_top=True)` 生成主缓冲区无事件的样本；再去掉 `empty_top=True` 复测两个缓冲区都有事件的情况。`"$ks/plugin/calltree-smoke" --named-buffer-lookup "$PWD/build/named-only.dat"` 可单独检查命名缓冲区读入和失效名称的清理，不需要显示器。

用 `container(tied_child_calls=35, nested_tied_child=True, args=True)` 生成带参数的会话测试样本，再运行 `--funcgraph-session`；对上面的纯调度样本运行 `--funcgraph-wait-session`。这两项验证跨进程恢复 CPU 折叠、任务轨道、筛选和详情时不改变 Events 选中行、A/B 或时间范围。测试还会在 FuncGraph 完成索引前关闭窗口，再次启动并检查详情。函数样本同时覆盖参数解析、预设恢复、缺失预设回退、启动选项优先级和 HTML 报告继承。

用 `container(repeated_child=True)` 生成小样本，再运行 `--column-preferences`，可验证 Events、Call Tree 各自保存列显示模式，以及会话恢复详情页和折叠状态。测试会在隔离的设置目录中依次执行写入和恢复，不会修改日常设置。

`--funcgraph-append` 和 `--funcgraph-wait-append` 使用相同的样本追加相同时间戳的第二条流，检查详情链接是否仍指向原流中的调用入口或唤醒事件。

`--append-discovery` 分别测量追加读完后任务列表和原轨道恢复的耗时，不计入文件读取时间。使用 `container(args=False, dense_pages=15000, dense_interleaved=True)` 生成样本，验证同一 PID 在不同流中仍是独立的任务。

`--session-projection` 将同一份记录作为三个流打开，验证会话恢复时保留 CPU、任务和组合轨道，以及 Events 筛选、选中行和 A/B。首次填充时间轴时就使用保存的时间窗和配色，不先绘制全量范围。测试会输出恢复耗时和模型重置次数，并检查不会逐流重建时间轴或先构建未筛选的 Events 列表。

小型单流记录可用 `--trace-loading` 验证打开、追加和会话恢复并输出耗时。测试也会拒绝引用缺失缓冲区或不可读文件、插件设置格式无效的会话，确认 Events 选中行、筛选、A/B 和时间范围不变，再验证有效会话仍能打开。`--startup-trace-keys` 覆盖启动时直接加载记录，`--open-trace-keys` 覆盖从已激活的窗口打开；两者都检查无需用鼠标点击即可用 `W` 放大、用 `A` 或 `D` 平移、用 `0` 复位。百万行以上的记录可用 `--slow-trace-loading` 检查读取时 GUI 定时器仍能运行，读完后可直接用键盘操作时间轴。

用 `container(args=False, dense_pages=160, dense_cpus=128)` 生成多 CPU 样本，运行 `--cpu-merge=128` 检查同时间戳事件仍按 CPU 编号排列，并测量打开耗时。改用 `dense_pages=2560, dense_cpu_step=16` 和 `--cpu-merge=8`，可覆盖仅少数 CPU 有事件的同等规模记录。

用 `container(args=False, dense_pages=30000, dense_cpus=8)` 和 `--timeline-first-frame` 分开测量打开返回和首帧绘出。该合成样本约 938 MiB、2304 万条事件。保持界面和插件不变，仅替换读取库，交替测量三轮：无筛选、无事件回调的读取路径优化后，首帧中位数在 100% 缩放时从 3.04 s 降至 2.84 s，在 125% 缩放时从 3.09 s 降至 2.88 s。另用 `model-smoke` 加 `container(args=False, dense_pages=2, dense_cpus=2, dense_interleaved=True)` 生成的记录，校验任务列表、预设 ID 筛选以及事件回调在读取时修改筛选的行为。

同一份小记录也可用于 `--trace-drop`，验证从启动页拖入、替换当前记录，以及拖入无效文件不影响工作区。

用 `container(repeated_child=True)` 生成未压缩的 v6 样本，搭配仓库构建的 `libtracecmd` 运行 `--trace-loading-truncated`。测试会截短一份拷贝，验证失败的追加保留原记录；打开截断记录也会保留筛选、选中行、A/B 和时间窗。另存 `container(empty_top=True)` 为样本文件名加 `.empty.dat`，可同时验证空记录；另存 `container(instance='fg-test', empty_top=True)` 为样本文件名加 `.named.dat`，可验证事件只在命名缓冲区中的记录仍能正常打开。

用 `container(tied_child_calls=35, nested_tied_child=True, args=False)` 生成样本，并将第二份记录参数换成 `--direct-calls`，验证同时间戳子调用的分页、精确跳转和返回，也验证启用 Events 跟随后在同一次调用的入口和返回之间切换时保留页码和滚动位置。
给同一样本加 `incomplete_child_gap=9000` 并用 `--direct-calls=sparse`，测量打开首个 Direct Calls 页的耗时。分页复用时间轴索引，跳过整块无返回事件的调用；仍需要分批扫描时，隐藏标签页会暂停。测试会检查准确的子调用链接、页码和重载清理。

用 `container(tied_child_calls=68, nested_tied_child=True, incomplete_child_gap=9000, args=False, extra_graph_tasks=1)` 和 `--funcgraph-callees-session` / `--funcgraph-callees-append`，验证切换任务、恢复会话或追加记录后仍回到同一页和滚动位置，且链接仍指向原始调用。 Use these modes with this fixture to verify that paging, scroll, and exact call links survive task switches, session reopen, and trace append.

同一样本用 `--host-filters` 验证原生筛选保留 FuncGraph 状态、可见的选中行和手调列宽，搜索结果随可见行刷新；实际重载则重建索引。

同一样本用 `--filtered-original-event` 验证在 Events 不可见时只保留联动选择、打开后只生成最新预览，并能通过 **Selection Details → Events** 查看被筛选的返回事件和返回原详情。测试也检查窄窗下 A/B 控件换行，以及取消筛选、关闭预览和重载时的行为。

同一样本用 `--event-copy` 验证筛选后双击 `Info` 读取的是正确事件，快捷键复制选中行，右键复制所指行。`--filtered-original-event` 也验证可复制隐藏行。

对 120 万行合成调度样本用 `--event-read-fields`：在窄窗把 `Info` 列调窄，双击打开完整字段并检查行高。再用鼠标和键盘切换相邻事件，核对原始行、复制内容、首尾边界、隐藏事件入口、关闭时的滚动位置和焦点，以及不变的筛选、时间轴和 A/B。可设置 `FG_EVENT_FIELDS_SCREENSHOT=/path/to/fields.png` 保存切换后的字段窗口。

同一大样本用 `--event-selection-scroll` 验证中段和末页各 120 次联动选中不滚动或重建列表，同时覆盖上下屏外、半行裁切，以及按键翻行和翻页时保持横向阅读位置。`--event-selection-scroll-profile` 可对旧版单独统计滚动条变化；末页在 125% 缩放下由 1 次降至 0 次。这是位置变化计数，不是耗时测量。

跨视图定位 Events 行只调整纵向位置：已完全可见的行不滚动，屏外行只滚动一次。窄栏启用 **Show all columns** 后可继续查看已滚到的字段，不会因定位而回到表格左侧。回归同时覆盖隐藏首列、首尾行及逐行和像素滚动。

生成 `container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000, wake_at_switch_out=True, wait_search=True)`，用 `--event-filter-from-fields` 验证字段当前行、同纳秒多条事件、取消范围编辑、撤销后恢复，以及过滤后不移动时间轴或 A/B。可用 `QT_SCALE_FACTOR=1.75` 检查窄窗内按钮是否可见。

可用跨度足够缩放的记录，将第二份记录参数换成 `--event-table-keys`，单独验证点击事件后的键盘操作和搜索框输入。

`--open-trace-keys` 通过 `Ctrl+O` 的文件对话框打开记录，验证无需点击即可缩放和平移；从 Events 发起后取消对话框，焦点应留在原表格。 This check uses the `Ctrl+O` file chooser and verifies that canceling it leaves Events focused.

用 `container(repeated_child=True, child_duration=48, child_spacing=20000)` 和 `--event-follow` 验证键盘选行遵守跟随开关、搜索序号同步、单次定位不动 A/B，以及跟随已在视口内的事件不重置时间模型。

用 `container(sched=True, sched_only=True, blocked_reason=True, migrate_wait=True)` 和 `--event-follow-dispatch` 验证从 Events 跟随跨 CPU 唤醒时，详情只由事件浏览通知更新一次，保留正确的原始行、焦点和 A/B；目标已在视口内时不重置时间模型。

用 `container(repeated_child=True, child_duration=1800, child_spacing=20000)` 和 `--linked-call-selection` 验证三视图按原始调用身份联动，包括同名调用、返回行、当前页签，以及关闭跟随时鼠标、键盘和查找仍更新高亮但不移动时间窗或 A/B。测试也覆盖调整宽度后命中正确切片、聚焦后回到原范围，以及显示被筛选隐藏的选择后返回原筛选、保留手动调整。

同一样本用 `--call-tree-hover` 验证同名调用的双向精确预览、被筛选的切片和视口变化。测试读出行首像素，确认时间轴悬停命中同一次调用且不改变选中项、焦点或滚动位置；也验证树内滚动、重新进入、同一行不重复重绘，以及离开和切页后的清理。

同一样本用 `--call-navigation` 验证调用导航快捷键与切片右键菜单：同级导航不循环，选中隐藏调用不修改筛选，屏外调用保留缩放，**Back to view** 恢复原时间窗。`container(tied_child_calls=3, nested_tied_child=True, incomplete_child_gap=1, args=False, lost=3)` 配合 `--tied-call-navigation` 验证同一时间戳下仍能按原始事件行导航并跳过未配对调用。

同一样本用 `--linked-call-activation` 验证首次展开和重新展开已索引任务时，三个视图仍指向 Events 最新选中的返回事件和对应调用。加入 `extra_graph_tasks=1` 后，还会检查切回任务时保留详情，但不会在改选其他任务的事件或按 `Ctrl+D` 后恢复旧高亮。

用 `container(tied_child_calls=3, nested_tied_child=True, args=False)` 和 `--indexed-return-selection` 验证同时间戳的嵌套和同名调用：时间轴建索引后，定位返回行无需再次解码原始记录。

用 `container(migrate_child=True)` 和 `--migrated-call-selection` 验证跨 CPU 返回：无需先展开时间轴，调用树按入口 CPU 选中同一次调用，Events 保留返回行，A/B 和视口不移动。

验证短调用缩放和标签：用 `container(repeated_child=True, child_duration=6)` 和 `container(repeated_child=True, child_duration=48, child_name='child_with_a_long_kernel_symbol')` 分别生成记录，运行 `--zoom-precision`。测试检查标签只使用切片的可见宽度、放大后在切片内显示缩略名和全名、放大到 1 ns 窗口时的鼠标锚点，以及聚焦后耗时不变。用 `container(repeated_child=True, child_duration=6, child_name='child_with_a_long_kernel_symbol', child_spacing=96)` 和 `--cramped-labels` 验证选中前后空隙不出现文字也不会命中切片，切片保留选中描边、点击和全名提示。

用 `container(repeated_child=True, child_duration=48, child_name='child_with_a_long_kernel_symbol.isra.3.constprop.2.llvm.deadbeef.cold')` 和 `--clone-label` 验证切片省略编译器后缀，但悬停和复制保留原始符号。

这两项测试也验证短调用的详情联动：从切片菜单打开已选调用的 **Selection Details** 不会再次选中事件；再打开 **Return event**，用两次 `Alt+←` 依次回到详情和时间轴，仍保留实际选中的返回行、视口和 A/B。 / Both checks exercise opening details for an already selected slice and returning from its original exit event without moving the visible time range or markers.

用前述短调用样本和 `--cursor-time` 验证指针读数、标尺两端避让，以及平移、缩放、拖选和重载后的行为。鼠标在 **Events** 任意有事件的一行上时（包括列右侧留白），时间轴标线对应鼠标下事件的精确时间，不移动选中项或 A/B。可设置 `QT_SCALE_FACTOR=1.25` 检查高 DPI，或用 `FG_EVENT_HOVER_SCREENSHOT=/path/to/event-hover.png` 保存截图。6 ns 样本可用 `--slice-zoom-frames` 验证 `S` 和 `Ctrl+滚轮` 缩小时，屏幕上的调用轨道实际重绘、切片仍能选中对应的原始事件。

`--cursor-time` 同时验证切片移出时间窗后收起旧悬停提示，移回后可重新悬停。对下文的 48 层 `--deep-paint` 样本运行 `--timeline-tooltip-scroll`，验证纵向滚动后聚合组的旧提示也会收起。 / The hover tests check that tooltips clear on time-range changes and vertical scrolling and can be shown again on a visible slice.

右击时间标尺可复制指针时间或当前可见范围。两者均以秒为单位，保留九位小数；范围以制表符分隔，与 Events 的 **Paste range** 格式相同。`--cursor-time` 验证指针读数与剪贴板一致、在标尺标题处不提供指针时间，以及取消菜单不改变剪贴板、选中行、视口或 A/B。

`--cursor-time` 也检查标尺右键的固定、跟随两种 Events 模式：精确范围、保留 CPU 和类型条件、重复打开跟随模式不重建列表、`Alt+←` 返回原页，以及 **Undo scope** 恢复先前的筛选。

用 `container(args=False, dense_pages=1300)` 和 `--events-row-hover` 验证 124,800 条记录中，纵向滚动、筛选和清空结果后标线仍匹配鼠标下的当前行。测试直接读取屏幕像素，验证横向滚动后行首的高亮细线没有残影。鼠标在同一行内移动时复用上次判断，即使事件不在时间窗内；缩放将该事件重新纳入时间窗时，标线无需移动鼠标就会恢复。跨行重绘复用最近显示的 **Info** 和 **Latency** 文本，回归测试直接计数底层解码调用。测试分别报告窗内和窗外事件同一行内 4,096 次横向移动的处理耗时，不含屏幕呈现。

时间轴空白区复用已查明的最近任务和 CPU，缩放、平移或重新筛选后重算。用双 CPU 样本和 `--sparse-pointer-hover` 逐点核对精确事件、双向移动、视口前历史和筛选后的读数。用 `container(args=False, sched=True, migrate_wait=True, cpu_activity='complete', sched_noise_pages=3200, sparse_event_cpu_pages=3)` 复测一条繁忙 CPU 轨道旁的稀疏轨道；三轮交替测量中，单次鼠标移动处理的中位数由 93 µs 降到 18 µs，不含绘制。

在原生 CPU 或任务轨道上，如果鼠标所在时间列可唯一定位到一条事件，**Events** 会轻量高亮当前可见的对应行，不滚动列表，也不改变选中项或 A/B。空白、聚合或被筛选隐藏的行不会高亮；可以放大后再看。`--cursor-time` 验证缩放和筛选后即使鼠标不动也会更新。 / Hover a native CPU or task track to highlight its visible Events row when the time column identifies a single event. Gaps, aggregated columns and filtered rows do not highlight a different row. Hover leaves scroll, selection and A/B unchanged.

对前述双 CPU 稀疏样本运行 `--sparse-native-event-link`：同一时间列有 257 条记录，CPU 1 只有一条可匹配事件。鼠标移到 CPU 1 会高亮它的 **Events** 行，移到聚合的 CPU 0 不会误选。平移移走该时间列会清掉高亮，恢复视口后不需要移动鼠标。CPU 轨道复用绘制时确认的唯一事件；无法确认时不猜测。 / The sparse CPU test checks that activity on another CPU does not suppress a confirmed unique Events highlight, including after a pan with the pointer held still.

验证不可再分开的调用：生成 `container(repeated_child=True, tied_child_calls=15)`，使用 `--tied-calls` 验证分页、CPU 筛选和准确的事件跳转。悬停不同调用的入口与返回行，都应勾出同一聚合块，不改变原始选中项、A/B 或时间窗。

用上面生成的 `build/sched.dat` 作为第一份记录，第二个参数用 `--wait-details=recorded`，可单独验证等待详情和原始事件跳转。验证缺失原因时，去掉 `blocked_reason=True` 生成样本，再用 `--wait-details=missing`。

用 `container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000, repeated_block_reasons=True)` 和 `--find-blocked-location` 验证阻塞位置精确匹配、筛选保留以及缺少原因时不提供位置搜索。`FG_TIMELINE_SCREENSHOT` 可保存详情菜单的实拍。

用 `container(repeated_child=True, child_duration=1800, child_spacing=20000)` 配合 `--range-analysis=calls` 测试函数统计；用上述 `build/sched.dat` 配合 `--range-analysis=waits` 测试 Off-CPU 统计。两者均验证 A/B 裁剪、开始时间分布、切片与拖选入口、窄窗布局、取消及准确定位原始事件。可用 `QT_SCALE_FACTOR=1.25` 复测。

用 `container(args=False, repeated_child=True, child_duration=209, child_spacing=20000, sched=True)` 和 `--shared-call-tree-range` 验证同一框选区间在 Call Tree、Events 和 Off-CPU 分析之间传递。测试也检查平移或从 Events 返回时不重建相同调用树、恢复 A/B 范围，以及追加记录保留范围、仅随原记录流校时移动、换录制文件清除范围。

用 `container(analysis_ranking_groups=360)` 和 `--analysis-ranking` 验证全量排名：单次最长和调用次数最多的两个函数不在总耗时前 300，仍能通过相应列或文本筛选找到。也验证窄窗口分页、从第二页定位原始行，以及更换范围后不发布旧排名。可用 `analysis_ranking_groups=10000` 验证更大的结果集。`range-analysis-smoke` 另外覆盖区间对比的跨页排序和切换指标后恢复页码。

同一份样本用 `--analysis-instances` 验证平移后仍沿用原分析范围、排序保留已选实例、准确跳转、实例缓存命中和淘汰，以及离开实例列表时停止扫描。

Use `container(stack_frames=128, args=False)` with `--analysis-vertical-return` to verify that **Show on timeline** creates a **Back to view** point even when only the vertical scroll changes. Returning preserves the selected instance, original event, time range and A/B markers. / 用 128 层深栈验证纯纵向跳转也可返回，且不丢失实例、原始事件、时间范围和 A/B 标记。

Run `--analysis-layout` on the same fixture to check visible Events and Call Tree rows and Selection Details sizing at one vs. 128 levels. Use `--wait-layout` on the four-event scheduling fixture to check that small Events lists keep the usual split and that all related events fit in a short window without moving the viewport or A/B. / `--analysis-layout` 对比深浅轨道下的原始事件、调用树和详情区高度；用四条事件的纯调度样本运行 `--wait-layout`，验证少量 Events 不会撑高面板，同时等待详情在短窗口可显示全部关联事件，不移动时间窗或 A/B。

Use `container(root_on_second_cpu=True, args=False)` with `--analysis-filtered-return` to verify jumps from groups and instances when either or both timeline filters hide the result. Check exact row selection, restoration of filters and focus, and explicit reanalysis rather than changing the captured snapshot. / 用分属两个 CPU 的嵌套调用验证临时揭示、原筛选和焦点恢复，以及显式重算前保留分析快照。

用 `--analysis-comparison` 验证双区间总量与归一化差值、标尺色带与区间缩放、仅一侧出现的组、窄窗口下直接点击两侧分布柱、桶内直接切换、准确定位与返回，以及取消查询后保留基线。可用 360 或 10,000 组样本。`--analysis-comparison=reorder` 还检查追加录制后两侧的桶内页面、原始记录和双向切换。

验证 CPU 运行统计：用 `container(sched=True, sched_only=True, blocked_reason=True, migrate_wait=True, sched_scale=1000, cpu_activity='complete')` 和 `--cpu-activity=complete`。将 `complete` 换成 `mismatch` 或 `lost` 同时更新测试参数，验证不计入切换不符或丢失的区间。`container(sched=True, sched_only=True, dense_wait_pages=1600)` 配合 `--cpu-activity=dense` 检查密集扫描的耗时、UI 心跳和取消，并测量末尾分布柱的首次预览，验证准确的原始行、耗时和缓存复用。

`--cpu-activity=sparse` 验证独立 CPU 下拉框、窄窗布局、准确的 A/B 裁剪和原始事件跳转。用 `container(sched=True, sched_only=True, blocked_reason=True, migrate_wait=True, sched_scale=1000, cpu_activity='complete', sched_noise_pages=24000)` 生成测试样本：即使 CPU 不在当前任务时间轴的选项中，仍可单独分析。测试会输出整流分析的中位耗时。

CPU activity indexes switch and loss candidates separately from the wait index. For one CPU it skips ranges containing neither kind of record on that CPU. The sparse index has a fixed range budget across streams; after the budget is reached, it scans the wider candidate ranges rather than dropping records. `--cpu-activity=sparse` reports the median whole-stream query time and checks A/B clipping and exact jump to the original switch.

同一组 `complete` / `lost` 样本用 `--event-counts=complete` / `--event-counts=lost` 验证事件名称、A/B 两端计数、CPU 筛选、丢失提示、定位原始行，以及追加相同时间戳的流后结果不串流。

用相同的 `complete` 样本运行 `--event-counts=from-events`，验证从 Events 启动、A/B 与视口取值，时钟偏移后的整流计数及每秒速率、分布钻取、同时间戳下的原始行定位，以及键盘返回。回归也会在窄窗中点击 **Back to view**，验证未展开任务时的缩放与跳转均可还原。 With the same `complete` fixture, `--event-counts=from-events` checks cold entry from Events, range selection, whole-stream counts and rates after a clock offset, distribution drill-down, exact row selection across streams, and keyboard return. It also exercises **Back to view** after a zoom or jump without an expanded task.

同一测试也检查窄窗中切换记录流时保留 CPU 和范围选项、清除旧基线。用 `container(sched=True, sched_only=True, sched_scale=1000, instance='sched-debug', empty_top=True)` 和 `--event-counts=named` 验证正确显示命名缓冲区，不列出空的主缓冲区。 The same test checks narrow-window source switching and baseline isolation. Use the named-buffer fixture with `--event-counts=named` to verify the source label and exclusion of the empty top-level buffer.

用 `container(args=False, dense_pages=1, dense_cpus=9, dense_cpu_step=3)` 生成 `recorded-cpus.dat`，将步长改为 4 后生成 `recorded-cpus.dat.other.dat`。`--event-counts=recorded-cpus` 检查缺号 CPU 列表、切流后保留当前 CPU 或回退到 **All CPUs**，以及跳转到被显示筛选隐藏的原始行。 / Use the two sparse CPU fixtures with `--event-counts=recorded-cpus` to check CPU IDs with gaps, selection retention and fallback on source changes, and exact navigation to a filtered original row.

同样两份样本，运行 `--event-cpu-stream-options` 检查 Events CPU 菜单、键盘跳过不适用的选项、换流保留已选 CPU，以及仅清除 CPU 后保留时间范围和 A/B。

**Trace events** 按记录流和 CPU 复用发现阶段建立的行区间，跳过不可能包含目标事件的部分。单个索引键最多记录 15 个额外区间，所有流共用 32,768 个额外区间的上限；到达上限时扩大扫描区间，不跳过可能匹配的记录。用 `container(sched=True, sched_only=True, migrate_wait=True, sched_scale=1000, cpu_activity='complete', sched_noise_pages=24000, sched_noise_lost=2, sparse_event_cpu_pages=1)` 和 `--event-counts=sparse` 验证 120 万行中 CPU 1 的精确计数、原始行和独立丢失状态。将 `sparse_event_cpu_pages` 改为 `20` 并使用 `--event-counts=saturated`，可复测单 CPU 区间用尽后的回退。两者还输出全 CPU 首次查询和切回复用时的耗时。

Use `--event-drilldown` with the same sparse fixture to time **Instances…** for the first and last 300 switches, a second page, and a single late wake-up. Each uncached page scans from the adjacent raw row instead of replaying the prefix. The test verifies exact raw rows, return to the same page from Events, and an unchanged time window. / 对同一稀疏样本使用 `--event-drilldown`，可测量两端首屏、第二页和单条尾部唤醒的耗时。未缓存页从相邻的原始行继续，不重扫前缀；测试核对原始行、从 Events 返回的页码与时间窗。

**Distribution** keeps its summary beside the bin controls when there is room and stacks them in narrow windows. Instance rows have less padding without reducing the text size. On the 1,200,009-row fixture at 500 × 880 logical pixels and 175% scaling, the same pane shows seven full event rows instead of five. `--event-drilldown` also checks that reshaping preserves focus and the selected record. Set `FG_NARROW_DISTRIBUTION_SCREENSHOT` to capture the narrow layout. / **Distribution** 在宽窗把摘要和桶操作放在同一行，窄窗自动分行。实例表减少行间留白，不缩小字号。测试同时核对调整宽度后焦点、桶筛选和选中记录仍在原处。

Instance tables give timestamps the remaining width after fitting CPU/PID or duration columns. If a very narrow pane still clips a timestamp, hover the cell to read its full nine decimal places; copying the row retains the full value. / 实例表把 CPU、PID 或耗时列压到足够可读的宽度，其余空间留给时间戳。极窄时悬停或复制仍可拿到完整的九位小数。

When switching to an uncached bin, side, or order, **Instances** holds the previous page visibly read-only until the replacement is ready. The old rows cannot open events, and old paging controls are disabled when the scope changes. `range-analysis-smoke` also verifies that returning to the cached range before the scan starts cancels it without reading records. Use `FG_PENDING_INSTANCE_SCREENSHOT` with `--event-drilldown` to capture the intermediate state. / 切到未缓存的桶、对照侧或排序时，实例列表保留旧页并标明只读。旧行不能跳转，旧范围的翻页也会锁住；结果就绪后一次替换。

`--event-drilldown` alternates between cached **Earliest first** and **Latest first** pages and checks their original records. Each 300-row replacement now sends one table-model update instead of 900 individual cell updates. On the 1,200,009-row fixture at 175% scaling, the median of three runs went from 0.251 ms to 0.133 ms. This times the synchronous update, not trace scanning or screen paint. Set `FG_INSTANCE_BATCH_BASELINE=1` when comparing with the previous plugin. / 缓存页改为一次更新整表。测试计时只包括同步更新，不含扫描与绘制。

同一样本可用 `--event-task-picker-sparse` 验证 Events 按 CPU 筛选后，任务选择器和事件类型计数避开无关行。测试核对原始 PID、切换任务，以及两批计数之间改选类型时仍正确统计。该测试分别报告复用行映射和原始行扫描的耗时，不含界面渲染。 Use `--event-task-picker-sparse` to check exact PIDs, task switching, and type counts across a selected-type change between batches.

用 `--event-stream-bounds` 的双流样本运行 `--event-task-picker-stream-scope`，验证小流在一个批次内列全任务、重开复用列表，以及切到 **All streams** 后不会复用不完整列表。

用 `container(extra_graph_tasks=12000)` 和 `--event-task-picker-progressive` 检查首次扫描与重开时都能提前选择精确 PID，后续结果不改变选择，重开不会误选当前任务之前出现的其他任务，Events 重置时关闭选择器。重开从缓存按每批最多 1,024 个任务填充；不搜索任务名时只按需解析标签。测试输出重开的首批和全量耗时中位数；首批可交互时间与填完列表时间分别报告。可用 `FG_EVENT_TASK_PICKER_SCREENSHOT` 保存首次扫描中的选择器。

用 `container(extra_graph_tasks=120000)` 和 `--event-task-name-picker` 测量 120,001 个任务中输入文字的同步耗时和尾部结果可用时间。测试覆盖搜索进行中处理后续输入、按名称提前选中、空结果、清除及取消。可用 `FG_EVENT_TASK_NAME_SCREENSHOT` 保存搜索中的界面。

The same test times **Distribution** across the large trace and checks a middle bin's original row, return from Events, cached bin pages, and the narrow layout. `range-analysis-smoke` also checks exact bin boundaries and verifies that returning to a paused bin neither restarts the query nor rereads its scanned records. / 同一测试还测量 **Distribution** 的耗时，并检查桶内原始行、从 Events 返回的状态、复看时保留的页面和窄窗布局；模型测试额外核对分桶边界，并验证桶内分析暂停后不重开查询、不重复读取记录。

`--event-drilldown` 分开报告总览至事件计数完成、以及首次打开分布图的耗时。同一主机、1,200,009 行合成记录、125% 缩放三轮交替测试中，分布图中位数从 51.576 ms 降为 0.368 ms；总览从 225.750 ms 到 232.740 ms。`range-analysis-smoke` 验证缓存命中不读记录、超容量类型可取消、A/B 切换不串范围。 / The benchmark reports overview completion and chart opening separately. The model tests check zero reads on a hit, cancellation on a miss, and isolation of the two comparison ranges.

生成上述两组样本时去掉 `sched_only=True`，用相同参数检查子系统筛选和双区间对比：`ftrace` 只出现在整流基线，`sched` 出现在两侧。也可用 `--cpu-activity=complete` 和 `--range-analysis=waits` 分别验证 CPU 活动和等待阶段结果筛选。

混合样本用 `--range-overview=complete` / `--range-overview=lost` 验证四项汇总、数据缺口、平移后仍使用原时间范围，以及明细跳转和返回。仅含函数调用的样本用 `--range-overview=calls` 验证不会把缺失的调度事件当作零 CPU 活动；密集调度样本用 `--range-overview=dense` 验证可以提前打开明细、返回后续扫或取消。

用 `container(sched=True, blocked_reason=True, migrate_wait=True, sched_scale=1000, cpu_activity='complete')` 生成混合样本，运行 `--range-overview=reorder` 验证追加录制、全局区间及绑定区间校时、实例重新排序和原始事件跳转，以及替换录制后的清理。该用例也检查有效的桶内页面恢复，以及相对范围变化后的回退。`range-analysis-smoke` 另验证在单项已重算、总览尚未发布时撤销校时，仍能回到原桶、筛选和选中调用。

启用 `-DFG_KERNELSHARK_SMOKE=ON` 后，运行插件构建目录下的 `range-analysis-smoke`（无显示环境可设 `QT_QPA_PLATFORM=offscreen`）。测试逐条核对暂停和续扫的记录次数，检查切换指标时能否恢复筛选、排序及阅读位置，也验证超过 4096 组缓存上限后仍可按需查看完整结果。

验证等待阶段共用像素时不会误跳转：生成 `container(sched=True, sched_only=True, blocked_reason=True)`，使用 `--wait-pixel`。再用 `wake_at_switch_out=True` 生成同时间戳样本，用同一选项验证粗视图和 1 ns/像素下都可直接选择阶段。

验证密集 Off-CPU 轨道：生成 `container(sched=True, sched_only=True, dense_wait_pages=12000)` 并使用 `--dense-waits`。样本含 120 万条调度事件，测试检查阶段计数、CPU 筛选、选中高亮，以及短菜单翻页和大组滚动后均能准确定位到原始行，不移动时间窗或 A/B。报告包括任务展开至首帧、UI 定时器最长间隔、原生轨道准备、栅格绘制和大组表格打开耗时。可设置 `FG_TEST_GROUP_SCREENSHOT=/path/to/group.png` 保存大组表格截图。 `--dense-waits` checks counts, CPU filtering, highlights, paged menus and scrolling, and exact event selection without moving the time window or markers. It reports first-frame latency, the longest UI timer gap, native track preparation, raster and group-open timings.

再加 `wait_search=True` 生成混合耗时样本，验证 **Select longest** 选的是阶段而非整段 Off-CPU 时间，检查实际时长、CPU、原始行以及切换 CPU 时取消扫描。 / Rerun `--dense-waits` with `wait_search=True` to check longest-phase selection against the exact duration, CPU and raw row, and scan cancellation on CPU changes.
两种样本也覆盖跨越时间窗左边缘的等待，确认单击、菜单和表格均选中原始行，不平移或移动 A/B。 / Both fixtures also verify viewport-neutral selection of a wait clipped at the left edge through the slice, menu, and table.

要比较超大等待组的 **Select longest** 延迟，用 `dense_wait_pages=48000, wait_search=True` 生成样本并设置 `FG_TEST_MEASURE_WIDE_WAIT_GROUP=1`。测试记录从点击到选中行并恢复焦点的耗时，同时验证重复扫描和 CPU 筛选。 / Set `FG_TEST_MEASURE_WIDE_WAIT_GROUP=1` on that 4.8-million-record fixture to measure click-to-selection latency and verify repeat scans and CPU scope.

用 `container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000, wait_search=True)` 和 `--native-scheduling`，验证唤醒和抢占区间在追加、重载后仍指向原记录的端点，且可能尾随在切换后的事件仍在首次绘制调度轨道时修正归属，而不是在读入时修改。再加 `wake_at_switch_out=True` 验证同时间戳记录。 Use `--native-scheduling` with both fixtures to check interval endpoints and the timing of trailing-event attribution after append and reload, including tied timestamps.

`"$ks/plugin/calltree-smoke" --native-intervals` 不需要图形界面，可检查原生调度叠层在稀疏和密集像素下的区间端点是否一致，包括时间相同的事件和可见窗口的右边界。 Run this check without a display to verify native scheduling intervals retain the exact events at tied timestamps and the viewport's right edge without rescanning dense pixels.

`"$ks/plugin/calltree-smoke" --native-bin-search` 同样无需图形界面，检查有无索引时的 CPU 轨道边界、事件可见性、筛选前后的末尾 PID 和记录流隔离。 / This headless check covers CPU-bin boundaries, event visibility, filtered tail PIDs and stream isolation with and without an index.

捆绑版的原生调度叠层按记录流缓存唤醒、切入及可运行切出的分块 PID 掩码，每流最多 256 KiB。绘制只跳过不可能包含目标任务的块，仍用原始事件配对；`--native-intervals` 对比索引前后的端点和扫描次数。测试捆绑版的实际绘制时，将 `calltree-smoke` 可执行文件复制到 `"$ks/bin/"` 再运行，避免加载系统安装的调度插件。 The bundled scheduler overlay uses up to 256 KiB per stream to skip irrelevant blocks. It still pairs the original records. Run graphical benchmarks with a copy of `calltree-smoke` in `"$ks/bin/"` to load the bundled scheduler plugin.

用 `--measure-task-expansion=PID` 可以对其他追踪测量首次展开和 UI 最长停顿，并检查首帧绘制前已滚动到任务轨道；任务需来自第一条记录且有完整调用或等待区间。 `--measure-task-expansion=PID` measures the cold first frame and longest UI timer gap and checks that scrolling reaches the task lanes before painting. Pick a task from the first stream with complete calls or waits.

对比预览包性能时，将配套的 `calltree-smoke` 放在测试包 `build/kernelshark/bin/` 中运行，`LD_LIBRARY_PATH` 指向相邻的 `lib/`。检查日志中 `sched_events` 等内置插件也从包内加载；仅设置库路径可能仍加载系统或构建目录中的插件。 Compare the first-frame latency and longest UI gap separately. Use the smoke executable beside the packaged `kernelshark` so both runs load the same bundled scheduler plugin, not the system installation.

验证 Off-CPU 状态复用：用 `container(sched=True, sched_only=True, sched_scale=1000, blocked_reason=True, wait_search=True, switch_state_format=...)` 分别生成 `flags` 和 `priority` 样本，再运行 `--find-waits`。前者使用两段连续的状态文本，后者所有切换共用一个 `prev_state` 数值、按 `prev_prio` 输出不同状态。两者都应保留阻塞、抢占和可运行三类结果。 `--find-waits` checks both a flags-plus-suffix format and a custom format that requires text fallback because the same `prev_state` produces different states.

设置 `FG_TEST_EXPANSION_FRAME=/path/to/lanes.png` 可保存可见的任务轨道，便于对照不同 DPI 或渲染器的像素。 Set this variable to capture the visible task lanes when comparing scale factors or renderers.

捆绑版在分数缩放下按设备像素直接上传 FuncGraph 时间轴图层，不再仅因缩放倍率为小数而回退到 Qt 上传路径。用上述命令在同一记录上交替运行前后版本，并对比 `FG_TEST_EXPANSION_FRAME` 的像素。请分别报告首帧时间和最长 UI 停顿；它们不等同于纯渲染耗时。 / Fractional scaling uses the native timeline upload at exact device-pixel coordinates. Compare alternating runs and the captured frame against the previous build at the same scale; report first-frame latency and the longest UI stall separately.

同一密集样本用 `--dense-event-filters` 测量原生筛选，用 `--dense-local-event-filters` 测量 Events 的 CPU、类型及叠加筛选。本地测试分开报告打开记录的用时、首次应用筛选的用时和重复切换的 p50；筛选计时包含 Qt 视图刷新，并检查原始行、阅读位置、时间轴和 A/B。

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-local-filters.dat").write_bytes(container(sched=True, sched_only=True, dense_wait_pages=12000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-local-filters.dat" --dense-local-event-filters
```

可加 `dense_wait_cpus=32` 并设 `dense_wait_pages=1600`，复测 256 万行的重复切换。宽范围结果使用带分块索引的位图，稀疏结果使用行号列表。两者共用最多六组、合计 16 MiB 的缓存；超限结果照常显示但不进入缓存。用 `dense_wait_pages=6000` 可验证 960 万行下的宽范围筛选、准确的双向行映射和滚动定位。`--dense-event-search` 也会验证类型筛选后的顺序搜索。

首次应用 CPU 或单一记录类型筛选时，Events 优先扫描打开记录时生成的连续键，每行 4 字节，总上限 64 MiB。不支持紧凑编码的记录（例如有 CPU 255），或超出上限时，仍扫描原始行，不减少可筛选的范围。追加记录、重载及调整时钟偏移后按新的原始行顺序更新键；原生筛选仍用原始行的可见性。

Cold CPU and single-record-type filters can scan compact keys built during trace load (4 bytes per row, up to 64 MiB). Wider IDs and larger recordings fall back to the exact row scan. Append, reload, and clock offsets keep the keys in original-row order; native visibility still comes from the original row.

在没有原生隐藏行、任务筛选或可复用结果时，首次单类型筛选按每 64 行构建匹配位，密集结果不必逐行写入位图；稀疏结果仍可用紧凑行号。用 `container(sched=True, sched_only=True, dense_wait_pages=6000, dense_wait_cpus=32)` 和 `--dense-local-event-filters` 对照 960 万行样本。记录首次类型筛选和重复切换的耗时，另验证未对齐的时间窗、末尾不足 64 行和可见行到原始行的精确对应。

同一份 120 万行样本可用 `--dense-task-event-filters` 测量新任务区间的打开耗时。测试逐次扩大范围，避免复用上一个范围的结果，分别测只按任务和叠加 CPU、类型的中位耗时，并针对调度插件改写过的行验证原始 PID。组合筛选先扫描现有紧凑键，再读取匹配行的原始 PID，不额外为任务筛选建索引。

Use `--dense-task-event-filters` on the same 1.2-million-row fixture to time fresh task intervals. Each trial expands the interval to avoid reusing the previous result. The test reports task-only and task + CPU + type medians and checks original PIDs on scheduler-retagged rows. Combined filters reuse existing packed keys before checking original PIDs; they do not allocate a task index.

同一测试还验证 CPU 菜单能复用最近六个已完成的可用性检查。返回相同的记录流、时间范围、任务和事件类型组合时，菜单打开就显示正确选项；修改原生筛选或重新加载记录时清空缓存。 / The same test checks immediate CPU availability on returning to a recent scope and invalidation after native filter or trace changes.

类型下拉框的计数可直接遍历现有的稀疏行号或位图，并读取紧凑事件键（支持时）。用 `container(sched=True, sched_only=True, dense_wait_pages=3200, dense_wait_cpus=8)` 和 `--event-count-projection` 对照 128 万行记录中的 159,924 条匹配记录。三轮交替测量中，当前投影的计数中位数从 1.661 ms 降为 0.818 ms；选中类型后复用未限定类型的投影，从 1.644 ms 降为 0.854 ms。这是计数耗时，不含加载和绘制。测试也验证每批上限、区间边界及完整计数。

The event-type dropdown iterates matching row lists or bitmaps directly and reads compact event keys when available. With the 1.28-million-row fixture above, `--event-count-projection` measures the count stage separately from trace load and paint, and verifies batch limits, time boundaries, and exact totals with and without an active type filter.

每批计数复用近期事件键对应的类型索引；目录未列出的事件仍计入 **All events**。在同一份 128 万行样本上交替运行五轮，稀疏计数中位数从 0.452 ms 降到 0.194 ms，选中类型后仍按完整范围计数的耗时从 0.457 ms 降到 0.194 ms；接近全量、含未列出类型的范围从 3.278 ms 降到 1.865 ms。以上仅为计数耗时，不含菜单绘制。

Type counts reuse recent key lookups within each batch. The CI fixture covers both sparse projections and dense ranges, including an incomplete catalog: unknown types must still contribute to **All events**.

跨记录筛选事件类型也复用紧凑键。最多四个键时直接按组匹配，不逐行查询类型表；选定来源后只比较该流的键。稀疏的缓存结果仍可复用，原生可见性和任务筛选仍检查原始行。下列测试追加同一份文件，逐次扩大时间窗以测量未命中覆盖缓存的路径，并核对 CPU、来源和时间同时筛选时的原始行。 / Event types with up to four compact keys can match in batches; scoping the source restricts the key set to that stream. Sparse cached rows can still be reused. The benchmark appends a second stream and expands each trial's window to avoid reusing a covering projection. It checks exact row mapping under combined CPU, stream and time filters.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-stream-filters.dat").write_bytes(container(sched=True, sched_only=True, dense_wait_pages=6000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-stream-filters.dat" --dense-stream-event-filters
```

选定记录流后，Events 只扫描该流首尾行和时间范围的交集；如果其他流在其中交错，仍按流 ID 检查每一行。用 `container(sched=True, sched_only=True, dense_wait_pages=3200, dense_wait_cpus=8)` 生成主记录，另用 `container(repeated_child=True, timestamp_base=6000000000)` 生成同名加 `.other.dat` 的小流。运行 `--event-stream-bounds` 验证原始行、空交集、时间端点、类型计数、时钟偏移和原生筛选。三轮交替测试中，128 万行主流与 64 行小流互不重叠时，筛选小流的模型重建中位数从约 0.257 ms 降至不到 0.001 ms；不含绘制。 / The selected stream narrows the scan to the intersection of its first/last rows and the requested time range. Interleaved rows still require a stream check. The benchmark measures the Events model rebuild, not rendering.

打开大记录时，Events 目录和原生 CPU 索引仍在同一遍扫描中生成，减少了逐行容器开销。960 万行、32 核合成样本三轮新旧版交替测试：这部分中位数由 245.4 ms 降至 220.4 ms，整个打开流程由 2.557 s 降至 2.523 s。`--event-stream-bounds`、`--event-cpu-stream-options` 和 `--dense-native-cpu-filters` 检查跨流隔离、CPU 选项及原生筛选后的索引。

用 `container(repeated_child=True)` 和 `--event-cpu-filter` 验证窄窗下通过鼠标切换 CPU、与原生事件筛选叠加、搜索只覆盖可见行，以及重载后恢复 **All CPUs**。
用 `container(args=False, dense_pages=1, dense_cpus=256, dense_cpu_step=255)` 和 `--wide-event-cpu-filter` 复跑同一流程，验证 CPU 255 的扫描回退。

用 `container(sched=True, sched_only=True, blocked_reason=True, migrate_wait=True, sched_scale=1000, cpu_activity="complete", sched_noise_pages=1)` 生成双 CPU 调度样本，再用 `--event-time-filter` 验证时间筛选：同时间戳端点、与 CPU/类型/原生筛选的交集、隐藏事件恢复、追加与时钟偏移。只按时间筛时直接映射连续行范围；CPU、类型和记录流筛选不变时，缩小时间窗可直接借用覆盖该范围的缓存行映射，无需重扫原始行。
用 `container(args=False, dense_pages=1300)` 和 `--events-live-window` 验证 Events 跟随时间轴的平移、缩放、纳秒边界和会话恢复。切换到其他页签后，平移不重建隐藏的 Events 列表。重新打开或在跟随更新尚未执行时显式定位事件，只应用最新范围一次；范围外显示预览，范围内选中对应行。`--events-row-hover` 同时检查悬停行实际绘出的高亮。

用 `container(repeated_child=True)` 和 `--events-startup-scope` 验证 **Start with visible time**：切换偏好不刷新当前列表，新打开的记录直接使用对应范围，追加及恢复会话时保留原范围。

`--events-row-hover` 也检查窄窗打开搜索栏后，即使鼠标没有移动，列表高亮和时间轴标线仍对应屏幕位置下的新事件。两处共用列表的悬停行：在同一行连续移动不通知插件，滚过一行只通知一次。

跟随时间轴时，列表平移后按鼠标下的原始事件更新标线。列表行号变了但仍是同一事件，不重复通知；同一屏幕位置换成另一事件时，只通知一次。`--events-live-window` 同时验证边缘增删、整表更新和鼠标滚轮缩放。 / During a live pan, hover follows the original event under the pointer, not its row number. The test covers incremental updates, full table resets, and wheel zoom.

插件改写过的事件仍显示原始记录中的 **Task**、**PID** 和 **Event**。表格重绘和 **Event** 提示共用已解析的值。`--events-row-hover` 验证跨行移动时标线换列，但不重绘时间轴或重复读取这些值。 / Events still shows the recorded identity of plugin-modified rows. Hover repainting and the Event tooltip reuse those values, and the cursor can move without repainting the timeline.

调度插件只改 PID 时，如果事件类型和记录位置已经验证未变，首次显示 **Event** 名称也无需回读记录。`--native-scheduling` 检查 PID 改写与事件类型改写两种情况下都返回原始事件名。 / The first Event name lookup also skips the record read when the event type and record location were verified unchanged. If a plugin does rewrite the type, KernelShark still reads the original record.

`--events-live-window` 还会在搜索栏展开时连续更新 64 次范围，检查显示的计数和边界，并报告绘制前的刷新耗时。当工具栏排列不变时，范围更新不再让整组控件重新参与布局计算。

前后时间窗仍有共同的可见事件时，如果只按时间筛选，或当前筛选的缓存覆盖两个窗口，小幅平移或缩放只增删进出窗口的行。`--events-live-window` 验证时间筛选和叠加 CPU、事件类型两种情况下的原始选中行、滚动像素偏移及 A/B。只按时间筛选时，对 124,800 条记录更新 64 次窗口边缘，整表重置从 64 次降为 0；100% 和 125% 缩放下，三轮交替对比的绘制前刷新中位耗时降低约 20%。 / Small pans and zooms with visible rows in common update only the entering and leaving rows when there is no other filter or an existing projection covers both windows. The smoke test verifies the original selection, exact scroll position and A/B with and without CPU and event-type filters.

冻结期间小幅平移后恢复 **Follow**，也只更新范围边缘的事件；筛选后的行完全不变时不刷新表格。`--events-live-window` 同时验证启用 CPU 和事件类型筛选时，保留选中项和阅读位置。

手动打开的隐藏事件预览在跟随时间轴时保留，不会把范围外的事件加入列表。`--events-live-window` 同时检查过滤原因跨范围边界更新，以及事件重新匹配后恢复为精确选中行，时间轴和 A/B 不额外移动。

实时窗口无匹配项时，**Previous match / Next match** 只平移到最近的匹配事件，保留时间窗宽度、当前筛选、A/B 和原有选中项，不自动选中新事件。用 `container(repeated_child=True)` 和 `--events-empty-navigation` 验证两向跳转、保留预览或恢复原选中行，以及固定时间窗不显示这些按钮；用 `container(sched=True, sched_only=True, dense_wait_pages=12000)` 和 `--events-empty-navigation=dense` 验证分批查找、原生可见性和改动时间窗时取消查找。 / From an empty live Events window, **Previous match / Next match** pan to the nearest matching event without changing zoom, filters, A/B, or the original selection.

查找会复用筛选条件相同且仍有效的已缓存行映射，未覆盖的范围继续分批扫描。`--event-time-projection` 检查正反方向跨缓存边界的原始行；120 万行样本中，已有缓存且没有下一项时，三轮交替测试的点击到反馈中位耗时由约 43 ms 降到 3.3 ms。 / Seeking reuses valid cached projections for the same filters and scans uncovered ranges in batches.

时间窗变化时，已打开的 CPU 和事件类型菜单也更新可用选项及计数，不需要关闭重开。事件类型菜单保留搜索词和勾选项，包括当前匹配数为零的已选项。用 `container(repeated_child=True)` 和 `--events-live-facets` 检验跨 CPU 和事件类型的窗口切换。 / Open CPU and event-type menus refresh for the new time window. The event-type search and selected types are preserved, including selected types with no matches.

大窗口小幅平移时，CPU 菜单先确认此前可用的 CPU 在新窗口仍有事件，再仅在新露出的边缘查找此前缺席的 CPU；不能确认时仍分批扫描。用 `container(sched=True, sched_only=True, migrate_wait=True, sched_scale=1000, cpu_activity='complete', sched_noise_pages=24000)` 和 `--events-live-cpu-options` 验证选项不闪动、纳秒端点纳入事件、原生筛选使缓存失效。120 万行样本、约 64 万行窗口每次平移 257 行，三轮交替测得菜单范围更新到选项正确的中位数从 6.35–7.85 ms 降到约 0.04 ms（100% 和 125% 缩放，含事件循环等待，不含绘制）。 / Small pans reuse completed CPU availability when a bounded scan confirms previously available CPUs and covers all entering edges for previously absent CPUs. The benchmark measures menu availability, not painting.

已完成的事件类型计数可用于相邻时间窗。CPU、记录流、任务及原生可见性相同，且进出窗口的原始事件不超过 4,096 条时，增减边缘计数，不重扫重叠区间；不能复用时仍分批扫描。`--events-live-facets` 检查菜单不会闪回计数中、重新打开仍准确、原生筛选使旧结果失效。`--event-count-projection` 在约 64 万行的窗口中以 257 行为步长往返，对照增量与全量计数，单独计时，不含绘制。

先用 CPU、类型或任务缩小 **Events**，再截取更窄的时间范围并加筛选时，如果已有缓存覆盖新范围且足够稀疏，只检查缓存中落入新范围的行。缓存不会绕过原生筛选，也不增加索引内存预算。

用前述稀疏 CPU 记录和 `--event-time-projection` 测量缩小时间窗及在窄时间窗内增加事件类型筛选的耗时（不含绘制）。该测试还检查 **Events** 跟随时间轴时，跨过被筛掉的事件不会重建列表；可见事件真正离开或进入时间窗时，列表仍更新并保留闭区间边界。用 120 万行调度样本和 `--event-bitmap-refinement` 测量已有类型筛选时再叠加时间和 CPU 的耗时。两者都检查双向原始行映射和边界。

Use the sparse CPU fixture with `--event-time-projection` to measure narrowing the time window with or without an added type filter. Run `--event-bitmap-refinement` on the 1.2-million-row scheduling fixture to measure adding CPU and time to a cached type filter. Both verify boundaries and original row IDs without including repaint time.

`--event-time-projection` 还会在约 60 万行的窗口上以 33,019 行为步长来回平移，跨出缓存并保留大部分重叠。测试分别检查密集和稀疏 CPU 筛选下的计数、原始行映射和区间边界，并单独计时模型重建。 / It also pans a roughly 600,000-row window in 33,019-row steps beyond the cached range while keeping most of the window in common. It checks counts, source-row mappings, and boundaries for dense and sparse CPU filters and times only the model rebuild.

跟随时间轴时，含至少 8,192 条原始事件的筛选窗口也会缓存两侧少量事件。小幅平移可复用这份映射，表格仍只显示当前时间窗内的匹配项。`--event-time-projection` 的约 8 万行窗口测试以 257 行为步长双向平移；三轮交替测量中，密集 CPU 的模型重建 p50 从约 20 µs 降到 0.3 µs，不含绘制。 / Filtered live windows with at least 8,192 source events cache a small margin on both sides. Nearby pans can reuse that mapping, while the table still shows only matches inside the visible interval. The test pans an 80,000-row window in both directions and reports model rebuild time separately from painting.

没有覆盖新范围的缓存时，小幅缩放只检查新进入的少量边缘事件。如果可见行没有变化，表格和当前行不重建，已打开的筛选菜单仍按新范围更新。`--event-time-projection` 覆盖窄窗内连续 16 次扩展。 / Small uncached range expansions check the newly exposed edges. If the visible rows are unchanged, the table keeps its current row and only the filter options refresh.

小幅平移超出缓存时，Events 可复用重叠行，只检查尚未缓存的边缘并增删变化的行。`--events-live-cache-edges` 用 124,800 条记录的 `container(args=False, dense_pages=1300)` 样本验证 CPU 和类型筛选下跨缓存边界往返平移 96 次，保留原始选中事件和滚动像素偏移，不重置表格。`--events-live-window` 还检查缩放时工具栏空间不足会优先显示完整事件计数，范围详情可在时间菜单查看。 / Small filtered pans past a cache edge reuse overlapping rows and update only changed rows. The cache-edge test checks exact selection and scroll offset over 96 pans. The live-window test checks that the toolbar keeps an unclipped event count when there is too little space for the duration.

用同一份百万行记录运行 `--repeated-range-fit`，验证重复定位到相同时间窗时复用现有分桶，切换时间窗时仍正常更新，并测量不含绘制的用时。 / Run `--repeated-range-fit` on the same million-row fixture to check that repeated fits reuse timeline bins while changed ranges still rebin, and measure the cost without painting.

用 `--event-type-filter` 打开上述样本，同时将 `container(retaddr=True)` 的结果保存到样本文件名加 `.other.dat`。测试会追加第二份记录，验证同名事件跨记录合并、同编号的不同类型不串筛，以及预览明确提示筛选原因、只清除挡住目标行的本地筛选。调整时钟偏移或恢复含原生筛选的会话后，还会检查下拉项仍包含已记录的类型、表格仅显示通过筛选的行。

`calltree-smoke --event-type-checkbox-updates` 构造 128 和 8192 种事件的下拉框，检查增删一项和清空时的勾选状态。计时只覆盖复选框状态更新，不包含表格筛选或绘制。`--event-type-filter` 另验证已选中的零匹配类型仍可取消，且取消后不会影响其他筛选或清空计数。

`calltree-smoke --event-type-count-updates` 验证 8,192 种事件的计数发布或清除各只发出一次模型更新，不重置下拉框，保留搜索词、勾选项和零匹配状态。`--events-live-facets` 验证这些状态随实际时间轴窗口更新。 / Count publication and invalidation each emit one model update while the open picker preserves its query and checks. The live-facet test covers this on timeline changes.

`--cold-multi-event-projection` 将调度样本加载三次，验证 3–6 个 `(记录流, 事件 ID)` 键组合后的精确行映射，以及 CPU、记录流、时间和原生筛选的交集。大范围扫描超过四个键时按记录流构建临时类型位图，避免逐行查询哈希表；小范围保留原路径。用 `container(sched=True, sched_only=True, dense_wait_pages=3200, dense_wait_cpus=8)` 可复测 288 万行范围内的模型重建耗时（不含绘制）。

同一对样本可用 `--native-filter-visibility` 验证原生筛选在不同记录和显示范围下更新正确的可见位，并复用可见性未变化的 CPU 和记录的索引。

用 `--dense-native-cpu-filters` 测量真正需要重建轨道索引的筛选（隐藏一颗 CPU、跨 CPU 隐藏一个任务、清除筛选），并在计时之外对照逐 CPU 扫描得到的完整区间。

原生筛选改变轨道可见性时，CPU 索引优先复用已有的紧凑行键，为受影响的来源和 CPU 分组；记录不能用紧凑键时保留原索引路径。960 万行、32 CPU 合成样本在 125% 缩放下三轮交替测量，各轮 p50 再取中位数：隐藏 CPU 125.9 → 115.7 ms，清除 CPU 筛选 100.9 → 82.1 ms，隐藏任务 308.9 → 299.6 ms，清除任务筛选 264.1 → 236.4 ms。

后续筛选不再写入可见性未变的行。重建 CPU 索引时使用加载阶段统计的行数一次预留空间，避免临时分组反复扩容。在同样的测试条件下，相对上一版，隐藏 CPU 103.3 → 102.7 ms，清除 CPU 筛选 82.4 → 75.6 ms，隐藏任务 294.9 → 279.1 ms，清除任务筛选 243.3 → 227.7 ms。

同一份 32 CPU 样本可用 `--cpu-track-collapse` 验证布局开关不会触发筛选，以及窄窗口中的滚动锚点、A/B 和轨道命中。

用 `container(args=False, dense_pages=1, dense_cpus=256)` 和 `--cpu-viewport` 验证多核时间轴：只为视口、上下缓冲区和固定轨道保留绘制条目，滚动范围、首尾轨道的命中和标记不变。在 1600×1000 的 Xvfb 屏幕上，顶部与底部的绘制槽位分别从 256 个缩到 10 个和 9 个；本样本未测出绘制准备时间改善。`--cpu-viewport-profile` 可对旧版测量同一阶段，不含屏幕呈现。 / The many-CPU check verifies viewport-sized draw lists without changing scroll extent, hit targets or markers. The measured slot reduction did not translate into a preparation-time win on this fixture.

单击 CPU 或任务轨道标签上的图钉，最多固定三条对照轨道。再点蓝色图钉即可单独取消；右键菜单也可操作。固定轨道共用时间范围，仍可点击查看事件；任务的函数调用层继续滚动。会话会保存固定顺序。 / Use the pin icon on a CPU or task label to keep up to three tracks visible while scrolling. Click a blue pin to unpin that track. Pinned tracks stay interactive and share the time axis; FuncGraph call lanes still scroll. Sessions preserve the order of pins.

组合轨道（Combo Plots）只为视口及上下缓冲区建图，屏幕外仍保留轨道位置。用 `container(args=False, dense_pages=800, dense_interleaved=True)` 和 `--combo-viewport` 验证 192 条组合轨道滚到首尾时，CPU / 任务可命中、A/B 不变、滚回后的画面一致。设置 `FG_COMBO_VIEWPORT_SCREENSHOT` 保存末尾视口实拍。`--combo-viewport-profile` 允许在旧版测量相同的图形和插件绘制准备阶段，不计 GPU 呈现或帧缓冲读回。 / Combo plots build only the graphs in and near the viewport, while keeping the full scroll extent. This fixture and test verify hit targets, markers and frame restoration. Use the profile mode to measure preparation with older builds.

用 `--timeline-interaction` 分开测量从 Events 按下 `W` / `S`、切换窗口宽度和改变窗口高度的首帧耗时，不混入搜索或截图。测试确认每次窗口调整只重建一次绘制缓冲区，单改高度不重建时间分桶；也验证滚动后的轨道命中以及选中事件、键盘焦点和 A/B。默认使用启动时显示的 CPU 轨道；设 `FG_TIMELINE_INTERACTION_ALL_CPUS=1` 可显示样本的全部 CPU，设 `FG_TIMELINE_INTERACTION_FRAME=/path/to/frame` 可导出顶部和底部的可见区域。

Use `--timeline-interaction` to measure keyboard zoom, width changes and height changes separately from search. It checks that each window resize changes the plot surface once, and height changes do not rebuild the time bins.

CPU 轨道的分桶查找直接匹配流和 CPU，避免每条扫描记录都经过通用回调。960 万行、32 CPU 合成样本在 125% 缩放下三轮交替测试，改宽首帧的各轮中位数再取中位数为 27.31 → 26.55 ms；没有观察到稳定的缩放或改高收益。已验证上下视口截图一致，并检查原生滤镜、空分桶、边界和跨流隔离。

同一样本也可运行 `--toolbar-navigation`：单独记录工具栏点击和长按的模型更新、绘制次数及首帧时间，并检查松手、隐藏或重载后停止，以及 Events 选中项、A/B 和焦点保持不变。 With the same fixture, use `--toolbar-navigation` to measure model resets, plot builds and first-frame latency for toolbar clicks and holds. It also checks cancellation and verifies that navigation preserves the event selection, A/B and keyboard focus.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-native-32cpu.dat").write_bytes(container(sched=True, sched_only=True, dense_wait_pages=750, dense_wait_cpus=32))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-native-32cpu.dat" --dense-native-cpu-filters
```

用 `--dense-event-search` 在同一样本的 **Info** 列搜索，测量首次命中的用时，验证扫描中能跳转已找到的结果、暂停后继续不漏匹配、完整结果首尾循环、完成后保留手动选中的行，以及修改筛选后不会出现旧结果。从远离列表顶部的选中行开始查找时，`F3` / `Shift+F3` 先尝试精确匹配附近可见行，无需等全表扫描到当前位置；未命中时仍照常扫描。完整结果的次序和总数不变。该测试另报告从记录末段向前／向后的就近跳转延迟；设 `FG_LATE_EVENT_SEARCH_BASELINE=1` 可对照尚无此优化的原生库，设 `FG_LATE_EVENT_SEARCH_SCREENSHOT` 可保存就近命中时的界面。

就近命中后，**Prev / Next** 和 `Shift+F3` / `F3` 可以继续查看已经确认的前后匹配，即使全表计数正在进行或已暂停。附近没有确认结果的一侧不会跨过未知区间跳转。`--dense-event-search` 验证鼠标和键盘连续切换、暂停时计数不动、完整扫描的最终总数与选中行。

`--dense-event-search` 也会报告查找进度的刷新次数和间隔。设置 `FG_TEST_EVENT_SEARCH_NOTIFICATIONS=settled` 可分开记录工作区首帧、打开搜索栏和提交查询时的慢 UI 事件。用同一份轨迹运行 `--timeline-first-frame`，可检查打开记录时不分配空画布、首帧有 CPU 轨道、无需点击即可缩放和平移。

在 **Events → contains** 中，先运行一个只匹配少量事件的查询，再加长查询并按 `Enter`，只核对上次命中的事件。缩短、替换查询或修改筛选时，仍搜索全部可见行。用 `--event-search-refinement` 在 32 CPU 样本上复测（将生成命令中的 `dense_wait_pages` 改为 `125`），验证 Info 读取次数、准确的首尾循环以及筛选和匹配模式切换。

从记录后半段开始搜索时，后台计数复用快速定位已经读过的事件，不重复解码这些行。`--event-search-refinement` 也核对这一行为，按本机 **Info** 实际显示的 CPU 格式构造查询。

在 **Follow visible timeline** 模式下，时间窗移动后会批量复用已搜索的重叠范围。缓存容量允许时，向两侧平移只读取新进入窗口的事件，移回已搜索范围无需重复解码；修改查询或其他筛选条件会清除缓存。`--event-search-refinement` 对缩小、放回、跨两端扩大和来回平移核对 **Info** 解码次数，并验证匹配数、跳转顺序和筛选失效。用 32 CPU、`dense_wait_pages=375` 的 60 万行样本，可对照缩放后到结果总数刷新的时间（含合并连续缩放请求的等待）。

冻结再恢复 **Follow** 时，搜索仍保持暂停，当前窗口内已找到的匹配仍可跳转。已完成的搜索会复用新旧窗口重叠部分的结果，尚未提交的文字不会自动开始搜索。`--events-live-window` 覆盖这些切换，并检查事件选中项和 A/B 标记不变。

同一样本用 `--event-name-search` 测量 **Event** 列查找。trace-cmd 读入时会确认事件 ID、来源和偏移没有被插件改写；查找对这些行按记录流和事件 ID 复用匹配结果。无法确认的行（包括丢失事件行）仍按实际显示名称匹配。附加一个 `container(repeated_child=True, lost=2)` 的 `.other.dat` 样本可覆盖跨流和回退路径。

**Events → `Ctrl+F` → Task / PID** 也会复用匹配结果：同一记录流内，能确认原始 PID 的行无需逐条重新匹配；不能确认的仍用表格显示值。用 `--task-name-search` 在同一份调度样本上测量，并检查 CPU 筛选、匹配模式和首尾跳转。将小样本另存为 `.other.dat`，把其中的 `worker` 替换为等长的 `helper`，可验证同 PID 跨流不同名，以及被插件改写的行。 / **Events → `Ctrl+F` → Task / PID** reuses matches by stream and verified original PID; uncertain rows still use the displayed value. `--task-name-search` checks exact matches and navigation against the displayed column.

用 `--compact-event-search` 验证 Events 搜索栏随宽度换行；在 520 逻辑像素下检查操作区和搜索结果同排、进度条不遮挡计数、输入焦点与选中文字不丢失，以及暂停后拉宽窗口不丢进度。可设置 `FG_EVENT_SEARCH_SCREENSHOT=/path/to/events.png` 保存窄窗口截图。

搜索进度和计数一起在下一帧更新。`--compact-event-search` 也检查持续扫描期间，进度条不会在扫描回调中强制合成 Timeline 帧。

同一个含阻塞原因的调度样本可用 `--inspect-wait` 验证 Events 反查及切出／切入 PID。 Use `--inspect-wait` with that scheduling-only fixture to verify event-to-wait navigation and the switch-out/in PID choices.

给该纯调度样本加 `migrate_wait=True`，用 `--wait-follow` 检查跨 CPU 的阶段联动、相关事件高亮、跟随关闭后的浏览，以及右键单次定位保留 A/B。在同一次等待内切换事件时，只更新阶段和高亮，不重建详情或重置阅读位置。

用 `container(sched=True, sched_only=True, blocked_reason=True, migrate_wait=True, sched_scale=1000, waking_flags=0)` 和 `--wait-flow=task` 验证请求、唤醒和切入的端点。将 `waking_flags` 改为 `8` 对应 `--wait-flow=irq`，验证不会把 IRQ 归因给被打断的任务；加 `record_wakeup=False` 对应 `--wait-flow=no-wakeup`，验证只记录请求时不生成就绪阶段。

用 `container(sched=True, blocked_reason=True, child_duration=99, switch_out_before_return=True)` 生成混合样本，运行 `--inspect-wait-call=child` 验证切出时的调用链接和返回路径。改用 `switch_out_before_return=False` 和 `--inspect-wait-call=root`，验证同一时间戳下，先返回的子调用不会被选中。

用 `container(sched=True, blocked_reason=True, waking_flags=0, waker_call=True)` 和 `--inspect-wake-call` 验证 `.dat` 中从被唤醒侧的等待跳到发起侧的成对调用，再用 **Back to wait** 和 **Back to view** 分别恢复等待与跳转前的视口。该用例也直接点击发起侧切片，从详情标题栏与 **Context & Timing** 各跳转一次，验证 **Back to wake call** 恢复原页签。

在同一生成命令中加 `paged_waker_requests=True`，运行 `--inspect-paged-wake-call` 验证密集 `.dat` 的分页、IRQ 排除、同一时间戳下按记录顺序判断调用边界，以及跳转后恢复原请求页和滚动位置。

同一混合样本可用 `--display-preferences` 完成跨进程测试：拖动两个分隔线、重启验证设置、在窄窗重置，再次重启检查默认值。测试使用独立的配置目录。

验证函数查找时，用 `container(repeated_child=True)` 生成样本并传入 `--find-calls`，覆盖视口快照、范围边界、多次跳转后返回、展开详情后目标轨道仍完整可见，以及关闭查找后仍能恢复时间范围与纵向位置。

用 `container(sched=True, blocked_reason=True, child_name="root_handle_" + "descriptor_queue_" * 18 + ".isra.0")` 和 `--find-exact=long` 验证窄窗口下的长符号预览、复制完整符号和精确跳转，同时验证详情标题的中间省略、完整复制及宽窗布局。另以 `timestamp_base=123456789 * 10**9` 生成样本，可验证较长的时间戳仍能完整显示。设置 `FG_TIMELINE_SCREENSHOT` 可保存结果列表和详情截图。

使用 `container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000, wait_search=True)` 和 `--find-waits` 验证状态、耗时阈值、排序、跨范围等待及原始事件跳转。使用 `container(sched=True, sched_only=True, dense_wait_pages=12000, wait_search=True)` 和 `--find-waits=dense` 测量 CPU 筛选切换的中位耗时，并检查 A/B 恰好落在切入时间时仍能找到等待。这里必须设 `wait_search=True` 生成乱序时长，否则等长等待无需启动后台排序，无法测试排序期间的键盘导航、取消和滚动恢复。密集轨道绘制测试 `--dense-waits` 仍可用等长样本。
验证按原始事件顺序查找重调度采样时，用 `container(repeated_child=True, entry_flags=0x04, exit_flags=0x20)` 和 `--find-reschedule`。只带 `0x02` 或缺少字段的样本可用 `--find-reschedule=missing` 验证无结果。
在密集查找样本中追加 `entry_flags=0x04, exit_flags=0x20`，用 `--dense-search=reschedule` 检查大记录上的计数和入口／返回跳转。
用 `container(args=False, dense_pages=14000, entry_flags=0x04, exit_flags=0x20)` 和 `--dense-search=reschedule-monotone` 验证 134 万条同耗时结果切换排序时不显示排序进度、不启动排序线程，也不改变焦点、原始事件或并列顺序。 This fixture verifies that tied durations switch immediately and keep trace order without starting a sort worker.

在同一生成命令中增加 `dense_duration_variation=True`，用 `--dense-search=reschedule` 测量 134 万条混合耗时结果的排序时间。测试验证最长项排在前面、同耗时项仍按记录顺序排列、预览不会改变选中的事件，切回耗时排序也不重新扫描。分桶结果每项只保存 4 字节行号，行号缓冲最多 32 MiB。加上 `dense_duration_scale=256` 可测试耗时跨度较大时的比较排序回退。 Add `dense_duration_variation=True` and run `--dense-search=reschedule` to measure mixed-duration ranking and check stable ties, exact previews, and cached order. Bucket results keep a 4-byte row index per match, capped at 32 MiB. Use `dense_duration_scale=256` to exercise the comparison-sort fallback on a wider duration range.
用 `container(repeated_child=True)` 和 `--compact-toolbar` 验证任务、CPU、显示选项、返回按钮和查找控件在 640 及 500 逻辑像素下可用。测试还检查查找栏打开时详情区无需滚动就能看到首个参数值，调整窗口和分隔线不会丢失查找焦点、原始事件选中项或 A/B。可设 `QT_FONT_DPI=144` 检查放大字体，若窗口受原生布局约束则测试其可用的最小宽度。同一样本可用 `--time-ruler` 验证滚动、缩放和窗口尺寸变化后的标尺对齐。

窄窗下，Events 的事件类型下拉框会按可用空间收缩；悬停可看当前完整名称，下拉列表仍按名称宽度展开。开启筛选后，**Clear filters**（或 **Undo scope**）和 **Inspect** 可一起换到下一行，不会裁切按钮文字。关闭查找后，**Find events** 回到 **Move timeline** 所在的操作组。用 `QT_FONT_DPI=144`、`--workspace-width` 和 `container(repeated_child=True)` 检查 560 逻辑像素下的按钮宽度、查找开关、筛选清除后的选择及 A/B。可设置 `FG_WORKSPACE_WIDTH_SCREENSHOT=/path/to/workspace.png` 保存筛选前后截图。

Events 工具栏也会在运行时字体或样式改变后重新排版，无需拖动窗口。`--events-empty-navigation` 检查窄窗放大字体后，**Visible time** 按钮和仍显示的范围摘要不会被截断。

打开多份记录时，Events 在窄窗中优先把记录流、CPU 和事件类型放在同一行，把时间和任务放在下一行。空间足够时，**Find events**、**Move timeline** 和 **Inspect** 等按钮也放在第二行，为事件列表多留一行空间。空间不足或打开搜索时，操作区会单独排布。用小型函数跟踪记录和 `--multi-stream-event-layout` 验证换行、打开和关闭搜索、焦点保留，以及选中项和 A/B 不变；测试会追加一次同一份记录。

用 `container(repeated_child=True, child_duration=6, child_spacing=96)` 和 `--side-details` 检查右侧分栏、窄窗回退、会话恢复以及原始选中行、时间范围和 A/B。测试需要至少 1400 逻辑像素的屏幕宽度。设置 `FG_SIDE_LAYOUT_SCREENSHOT` 可保存右侧布局实拍。

右侧 Events 栏较窄时，表格优先显示时间戳、事件名和 `Info`；双击事件可读完整字段，右击表头选择 **Show all columns** 可查看 CPU、任务和流等元数据。拉宽后自动恢复手调列宽和宽栏的横向滚动位置；即使在窄栏中离开 Events 或保存会话，宽栏位置也会记住（受实际可滚动宽度限制）。用 `--compact-event-columns` 验证两种列布局、跨布局返回、会话里的位置读写，以及选中事件、时间范围和 A/B 不变。

用 `container(args=False, dense_pages=14000)` 和 `--side-drag` 检查大范围拖动仅在松手时重建一次时间轴，以及缩放到少量记录后恢复实时调整。`--side-drag-profile` 用于测旧版，不要求延迟重排；输出分开报告拖动中和松手后的分箱重建次数。设置 `FG_SIDE_DRAG_SCREENSHOT` 可保存拖动中的实拍。

同一份记录可用 `--details-switch-paint` 检查在 **Events**、**Call Tree** 和 **Selection Details** 间切换。当两种高度都能容纳完整轨道时，调整详情高度不重建时间轴画布或分箱；测试还校验时间范围、焦点、选中行和 A/B。 Use the same fixture with `--details-switch-paint` to verify that page switches reuse the timeline surface when all tracks fit, without changing the time range, focus, selected row, or A/B markers.

用 `container(stack_frames=128, args=False)` 和 `--details-timeline-position` 检查深层轨道在详情区改变高度后恢复到原来的垂直位置。测试还验证手动滚动优先、时间分箱不重建，以及焦点、选中行和 A/B 不变。

用同一样本运行 `QT_FONT_DPI=144` 下的 `--navigation-reflow`，可单独验证窄窗箭头、加宽后出现的 **Back to view** 标签，以及点击返回时恢复原始范围并保留选中调用和 A/B。

同一样本可用 `--find-reflow` 在 500 逻辑像素下放大 Find 字体，验证范围、刷新和计数另起一行，缩回常规字体后恢复两行，期间保留查询选区、选中事件和 A/B。用 `FG_FIND_REFLOW_SCREENSHOT` 保存三行布局实拍。

验证事件表反查时，用 `container(retaddr=True, interleaved_task=True, sched=True, warmup_pages=1)` 生成样本并传入 `--inspect-event`。检查窄窗工具区的 **Inspect**、筛选后的原始行映射、右键菜单，以及查看详情不移动时间窗、**Locate** 才定位、两个返回入口各自恢复视图或原始行。可设置 `QT_SCALE_FACTOR=1.25` 复测；设置 `FG_EVENT_INSPECTION_SCREENSHOT` 保存定位前后的界面。

用 `container(retaddr=True, migrate_child=True)` 与 `--paired-event-navigation` 验证同名调用、跨 CPU 返回、筛选隐藏的端点、**Fields…** 反向跳转及时间窗和 A/B 保持不变。`FG_PAIRED_EVENT_MENU_SCREENSHOT` 可保存右键菜单实拍。

用 `container(kvm=True)` 和 `--inspect-enclosing-event` 验证从普通事件直接打开最内层调用；用 `container(kvm_only=True)` 和 `--inspect-enclosing-event=missing` 验证查不到时保留原始行和视口。 Use these fixtures to verify cold inspection from a non-function event and the no-match path, respectively.

对 `container(kvm=True)` 使用 `--inspect-event-from-fields`、`--inspect-event-from-fields=tree` 和 `--inspect-event-from-fields=direct`，检查从字段进入详情、匹配调用树和直接打开函数入口三条路径。返回后核对原始行、文本选区、窗口大小、焦点、相邻事件导航及原 Events 范围。设置 `FG_FIELDS_RETURN_SCREENSHOT` 保存返回后的字段窗口。

对 `container(kvm_only=True)` 使用 `--inspect-fields-pending=missing` 检查窗口内的无匹配提示及选区；可设置 `FG_FIELDS_MISSING_SCREENSHOT` 保存实拍。对 `container(kvm=True, sched=True, sched_noise_pages=24000)` 使用 `--inspect-fields-pending=commute` 和 `--inspect-fields-pending=close`，验证换行再返回或关闭后，后台结果不会改变面板、事件选择、时间窗或 A/B。

用同样的两份样本测试 `--show-enclosing-event-in-tree` 和 `--show-enclosing-event-in-tree=missing`。检查按 **Inspect** 箭头和右键命令均直达同一次调用，菜单打开时尚未索引；保留原始事件、筛选及时间窗。另验证调用在 A/B 区间外，以及未找到时的行为。按 Enter 进入详情，在 **Call Stack** 改选父调用，再按两次 `Alt+←`：先返回调用树中原选中的调用，再返回普通事件及其阅读位置。用 `FG_EVENT_INSPECT_MENU_SCREENSHOT`、`FG_ENCLOSING_EVENT_SCREENSHOT` 或 `FG_ENCLOSING_RETURN_SCREENSHOT` 分别保存菜单、第一次跳转及返回调用树的实拍。

用 `container(kvm=True, sched=True, sched_noise_pages=24000)` 和 `--inspect-enclosing-race=row` / `--inspect-enclosing-race=tab` 复测大记录下的过期反查：换行或切走再回来后，后台索引完成也不会切换页签、选中原行或移动视口。 These modes verify that an inspection invalidated by browsing or leaving Events cannot take over the UI when indexing completes.
用 `container(sched=True, retaddr=True, interleaved_task=True, warmup_pages=1)` 和 `--inspect-tree` 验证窄窗优先显示函数名、保留记录的 **Duration**、按需缩放，以及从详情返回时恢复原始事件。测试也覆盖精确时间窗：切片实际跨 3 列时放大，跨 4 列时保留视图。设置 `FG_CALL_TREE_SCREENSHOT` 可保存窄窗截图，`FG_CALL_TREE_EXACT_SCREENSHOT` 可保存短切片定位结果。 Use this fixture with `--inspect-tree` to verify the compact layout, recorded duration, selective zoom, and return to the exact event. With an exact time window, a three-column slice triggers zoom and a four-column slice does not. Set `FG_CALL_TREE_SCREENSHOT` for the narrow layout or `FG_CALL_TREE_EXACT_SCREENSHOT` for the short-call inspection result.

用 `container(stack_frames=128, args=False)` 和 `--focus-call-branch` 验证深调用分支聚焦、缩进超出列宽时的实际绘制及鼠标选择；设置 `FG_CALL_BRANCH_SCREENSHOT` 保存截图。 Use this fixture and smoke-test mode to verify branch focus, compressed labels, exact return selection, and linkage without a model reset.

增加 `child_name="trace_dispatch_network_receive_callback_with_context_and_accounting"` 复测长名称：窄窗分行并保留名称后缀，宽窗恢复完整的一行，不改变调用树焦点或原始事件。 Add this `child_name` to check the narrow and wide branch layouts with a long symbol.

该用例也会在窄窗放大分支工具栏的字号，检查操作按钮自动换行而不撑宽窗口，并保留键盘焦点、Events 原始行、时间窗和 A/B 标记。 The same test increases the branch bar font to verify that the actions wrap without widening the window or changing the linked trace state.

用 `container(retaddr=True, child_name='child_with_a_long_kernel_symbol_and_suffix')` 和 `--selection-header` 验证 640 像素宽的窗口可用紧凑菜单和按钮给完整标题让出空间，540 像素时可换行。测试同时覆盖键盘选择、宽窄切换时焦点和预设保留，以及更窄窗口下的摘要和 Source 页签。设置 `FG_SELECTION_HEADER_SCREENSHOT` 可保存窄窗截图。

用 `container(repeated_child=True, child_duration=1800, child_spacing=20000, child_name='vfs_read_into_readahead_window_with_accounting_and_a_long_function_name')` 和 `--details-call-tree-link` 验证窄且矮的详情中，函数标题与操作栏仍可同排。可用 `QT_FONT_DPI=144` 复测放大字体；测试在请求宽度 510 逻辑像素或窗口允许的最小宽度下运行。长名称保留首尾，悬停或右键复制可获取全名；进入 Call Tree 再返回会保留原始事件、栈页以及焦点。设置 `FG_DETAILS_CALL_TREE_SCREENSHOT` 保存实拍。

验证密集调用的索引、绘制性能和交互。`Indexed stream` 统计从展开任务到轨道可用的时间（不含打开记录）；`Paint` 只统计函数轨道绘制，不含整个窗口合成；`Hover gap` 测量在两个切片行之间判定未命中的时间，不含等待提示出现的延迟：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-calls.dat").write_bytes(container(args=False, dense_pages=14000))'
xvfb-run -a -s '-screen 0 1920x1200x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-calls.dat" --dense-calls
```

在生成命令中加入 `dense_interleaved=True` 可复测两个任务交错时的索引速度。同一测试还会验证聚合计数只包含所选任务，以及点击切片能打开准确的原始记录。 Add `dense_interleaved=True` to benchmark two interleaved tasks. The same check verifies per-task group counts and exact event selection on a slice click.

设置 `FG_TEST_INDEX_NOTIFICATIONS=1` 会分开记录读取任务事件、准备切片和构建原生任务索引的耗时。这些计时不包含各批次之间让出 UI 的等待，也不等于首帧时间。索引百分比最多每 50 ms 左右刷新一次；开始、阶段切换和结束状态仍即时更新。 / Set `FG_TEST_INDEX_NOTIFICATIONS=1` to time event reads, slice preparation, and the native task index separately from first-frame latency. Progress percentages refresh at most about every 50 ms; start, phase changes, and completion are shown immediately.

原生调用解码按事件格式复用字段偏移和宽度，并按记录的字节序读取。CI 用大端 32 位样本验证普通入口与返回配对，以及带返回地址的入口上的重调度标记。 / The native decoder reuses field layouts and reads values in the recording's byte order. Big-endian 32-bit fixtures verify entry/return pairing and rescheduling markers for return-address entries.

没有 `sched_switch` 格式的流按小批次读取函数记录，减少反复获取解码锁的开销，同时保留 UI 让出机制。测试还验证切换 CPU 筛选时取消上一帧的点击，以及恢复筛选后能选中准确的原始记录。 Streams without a `sched_switch` format decode call records in small batches to reduce lock overhead while continuing to yield to the UI. The test also checks that changing the CPU filter discards clicks from the previous frame and accepts fresh ones against the restored filter.

使用 `QT_SCALE_FACTOR=1.25`、`1.5` 或 `2` 重跑 `--dense-calls`，可验证聚合切片的选中描边贴齐边缘，内部仍保留灰色。用 Xvfb 测试时可将虚拟屏幕调大到 `3200x2000x24`。 Rerun `--dense-calls` with `QT_SCALE_FACTOR=1.25`, `1.5`, or `2` to check that selection outlines stay aligned without recoloring the group. Use a larger Xvfb screen such as `3200x2000x24` for these scales.

用 `--deep-paint` 测量 48 层密集轨道的同视口重绘，以及平移、缩放和逐像素纵向滚动后的首帧。报告将模型或视口更新与绘制、`grabFramebuffer()` 读回分开计时；设 `FG_DEEP_PAINT_NATIVE_ONLY=1` 可在计时样本中跳过 FuncGraph 图层，作为原生轨道对照。测试比较短距离滚动与从底部返回同一位置的画面，并验证新露出的轨道能命中、滚动会取消未完成的点击。 Use `--deep-paint` to measure repeated redraws and the first frame after a pan, zoom, or one-pixel vertical scroll. It reports model or viewport updates separately from paint and framebuffer readback. Set `FG_DEEP_PAINT_NATIVE_ONLY=1` to omit the FuncGraph overlay during timed samples only. The test compares the same position reached by a short scroll and by returning from the bottom, checks hit targets on newly visible lanes, and verifies that scrolling cancels unfinished clicks.

`pan` 在两个时间窗口之间往返；`pan-forward` 连续推进 15 步，测量首次绘制不同时间窗口的开销。`scroll-tracks` 每步向下滚动一条轨道加一个逻辑像素，测量跨缓存边界的开销。测试还比较连续滚动与直接跳回同一位置的画面。 `pan` alternates between two time windows; `pan-forward` measures first-frame cost for 15 distinct windows. `scroll-tracks` advances by one lane plus one logical pixel per step to exercise cache boundaries. The test also compares continuous scrolling with jumping directly to the same position.

任务图层只在纹理尺寸变化时重新分配存储。同尺寸平移更新已有纹理，单次选中变化仍可只更新受影响的行。1,344,000 条记录、48 层合成样本在 150% 缩放和软件 OpenGL 下运行 `--deep-paint`，OpenGL 纹理分配从 125 次降到 25 次；五轮交替测量的 `pan-forward` p50 中位数为 7.12 → 6.91 ms，含绘制和帧缓冲读回，不代表屏幕呈现延迟。 / The task layer reuses its texture allocation when the image dimensions stay the same; selection changes still support partial uploads. The software-GL benchmark includes framebuffer readback, not display latency.

`Deep frame scroll split` 另外报告前 4 步的最大耗时和后 11 步的 p50/p90，便于区分初次遇到不同像素对齐位置时的绘制成本与持续滚动开销。比较结果时保持视口尺寸和缩放比例一致。 The scroll split reports the maximum for the first four steps and p50/p90 for the remaining eleven. Compare runs at the same viewport size and scale to distinguish initial raster work from sustained scrolling.

在 48 层样本中加入 `dense_interleaved=True`，用 `--peer-event-paint` 测量固定时间窗内切换无关任务事件的首帧。测试验证 Events 仍选中准确的行、相关调用的高亮能正常出现和清除、A/B 不变。 Add `dense_interleaved=True` to the 48-level fixture and run `--peer-event-paint` to measure switching between unrelated events at a fixed time range. The test checks exact Events selection, call highlighting, and unchanged A/B markers.

在同一个 48 层样本上用 `--selection-paint` 测量切换可见调用后的首帧。视口不变时，选择变化只重绘旧、新高亮所在的轨道，其他轨道复用现有缓存。若同一像素内的调用重叠，选中项绘制在最上层，悬停也优先命中该项。测试比较增量和完整重绘的像素，同时验证精确事件行、时间窗和 A/B 不变。 Run `--selection-paint` on the same 48-level fixture to time switching between visible calls. A selection change on a fixed viewport repaints only the old and new highlighted lanes. The selected item stays visible and receives hover priority when calls overlap in one pixel. The test compares incremental and full redraws pixel for pixel and checks the exact event, time window, and A/B markers.

时间窗和轨道范围不变时，选中态直接更新已有图层；只在 OpenGL 仍持有该图层的上一版纹理时局部上传。1,344,000 条记录、48 层合成样本，三轮新旧版交替测量的中位数：100% 显示缩放下从 1.87 ms 降至 1.08 ms，150% 下从 2.80 ms 降至 2.05 ms。该计时含调用选择、绘制与帧缓冲读回，不是实际屏幕呈现延迟。

可设 `FG_DEEP_PAINT_FRAME=/path/to/frame.png` 导出同一视口的首帧，逐像素比较不同版本的绘制结果。

在同一 48 层样本上改用 `--pointer-hover`，可测量停在同一事件和横扫原生事件轨道的处理耗时，并检查移动指针标线不会触发整张时间轴反复重绘。计时不包含屏幕呈现。 Use `--pointer-hover` with the same 48-level fixture to time hover event handling and check that moving the cursor line does not repeatedly repaint the native plot. It does not time screen presentation.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-deep-paint.dat").write_bytes(container(args=False, dense_pages=14000, dense_depth=48))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-deep-paint.dat" --deep-paint
```

用同一份记录运行 `--offscreen-event-paint`，测量固定视口下连续选择视口外调用的开销。测试验证 Events 保留精确行、A/B 和当前轨道像素不变，平移到目标后仍有高亮。 Use `--offscreen-event-paint` with the same recording to measure selection outside a fixed viewport. It checks exact Events rows, unchanged A/B markers and track pixels, and the highlight after panning to the selected call.

可用 `FG_DEEP_PAINT_FRAME=/path/to/frame.png` 保存平移、缩放及滚动等对照帧，包括切换选中函数前后的同位置画面。纵向滚动会复用缓存覆盖的轨道；非整数缩放下，不同的设备像素对齐方式分别生成画面，但共用切片分组和点击区域。验证 1.5× 时，可设置 `QT_SCALE_FACTOR=1.5` 并将 Xvfb 屏幕改为 `2400x1500x24`，保持逻辑视口大小不变。 Set `FG_DEEP_PAINT_FRAME=/path/to/frame.png` to save pan, zoom, and scroll frames, including the same scroll positions before and after selecting a different call. Vertical scrolling reuses cached lanes. At fractional scale, each device-pixel alignment gets its own frame but shares the slice grouping and hit targets. To test at 1.5×, set `QT_SCALE_FACTOR=1.5` and use a `2400x1500x24` Xvfb screen to keep the logical viewport size unchanged.

用 `--dense-search` 测量从输入到结果就绪（含防抖）、稀疏结果上细化关键词，以及从点击 **Next** 到原始事件选中的时间。测试检查缩短或替换关键词后能找回匹配项，并验证精确计数、时间顺序和 A/B 标记。 Run `--dense-search` to measure results-ready latency (including typing debounce), refining a sparse query, and the first jump to a raw event. It verifies that shortening or replacing the query restores matches, without changing trace order or A/B.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-search.dat").write_bytes(container(args=False, dense_pages=14000, dense_interleaved=True, dense_sparse=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-search.dat" --dense-search
```

在同一生成命令中增加 `dense_sparse_symbols=96`，再用 `--dense-search=multi` 复测。三处稀疏命中分属两个函数；测试在 **Whole task** 和 **Between A/B** 之间反复切换并报告 p50，还会验证常见子串匹配许多函数时的计数、精确搜索、时间顺序以及跨 A/B 边界的调用。 Add `dense_sparse_symbols=96` and use `--dense-search=multi` to measure scope switching for a substring shared by two sparse symbols and verify the exact counts and boundary behavior.

用 `--dense-tree` 验证大记录末段的父调用、返回事件定位、跨范围的阅读位置和原生筛选；测试也检查翻回不同页时恢复各自的滚动位置和分支、续页不跳过或重复调用、缩窄 A/B 后最后一页正确结束，并报告 **All tasks** 来回翻页的中位耗时。 Use `--dense-tree` to verify enclosing calls, exact distant returns, stable markers and viewport, and responsive, cancellable rebuilds. It also checks per-page reading position and branch restoration, exact continuation and the last page of a shortened A/B range, and reports the median forward and backward latency in **All tasks**.

`--dense-tree` 还测量 **All tasks** 中三页往返的耗时，检查已准备行是否复用，并验证打开第四页后会淘汰最久未访问的一页。 / It also measures a three-page round trip, checks prepared-row reuse, and verifies eviction of the least recently visited page when opening a fourth.

同样用这份密集样本运行 `--wide-tree-markers`：只设置 A 或 B 时，标记在当前页内移动只更新高亮；目标调用不在本页时才换页。始终保留时间窗和 Events 对应的原始行。 With one marker set in a wide time window, the Call Tree follows the exact call and keeps its page until the marked call is on another page.

该测试还覆盖逐步离开隐藏的范围外预览：聚焦分支、选中范围内的返回、再恢复全树，保持同一事件和时间窗。 The test also checks that returning to the full tree after a hidden outside-range preview is removed preserves the exact selected event and time window.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-tree.dat").write_bytes(container(args=False, dense_pages=14000, dense_tree=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-tree.dat" --dense-tree
```

Set `FG_TEST_TREE_REPLACEMENT` to a trace generated with `container(repeated_child=True, child_duration=1800, child_spacing=20000)` to also check that opening another trace invalidates cached records at the same row numbers. 将 `FG_TEST_TREE_REPLACEMENT` 指向按上述参数生成的记录，可额外验证换文件后不会沿用旧记录的解码结果。

同一份大记录可用 `--call-tree-pager-layout` 验证窄、宽侧栏重排时保留调用、A/B、时间窗和翻页焦点。设置 `FG_CALL_TREE_PAGER_SCREENSHOT` 可保存两种宽度的截图。

用 `--dense-tree-context` 复测在 5,000 条调用的树中切换调度事件。它检查最内层调用、父调用和无匹配三种情况，保留 Events 原始行、时间窗和 A/B，并报告从选行到更新高亮的耗时。 This check measures selection-to-highlight latency on a 5,000-call page and verifies exact scheduling context without rebuilding the tree.

用 `container(args=False, dense_pages=760, dense_tree=True)` 和 `--call-tree-pause` 检查隐藏的 Call Tree 不继续读取事件，返回后不重扫，并覆盖暂停期间改范围和重载记录。时间轴刷新但时间边界不变时，Call Tree 继续建树；A/B 固定范围时，平移也不会拖延建树。 This check covers pause and resume, invalidation on range or recording changes, same-range timeline updates, and panning with a fixed A/B range.

`--call-tree-stream-labels` 加载 `container(child_name="first_reader")` 及同路径加 `.other.dat` 的 `container(child_name="second_reader")`。两个录制中相同地址的函数必须显示各自的名字；同页缓存不跨录制复用符号。 This check keeps same-address symbols separate across the two recording streams.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-dense-tree-context.dat").write_bytes(container(args=False, sched=True, dense_pages=120, dense_tree=True, dense_tree_context=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-tree-context.dat" --dense-tree-context
```

验证深层时间轴时，可用首条事件所属任务有 31 个完整调用层级的记录，并把第二份记录参数换成 `--all-levels=31`。
用 `container(stack_frames=2048, stack_base_depth=101, stack_depth_step=2, args=False, extra_graph_tasks=1)` 与 `--sparse-depth-index` 验证跳号深度压缩、最深层精确选中原始事件，以及切换任务后恢复深层阅读位置。同一用例也验证 **Go to call depth** 的鼠标和键盘操作、缺失与隐藏深度的提示、跳转和返回。时间轴直接从首条可见轨道开始绘制，不遍历上方轨道；查找和导出仍使用记录里的实际深度。
用 `container(repeated_child=True, extra_graph_tasks=1)` 生成的同类记录可运行 `--stack-reading`，验证窄屏筛选提示、显式调整筛选后返回深层切片，以及在调用栈中用键盘操作时间轴时保留阅读位置、焦点和原始事件选中项。额外的任务用于验证选中无关事件后 `F` 回退到 A/B 区间。

用 `container(stack_frames=1024, args=False)` 和 `--deep-stack-pages` 验证深栈按需加载、鼠标和键盘跳转、精确恢复及重载清理。用加大字号的窄右栏检查帧范围和翻页按钮完整换行，加宽后还原为单行，并保留焦点、原始事件、时间窗和 A/B。测试也测量在 **Arguments** 页反查相邻深层调用的耗时。
加入 `extra_graph_tasks=4` 后，用 `--deep-stack-revisit` 验证 **Events** 停在其他行时，切回任务仍恢复原调用栈的页码和滚动位置，包括任务索引被淘汰后重新建立的情况。
同一份 1024 帧样本用 `--funcgraph-stack-session` 和 `--funcgraph-stack-append` 验证重新打开会话或追加记录时保留调用栈页码和滚动位置。 Use these modes with the 1024-frame fixture to verify page and scroll restoration on session reopen or trace append.
用 `container(stack_frames=1057, stack_base_depth=17, args=False)` 和 `--deep-stack-pages=partial` 验证缺失早期祖先仍有正确的帧数、最后一页与返回位置。
同一样本用 `--tall-timeline` 验证超高画布仍只分配视口大小的帧缓冲区、各层切片与底部原生轨道精确命中，以及标尺和 A/B 不受滚动影响。设置 `QT_SCALE_FACTOR=1.25` 可复测高 DPI；设置 `FG_TALL_TIMELINE_FRAME` 可保存各位置的帧缓冲区截图。

用 `container(stack_frames=1024, args=False, extra_graph_tasks=4)` 和 `--deep-stack-revisit` 验证切换任务、折叠详情和索引淘汰后的恢复。 Use `--deep-stack-revisit` with this fixture to verify page and scroll restoration after task switches, while details are collapsed, and after index eviction.

验证详情和事件跳转时，可生成带返回地址、参数和返回值的嵌套调用样本。其中穿插另一个任务的事件，验证索引跳过无关事件后仍能精确配对：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/function-details.dat").write_bytes(container(retaddr=True, dynamic_args=True, interleaved_task=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/function-details.dat" --function-details=recorded
```

The test resizes the viewport just after a slice click and verifies that the original event is still selected. Use `--function-details=preset` with the same fixture to also test switching presets, source highlighting, inline-frame navigation, restoring inline tracks when switching tasks with Events open, and retaining the selected call when the layout changes. 测试会在点击切片后立即调整视口高度，验证仍能选中对应原始事件。用同一个样本加 `--function-details=preset` 还可验证切换预设、源码高亮、内联帧跳转、保持 Events 打开时切回任务恢复内联轨道，以及在宽窄布局切换时保留选中调用。

有内联链时，Source 默认显示最内层的高亮调用行。点 **Inline chain**（窄栏内在 **More** 菜单中）可浏览各内联帧，再点 **Call Site** 回到调用行。同一测试验证源码前有多行上下文时仍准确定位，并检查窄栏菜单入口。 / Source opens on the innermost highlighted call site. Use **Inline chain** (under **More** in a narrow pane) to browse the frames, and **Call Site** to return to that line.

`--function-details=preset` 也模拟旧查询卡住时切换预设或调用，验证新选择能获取元数据、旧解析进程退出，且隐藏的 Source 页不会重绘。还验证从父调用返回会恢复源码的横向与纵向阅读位置，预设变更后不会恢复过期位置。 This mode also checks that a blocked lookup is replaced, hidden Source stays unrendered, and Back restores both source scroll axes without applying an obsolete position after a preset change.

同一测试让源码受控等待，验证参数先到、源码完成或失败不重绘参数，以及旧配置下的参数不会短暂显示。 The test also holds the source lookup to verify early argument delivery, stability on source completion or failure, and rejection of obsolete configuration results.

在样本生成命令中加 `root_on_second_cpu=True`，再运行 `--function-details=preset`，同时验证不同 CPU 上的父子调用与内联轨道筛选。 Add `root_on_second_cpu=True` to cover inline-track filtering for a call whose parent ran on another CPU.

验证抢占与重调度采样，包括字段缺失时的显示 / Verify recorded and missing scheduling samples:

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-scheduling.dat").write_bytes(container(retaddr=True, dynamic_args=True, entry_flags=4, exit_flags=34, entry_preempt=0xa3, exit_preempt=0x40)); Path("build/ks-no-scheduling.dat").write_bytes(container(args=False, retval=False, scheduling_fields=False))'
for mode in scheduling no-scheduling; do
  xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
    "$PWD/build/ks-$mode.dat" "--function-details=$mode"
done
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-scheduling.dat" --reschedule-markers=recorded
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-no-scheduling.dat" --reschedule-markers=unmarked
```

Test task switching, view restoration after cache eviction, and invalidation on reload / 验证任务切换、索引淘汰后恢复查看位置，以及重载时清除状态：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/task-revisit.dat").write_bytes(container(interleaved_task=True, extra_graph_tasks=4, sched=True, blocked_reason=True, gap_wait=True))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/task-revisit.dat" --task-revisit
```

选中任务后，不用再点时间轴即可用 `W` 缩放、`A` / `D` 平移、`0` 复位。如果轨道尚未显示，焦点会在就绪时返回时间轴，但不会打断已切到 Events 等控件的操作。用 `--task-picker` 验证鼠标和键盘选任务及随后的快捷键。 After choosing a task, navigate immediately with `W`, `A` / `D`, or `0`. If the timeline is not yet visible, focus returns when it is ready unless you have already moved to Events or another control. Use `--task-picker` to verify both ways of choosing a task and the subsequent shortcuts.

同一份记录用 `--plugin-reload` 验证重载会在释放旧记录前重置两条流的处理插件，并保留各流的启用状态。 Use `--plugin-reload` with the same fixture to check that reloading resets both streams' processing plugins before releasing the old rows and preserves which plugins are enabled.

用 `--task-preview` 验证同一份记录切换任务时只显示一条预览、同高度的缓存轨道及时重绘、右键可保留轨道，且不会移动时间窗和 A/B。 Use `--task-preview` with the same fixture to check that switching tasks uses a single temporary plot, same-height cached plots repaint, and the menu can keep a plot without moving the time range or markers.

Use `--task-viewport` with the many-task fixture (`container(extra_graph_tasks=50000)`) to check that only kept native task plots near the viewport are built. Scrolling still preserves plot order, exact task hit testing, and FuncGraph lanes whose native task header has scrolled out of view. 用多任务样本和 `--task-viewport` 验证仅构建视口附近的原生任务轨道；纵向滚动不改变轨道顺序，滚回可准确点选，任务标题滚出后仍可查看其 FuncGraph 切片。

同一份记录用 `--task-picker-streams` 验证追加记录后按流筛选、清空查询时保留流范围、同 PID 的准确选择和重载清理。 Use `--task-picker-streams` with the same fixture to verify stream labels, retained stream scope when clearing the query, exact selection of duplicate PIDs, and filter reset on reload.

Use `container(args=False, warmup_pages=1, extra_graph_tasks=1, sched=True, blocked_reason=True, sched_scale=1000)` with `--initial-timeline-task` to verify the initial task, exact return/wake-up highlighting, and preservation of the Events selection, active tab, time window, and markers. 用该混合样本验证初次和再次展开时正确高亮返回或唤醒对应的区间，同时保留当前页签、Events 选中行、时间窗和 A/B。

Verify timeline feedback with the dense-call fixture and an empty-task fixture / 用密集调用和空任务样本验证时间轴反馈：

进度及空任务提示不遮挡时间标尺。已有轨道时，提示在右下角；CPU 已折叠且还没有可显示的轨道时，提示在中央。任务索引显示当前 PID；有多个任务时可用 **Switch task…** 换任务，不用关闭时间轴。按 `Esc` 只关闭选择器；**Cancel** 则停止准备并收起 FuncGraph 轨道。 Progress and empty-task notices float at the lower right when plots are present, or in the center when there are no visible tracks. During indexing the notice shows the current PID. **Switch task…** replaces the current request without closing the timeline; `Esc` only dismisses the picker, and **Cancel** stops preparation and closes the FuncGraph tracks.

空任务提示可直接用 **Try PID …** 尝试有函数入口和返回事件的任务；没有建议时，**Choose task…** 打开任务列表。换任务不会移动时间窗口或 A/B。可在桌面预览包运行 `./start --empty-task-demo` 试用。 / From an empty-task notice, try a task with recorded function endpoints or open the task picker without changing the current time window or markers.

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/ks-empty-task.dat").write_bytes(container(args=False, warmup_pages=1))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-dense-calls.dat" --timeline-notice=progress
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-empty-task.dat" --timeline-notice=empty
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/ks-empty-task.dat" --timeline-notice=collapsed
```

用 `container(extra_graph_tasks=50000)` 生成多任务样本，再用 `--large-catalog` 测量列表就绪时间、UI 心跳最长间隔以及任务下拉框打开、筛选和清除搜索的耗时。同时验证选中任务的滚动定位、精确 PID 查找、收起后恢复和重载。 Use `--large-catalog` with the same many-task fixture to measure catalog readiness, the longest UI heartbeat gap, and picker open and filter costs.

Set `FG_TEST_CATALOG_NOTIFICATIONS=1` with `--large-catalog` to identify slow Qt events during the initial open. `--event-column-resize` checks that resizing the window preserves manual event column widths and selection while adapting the `Info` column. `--large-catalog` 可加 `FG_TEST_CATALOG_NOTIFICATIONS=1` 定位首次打开时耗时的 Qt 事件；`--event-column-resize` 验证窗口缩放保留手调列宽和精确选中行，只调整 `Info` 列。

百万行以上的样本可用 `--event-column-fit` 检查初始列宽测量预算，以及双击分隔线是否继续使用完整的手动适配预算。

Use `--task-revisit=PID,PEER` to measure repeated switches between two tasks whose indexes fit in the cache. Omitting `PEER` uses another task in the stream. The test reports separate medians for index restoration and the first displayed frame. To test two sparse tasks after a long scheduling prefix, add `sched_noise_pages=22500` to the task-revisit fixture above and run `--task-revisit=42,7`.

用 `--task-revisit=PID,PEER` 测量在两个可缓存任务之间反复切换的耗时，分别报告索引恢复和首帧显示的中位数。省略 `PEER` 时使用同一流中的另一个任务。可在上面的任务切换样本中加 `sched_noise_pages=22500`，然后用 `--task-revisit=42,7` 测试大量调度事件后的两个稀疏任务。

`--dense-calls` reports the time from task expansion to the first presented frame containing the FuncGraph overlay, and the longest UI timer gap in that interval. Compare multiple runs of the same recording and display setup. `--dense-calls` 会报告从展开任务到首次呈现 FuncGraph 时间轴的耗时，以及这段时间内 UI 定时器回调的最长间隔；对比时请保持记录和显示设置一致，并重复多次。

The initial task survey counts recorded function entries per task and stream. On first selection, FuncGraph uses that count to avoid growing the call array repeatedly. The upfront reservation is capped at 64 MiB; larger tasks still grow their index on demand, without dropping calls. Use `dense_pages=32000` with the dense-call fixture to exercise that fallback. 首次扫描按任务和流统计函数入口，第一次选中任务时据此预留调用索引空间，减少扩容复制。预留上限为 64 MiB，超大任务仍按需增长，不丢弃调用；用 `dense_pages=32000` 可验证这条路径。

`--task-first-switch=PID` 测量第一次切换到指定任务的索引和显示耗时，不含文件打开及首次任务发现。验证稀疏区间之间的等待配对，用 `container(gap_wait=True, sched=True, blocked_reason=True, sched_only=True, sched_scale=1000)` 和 `--wait-details=gapped`；改用 `container(gap_wait=True, sched=True, blocked_reason=True, lost=2)` 和 `--wait-details=gapped-lost`，验证丢失事件打断调用与等待配对。

给上述仅调度样本增加 `sched_noise_pages=13000`，可在前面加入 65 万次无关的调度切换。切换任务时按流复用已解码的连续前缀，并从目标任务首次切出的位置开始处理调度事件。8 MiB 的精确路由用完后，最多再用 128 KiB 的分块摘要排除无关切换；可能涉及所选任务的记录仍会读取原始字段。函数事件和丢失标记仍会扫描，首次切出索引共限 8192 个任务。

用 `--task-first-switch=42` 测量切换耗时；再用 `--wait-details=gapped` 确认末尾的阻塞和唤醒事件仍精确配对。将 `sched_noise_pages` 增至 `22500`（112.5 万次切换），加 `sched_noise_early_wait=True` 并用 `--wait-details=gapped-routed-tail` 检查摘要区间前后的等待都能定位。另用 `sched_noise_lost=2` 和 `--wait-details=gapped-prefix-loss` 验证：即使跳过已确认无关的调度切换，丢失标记仍会触发 **partial data**。

Add `sched_noise_pages=13000` to benchmark skipping a verified switch prefix, or `22500` to exceed the exact-route budget and use compact summaries. `--task-first-switch=42` times the new task index; `--wait-details=gapped` verifies the exact wait endpoints after the noise. Add `sched_noise_early_wait=True` and use `--wait-details=gapped-routed-tail` to check both ends of the compacted interval. With `sched_noise_lost=2`, `--wait-details=gapped-prefix-loss` checks that loss is still reported when the prefix is skipped.

Test discovery and rendering beyond the former two-million-row cutoff / 验证能定位并渲染原来 200 万条限制之后的任务：

```bash
PYTHONPATH=tests python3 -c 'from pathlib import Path; from raw_fixture import container; Path("build/function-details-late.dat").write_bytes(container(args=False, warmup_pages=15000))'
xvfb-run -a -s '-screen 0 1600x1000x24' "$ks/plugin/calltree-smoke" "$ks/lib/plugin-funcgraph.so" \
  "$PWD/build/function-details-late.dat" --late-task
```

`--late-task` reports separate timings for catalog publication and the target task's lane layout, excluding trace-file loading. `--late-task` 分别报告任务目录就绪和目标任务轨道布局就绪的时间，不含打开文件的时间。

The temporary native task track reuses the task's observed row bounds to skip unrelated prefixes and suffixes while building its scheduling index. Synthetic or lost-event rows may conservatively extend the bounds. `calltree-smoke --native-task-bounds` checks that the indexed intervals agree with a full scan, including the original margins and same-PID tasks in other streams.

临时调度轨道复用任务的记录行范围，建立索引时跳过无关的记录前缀和后缀。合成或丢失事件可能扩大扫描范围。`calltree-smoke --native-task-bounds` 将结果与全表扫描逐项比较，检查边界、边距及跨流同 PID。

## Use an existing KernelShark installation / 使用已有的 KernelShark

This optional plugin targets **KernelShark 2.2.1 / Qt 5.15**. Use the configured source tree that matches the running KernelShark and the directory containing its shared libraries. If you have a fresh checkout of the `kernelshark-v2.2.1` tag, configure it first (`cmake -S "$KS_SRC" -B /path/to/kshark-build`); this generates `src/KsCmakeDef.hpp`. See the KernelShark source tree for its build dependencies. Other versions, including Qt 6 builds, are not tested or supported by this build configuration.

原生调用树需要仓库版的界面接口。上游原版 KernelShark 仍可使用下方的浏览器报告入口。插件需要与运行中的 KernelShark 匹配的 **2.2.1 源码和共享库**，以及 Qt 5.15 开发环境。先配置 KernelShark 源码以生成头文件，再从 FuncGraph 根目录构建插件。若 `KsCmakeDef.hpp` 不在源码的 `src/`，请同时传 `-DKERNELSHARK_GENERATED_DIR=包含该头文件的目录`：

```bash
KS_SRC=/path/to/configured/kernel-shark
KS_LIBS=/usr/local/lib64  # adjust if your libraries are installed elsewhere
cmake -S integrations/kernelshark -B build/kernelshark-plugin \
  -DKERNELSHARK_SOURCE="$KS_SRC" -DKERNELSHARK_LIBRARY_DIR="$KS_LIBS"
cmake --build build/kernelshark-plugin
```

## Use / 使用

Already inspecting a task in **FuncGraph Timeline**? Click **HTML report…** in its toolbar, or choose **View → HTML report…** when the button does not fit. The dialog preselects the trace file, buffer, task and preset. The report opens on the current time viewport by default; use **Between markers A/B** when both markers are set, or **Fit report** for an overview. It retains slice coloring and, for the same task and buffer, the display CPU and last visible recorded call depth. Calls use the entry CPU and waits use the switch-out CPU, even across migrations. In **Timeline → Tools**, choose **All CPUs** or **All levels** to bring back hidden slices. The depth limit compacts call lanes without hiding waits. Neither setting discards data; **Export CPU** and **Time filter** do.

已在 **FuncGraph Timeline** 查看任务时，点击工具栏的 **HTML report…**；如果工具栏放不下该按钮，选 **View → HTML report…**。无需重新选择记录、缓冲区、任务和预设。HTML 默认打开到当前可见时间范围，也可选 **Between markers A/B** 或 **Fit report**。切片配色会沿用；保留同一任务和缓冲区时，也会沿用显示 CPU 和原生视图里最深的可见记录层级。调用按入口 CPU、等待按切出 CPU 判断，即使结束时已迁核。在 **Timeline → Tools** 中选择 **All CPUs** 或 **All levels** 可恢复对应的隐藏切片。限制深度会压缩调用轨道，但不会隐藏等待段。这两个显示设置不裁剪数据；**Export CPU** 和 **Time filter** 才会裁剪。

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
ks="$PWD/build/kernelshark"
xvfb-run -a "$ks/plugin/report-smoke" "$ks/lib/plugin-funcgraph.so" "$PWD/fgreport" /path/to/trace.dat my-instance
```

Set `FG_TEST_REPORT_TIMELINE_ONLY=1` to exercise the smaller report and verify that the browser opens directly on Timeline. 加 `FG_TEST_REPORT_TIMELINE_ONLY=1` 可验证仅生成时间轴的模式及打开时的默认视图。

对 `container(repeated_child=True)` 记录，可用 `QT_FONT_DPI=144 FG_TEST_REPORT_PID=42 FG_TEST_REPORT_SCOPE=markers FG_TEST_REPORT_CALL=on FG_TEST_REPORT_TOOLBAR_REFLOW=1` 验证大字体下按钮的宽窄切换，并从 **View** 菜单生成继承所选调用及标记范围的报告。

Set `FG_TEST_REPORT_SAVE=new` to verify that the report opens from the chosen location. Use `replace`, `decline`, `clear`, `late`, or `trace` to test replacement, returning to a temporary preview, a destination created during generation, or protection of the open trace. Combine `replace` with `FG_TEST_REPORT_JOB=cancel` or `fail` to check that the original file survives. 用 `FG_TEST_REPORT_SAVE=new` 可验证另存后的打开路径；切换相应模式可验证覆盖确认、取消、失败和原始记录保护。

大任务列表可用 `container(extra_graph_tasks=50000)` 测试：在上述命令前设置 `FG_TEST_REPORT_PID=49000`，缓冲区参数用 `-`。测试会记录对话框和列表的打开时间，滚动并点击该 PID，再核对报告参数与 HTML 输出。再加 `FG_TEST_REPORT_PID_INPUT=1` 可验证直接输入、清空和无效 PID 的行为。

For the large-task fixture, set `FG_TEST_REPORT_PID=49000` and pass `-` for the main buffer. The test times dialog and picker opening, scrolls to the PID, clicks it, and checks the report arguments and HTML output. Also set `FG_TEST_REPORT_PID_INPUT=1` to exercise exact input, clearing and invalid PIDs.

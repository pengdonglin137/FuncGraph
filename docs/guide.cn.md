# FuncGraph 使用指南

[English](guide.en.md) · [快速开始](../README.cn.md#快速开始) · [命令行参考](cli.cn.md)

按你现在的问题选一条路径，不用从头读完整篇指南：

| 我想…… | 从这里开始 |
| --- | --- |
| 不安装、不采集，先看一个真实案例 | 打开 [在线混合报告](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html)，选中 `dispatch_datagram` 查看参数和调用点；要在本地重放记录，跟着 [离线样例](examples.cn.md) 做。 |
| 已有 trace，想打开或生成报告 | 看 [输入方式](#43-输入方式) 或 [按格式选命令](../README.cn.md#已有记录直接生成报告)；用 [KernelShark 桌面包](../README.cn.md#试用-kernelshark-桌面包) 可以直接打开 `.dat`。 |
| 录制自己的问题 | 先确定要看 [内核、用户态还是两者](capture.cn.md#选择安装包与采集模式)，再按对应步骤采集。 |
| 判断一次调用为什么慢 | 跟做[耗时分析示例](examples.cn.md#从总耗时找到证据)，再对自己的记录查看[耗时明细](#65-悬停提示和详情面板)；看到 off-CPU 段时可先跟做[等待链示例](examples.cn.md#读懂一次-off-cpu-等待)。 |
| 在长报告里找某条记录，或比较两次运行 | 按 CPU、任务或事件类型 [筛选 Text](#57-统一过滤器)，或按 [对比视图](#8-对比视图) 准备前后两份记录。 |
| 看不到源码、参数或调度信息 | 先查 [常见问题](#10-常见问题)，再核对 [采集选项](#33-每个选项影响报告的哪部分) 和 [报告参数](#42-参数分组说明)。 |

## 目录

1. [概述](#1-概述)
2. [安装](#2-安装)
3. [采集 trace](#3-采集-trace)
4. [生成报告](#4-生成报告)
5. [文本视图](#5-文本视图)
6. [时间轴视图](#6-时间轴视图)
7. [分析面板](#7-分析面板)
8. [对比视图](#8-对比视图)
9. [导出与自动化](#9-导出与自动化)
10. [常见问题](#10-常见问题)
11. [报告行为与实现参考](#11-报告行为与实现参考)

---

## 1. 概述

FuncGraph 读取内核 `function_graph` 文本、trace-cmd 容器和带补丁 uftrace 的记录目录 / JSONL，
支持仅用户态、仅内核态及混合调用。默认生成可离线打开的单文件 HTML；大报告可选择
sidecar 目录并通过 `fgview` 打开。报告包含以下标签页：

| 标签页 | 内容 | 需要 |
|---|---|---|
| **Text** | 原始 trace 逐行显示，加上源码定位、折叠、过滤和耗时热力图 | 默认生成 |
| **Timeline** | 每个任务一条轨道的时序火焰图，横轴是时间，纵轴是调用深度；附带错误、临界区、调度延迟、唤醒等分析 | `--timeline` |
| **Compare** | 和另一份 trace 按函数比较调用次数和耗时 | `--compare BASE` |

一个典型流程：

```bash
# 目标机上（root）：采集一条命令的执行过程，带调度事件和开销标定
fgcapture.sh --sched --calibrate -o /tmp/ftrace.txt -- cat /nonexistent

# 开发机上：生成报告
python3 funcgraph.py --timeline --enable-fold --filter --fast \
    --vmlinux vmlinux --kernel-src linux/ \
    --base-url https://elixir.bootlin.com/linux/v6.18/source \
    --output report.html ftrace.txt
```

## 2. 安装

只打开已有的单文件 HTML？用浏览器即可，不必安装 FuncGraph。
要从原始记录生成 HTML，请按 [README 的安装步骤](../README.cn.md#安装) 安装 `fgreport`；
如果已检出仓库，也可以直接运行 `python3 funcgraph.py`。

- **ftrace 文本、已导出的 FuncGraph JSONL、纯内核采集：** 通用 `py3-none-any` wheel 即可。
- **用户态或混合采集、uftrace 记录目录：** 选匹配架构的原生 wheel，自动使用内置的补丁版 uftrace；见[系统运行库和采集模式](capture.cn.md#选择安装包与采集模式)。
- **trace-cmd `.dat`：** 生成 HTML 前先配置 [raw 解码器](raw-input.cn.md#可选依赖)，或直接使用 [KernelShark 桌面包](../README.cn.md#试用-kernelshark-桌面包)。

下表列出生成报告时可能用到的依赖。只看 ftrace 文本中的调用结构，不需要内核镜像或源码树。

| 依赖 | 用途 | 是否必需 |
|---|---|---|
| Python 3.8+ | 主程序（只用标准库，BTF 解析也是自己实现的） | 必需 |
| binutils `addr2line`，交叉编译时用 `aarch64-linux-gnu-addr2line` 等 | 把地址解析成源码位置 | 提供 `--vmlinux` 时需要 |
| pyelftools | `--fast` 模式的地址解析（`fastfaddr2line.py`） | 用 `--fast` 时需要 |
| Pygments | `--highlight-code` 源码语法高亮 | 可选 |
| git | `--source-rev` 从 git 仓库读取指定版本的源码 | 可选 |

`--fast` 的源码片段由 Python 读取，不依赖 `gawk`；没有 `gawk` 也能显示代码行。
使用原生内核 `faddr2line` 且缺少 `gawk` 时，仍保留已解析的源码位置、链接与内联调用链，
包括 Timeline 的 CALL STACK 和已解析的尾跳转位置；需要代码上下文片段时请优先使用 `--fast`。

交叉编译的内核需要设置工具链前缀，规则和内核的 `scripts/faddr2line` 一样：

```bash
export CROSS_COMPILE=aarch64-linux-gnu-     # GCC 工具链
export LLVM=1                               # 或使用 llvm-addr2line
```

## 3. 采集 trace

### 3.1 用 fgcapture 采集（推荐）

先按观察目标选择模式；`--user` / `--mixed` 的目标程序需要插桩及调试信息：

| 模式 | 入口 | 输出 / 权限 |
| --- | --- | --- |
| 内核态（默认） | `fgcapture --kernel -o kernel.txt -- CMD` | 文本文件；root、tracefs |
| 用户态 | `fgcapture --user -o user.data -- ./app` | uftrace 目录；无需 root / tracefs |
| 同次运行的用户态 + 内核态 | `fgcapture --mixed -o mixed.data -- ./app` | uftrace 目录及恢复证据；root、空闲专用 tracefs |

用户 / 混合模式默认自动记录参数、返回值、调用点和源码元数据；混合模式还记录
可用的调度及 exec / exit 事件。默认范围为架构 syscall 根、8 层内核深度，不是全内核。
从编译、采集到生成 HTML 的可复现命令见[三种模式完整案例](capture.cn.md)，业务依赖库
的编译与跟踪见 [pigz + zlib](pigz.cn.md)。原始 `fguftrace record` 保留为专家接口。

`fgcapture.sh` 在目标机上以 root 运行。它会按场景设置 tracefs、采集、检查是否丢事件，最后恢复所有被它改过的设置。
下列旧入口及选项表用于**纯内核模式**，仍可原样使用；不要把 `-d/-p/--keep` 等
纯内核选项套用到简化的用户 / 混合封装。

```bash
fgcapture.sh -d 0.5 -o /tmp/all.txt                  # 全系统采集 0.5 秒
fgcapture.sh --sched -- cat /nonexistent             # 只跟踪一条命令（含子进程），带调度事件
fgcapture.sh --sched --calibrate -p 1234 -d 1        # 跟踪指定 pid，并标定跟踪开销
fgcapture.sh --args -g vfs_read,vfs_write -d 1       # 带函数参数，只跟踪这两个函数的调用树
fgcapture.sh -n __schedule -d 1                      # 不跟踪调度器内部的调用
```

| 选项 | 含义 |
|---|---|
| `-o FILE` | 输出文件，默认 `./ftrace.txt` |
| `-d SECONDS` | 没有指定命令时的采集时长，默认 1 秒 |
| `-p PID[,PID]` | 只跟踪这些进程（`set_ftrace_pid`） |
| `-g FUNC[,..]` | 只跟踪这些函数的调用树（`set_graph_function`） |
| `-n FUNC[,..]` | 不跟踪这些函数的调用树（`set_graph_notrace`） |
| `-b KB` | 每个 CPU 的环形缓冲区大小，默认 16384 KB |
| `--sched` | 同时记录可用的 switch / waking / wakeup 及 exec / exit 事件，用于等待链和生命周期 |
| `--calibrate` | 先用相同的选项测量跟踪开销，结果写进输出文件的第一行 |
| `--args` | 内核支持时开启函数参数（默认行为，见 3.3 节） |
| `--no-args` | 仅禁用函数参数，保留 retval、retaddr 等其他选项 |
| `--keep` | 采集后不恢复 tracefs 的原有设置 |
| `-- CMD ...` | 运行 CMD 并只跟踪它和它的子进程。命令启动时先暂停，把 pid 写入 `set_ftrace_pid` 后再继续运行 |

内核支持时默认开启的 ftrace 选项是 `funcgraph-abstime`、`funcgraph-proc`、`funcgraph-args`、`funcgraph-retval`、`funcgraph-retaddr`、`funcgraph-tail`、`latency-format`、`funcgraph-duration`、`funcgraph-cpu`、`funcgraph-overhead` 和 `funcgraph-irqs`。不支持的选项提示后跳过。

采集结束后脚本会检查有没有丢事件。如果出现 `WARNING: events were lost`，说明环形缓冲区写满被覆盖了，可以加大 `-b`、缩短 `-d`，或者用 `-p`/`-g` 缩小跟踪范围。

> 脚本通过 `trap` 在退出时恢复设置；`kill -9`、断电或内核崩溃可能来不及恢复。
> 不要把 `echo nop` 当作完整恢复：时钟、过滤、事件、CPU mask 和 buffer 等也可能改变。
> 先确认会话归属，再按保存的设置人工核对；混合封装另有 `.fgcapture/` 读回证据。

### 3.2 手动采集

仅在专用测试机上、确认顶层 tracefs 无人使用后操作。下面的命令会修改共享的 tracer 和选项，不会恢复全部原设置；日常采集请优先用 `fgcapture`。若不确定当前会话归属，不要运行这段命令。

```bash
(
    cd /sys/kernel/tracing || exit 1
    test "$(cat tracing_on)" = 0 || { echo 'tracefs is not idle; stop here' >&2; exit 1; }
    for option in funcgraph-abstime funcgraph-proc funcgraph-retval funcgraph-retaddr \
                  funcgraph-tail latency-format; do echo 1 > "options/$option"; done
    echo function_graph > current_tracer
    echo 1 > tracing_on; sleep 1; echo 0 > tracing_on
    cat trace > ~/ftrace.txt
    echo nop > current_tracer
)
```

### 3.3 每个选项影响报告的哪部分

FuncGraph 能处理任意的选项组合，缺少的信息会在报告顶部用提示条说明。

| ftrace 选项 | 提供的信息 | 缺少时的影响 |
|---|---|---|
| `funcgraph-abstime` | 每行的绝对时间戳 | 时间轴没有真实的时间轴，切片按耗时首尾相接（"压缩时间"）；看不到空隙、off-CPU 和唤醒 |
| `funcgraph-duration` | 每个函数的耗时 | 耗时改用下一行的时间戳推算，在报告里标为"估算" |
| `funcgraph-proc` | 每行的进程名和 pid | 根据上下文切换标记推断任务，推断不出时每个 CPU 一条轨道 |
| `latency-format` | flags 列：关中断、need-resched、硬/软中断、preempt 深度 | 上下文改为根据中断入口函数名推断；没有关中断、调度延迟、临界区等分析 |
| `funcgraph-retval` | 返回值 | 没有错误路径分析 |
| `funcgraph-retaddr` | 调用点（返回地址） | 没有源码位置、调用点统计和内联帧 |
| `funcgraph-tail` | 每个 `}` 后面打印函数名 | 调用配对的可靠性稍差（开了 retval 时内核本来也会打印函数名） |
| `funcgraph-args` | 函数参数 | 只是看不到参数 |
| `sched_switch` | 换出时的状态、下次实际记录到的切入 | 等待段可能缺少实测状态或恢复点 |
| `sched_waking` | 唤醒请求及其来源上下文 | 即使知道唤醒延迟，**woken by** 也可能未知 |
| 匹配的 `sched_wakeup` | 阻塞任务变为可运行的时刻 | 只有请求无法确定唤醒延迟 |

**关于 `funcgraph-args`，不同内核差别很大：**

- **6.18 及没有合入 BTF 打印优化的内核**：读取 `trace` 时格式化参数可能非常慢，树莓派 4 上实测约 36ms 一行；该环境同时开启 `funcgraph-retaddr` 时没有输出参数。这是内核限制，脚本不再自动关闭 retaddr 或强制缩小范围。需要控制开销时可自行选择 `-g/-p` 或 `--no-args`；需要单独调整字段组合时自行配置 tracefs。
- **带 BTF 打印优化的内核**（例如 7.2 的 trim_retval 补丁）：参数和返回地址可以同时输出，11.7 万行读出来约 1.1 秒。

`fgcapture.sh` 默认将可用的 args、retval、retaddr 一起开启，不运行参数探测，
不根据耗时、参数文本或内核版本自动降级。`--args` 与默认开启行为一致，
`--no-args` 仅关闭参数；实际字段由内核输出决定。用户态 / 混合采集可用 `fgcapture --user` / `--mixed`，
自动配置常见 uftrace 选项，详见[统一采集指南](capture.cn.md)。

### 3.4 跟踪开销

function_graph 在每次函数进入和退出时都执行 hook，这部分时间会算进函数的耗时里。函数下面被跟踪的子调用越多，耗时被高估得越多。实测数据：

| 环境 | 每个被跟踪子调用的开销 | 每次调用自身的测量开销 |
|---|---|---|
| 树莓派 4，6.18 arm64，开启 lockdep | 约 1.1 us | 约 0.46 us |
| QEMU x86_64，7.2 | 约 0.2 us | 约 0.1 us |

用 `--calibrate` 采集，或者转换时用 `--overhead CHILD,SELF` 手动指定开销，报告里就可以切换显示扣除开销后的耗时（见 6.7 节）。

## 4. 生成报告

### 4.1 常用组合

最省事的是用 `fgreport`（README 的"快速上手"一节）：内核路径用 `fgreport init` 保存一次，以后 `fgreport trace.txt` 就会打开全部功能生成 `trace.html`。它的预设写在 4.4 节的配置文件里，和 `funcgraph.py --preset` 通用。

提供 `vmlinux` 且已安装 `pyelftools` 时，`fgreport` 默认启用 `--fast`，无论路径来自预设、`--vmlinux PATH` 还是 `--vmlinux=PATH`。如需使用内核自带的解析脚本，传入 `-- --use-external`，不要同时启用 `--fast`。下面是直接调用 `funcgraph.py` 的写法：

```bash
# 完整报告：文本视图（折叠、过滤、函数名链接、源码高亮）+ 时间轴
python3 funcgraph.py --timeline --enable-fold --filter --func-links --highlight-code --fast \
    --vmlinux vmlinux --kernel-src linux/ \
    --base-url https://elixir.bootlin.com/linux/v6.18/source \
    --output report.html ftrace.txt

# 没有 vmlinux：只看 trace 本身和时间轴，没有源码信息
python3 funcgraph.py --timeline --enable-fold --filter --output report.html ftrace.txt

# 很大的 trace（十几万行以上）：只生成时间轴
python3 funcgraph.py --timeline --no-text-view --vmlinux vmlinux --output report.html ftrace.txt

# 先缩小范围再生成：只保留 pid 1234 中 vfs_read 的调用树
python3 funcgraph.py --timeline --pid 1234 --graph vfs_read --vmlinux vmlinux --output report.html ftrace.txt
```

### 4.2 参数分组说明

**源码定位**

| 参数 | 含义 |
|---|---|
| `--vmlinux PATH` | 用于地址到源码的解析、函数名链接和 BTF。可选 |
| `--kernel-src DIR` | 内核源码根目录，用来显示源码内容和计算相对路径 |
| `--fast` | 使用自带的 `fastfaddr2line.py` 解析地址（需要 pyelftools），比内核脚本快得多 |
| `--source-browser github\|elixir` | 在线内核源码浏览器，默认 GitHub torvalds/linux |
| `--source-browser-rev REV` | 网页端版本：GitHub 标签/分支/提交或 Elixir 版本；默认会变化的 `master` / `latest` |
| `--base-url URL` | 自定义在线源码根地址，覆盖内置浏览器设置 |
| `--func-links` | 把文本视图里的函数名也解析成源码链接 |
| `--highlight-code` | 源码块使用 C 语法高亮（需要 Pygments） |
| `--module-dirs DIR...` / `--module-srcs DIR...` | 内核模块 `.ko` 文件所在目录 / 模块源码目录 |
| `--module-url URL:mod1,mod2` | 指定某些模块使用的在线源码地址，可以重复多次 |
| `--path-prefix PATH...` | 编译时的路径前缀，从 DWARF 文件名中去掉 |
| `--entry-offset N` | 函数入口地址的偏移量，用于 `-fpatchable-function-entry` 编译的内核 |

用 `--source-browser github --source-browser-rev v7.4-rc2` 固定 GitHub 链接，也可以选择 `elixir` 及其已发布的版本。Text、源码块和 Timeline CALL STACK 共用该设置，不增加源码下载。这两个参数只改变外部跳转，不选择内嵌文件，也不会自动推断内核版本。尽量固定实际的上游标签/提交；本地定制补丁可能使行号偏移。下方的 `--source-rev` 是独立设置，不会自动复制到网页链接。命令行显式 `--source-browser` 可覆盖配置/预设中的 `base-url`；显式 `--base-url` 优先于内置设置。模块专用 URL 的优先级不变。

模块查找遵循 `--module-dirs` 的目录顺序，只匹配完整模块名，允许 `-` 与 `_` 及其混合拼写等价，
不会把 `demo_extra.ko` 当成 `demo`。同一根目录中先选原始拼写，再按 `.ko`、`.ko.debug`、
`.ko.gz`、`.ko.xz`、`.ko.zst` 的顺序选择；重复位置按较浅路径、路径字典序稳定选择。
第一有效根目录中的原名 `.ko` 可直接命中，否则按需建立目录索引，BTF、函数入口和调用点共用，
已找到和未找到的结果都在本次报告中复用，不启动额外的 `find` 进程。缺失模块不会中断报告，
对应源码保持未解析；`--verbose` 可查看选择结果。无需模块 BTF 或源码的纯 Timeline 不扫描模块树。

文件名匹配不证明二进制与采集内核一致：多版本目录请缩小到实际内核的构建/安装目录。
压缩后缀的发现不增加解压能力，源码定位仍应提供解析器可读取的、带 DWARF 的模块文件。
目录索引仅在本次运行内复用，构建产物变更后重新生成报告即可重新查找。

**源码来源**（默认读取 faddr2line 能找到的本地文件）

源码路径按原始文件名处理：空格、中文、冒号、`#`、`?` 和 `%` 在生成网页链接时自动编码，
页面中仍显示原路径，行号锚点保持独立。不要预先编码 DWARF 路径；例如文件名中的 `%2F`
表示字面字符，不会被当成目录分隔符。自定义基础 URL 中已有的编码不重复编码。

| 参数 | 含义 |
|---|---|
| `--source-rev REV` | 从 `--kernel-src` 这个 git 仓库读取指定版本的文件（`git show REV:path`）。本地工作区已切到其他分支时使用 |
| `--source-url TEMPLATE` | 从 URL 下载源码文件，模板中 `{path}` 是文件路径，`{rev}` 是 `--source-rev` 的值 |
| `--source-cache DIR` | 下载文件的缓存目录，默认 `~/.cache/funcgraph/src` |

```bash
--source-url 'https://raw.githubusercontent.com/torvalds/linux/{rev}/{path}' --source-rev v6.18
--source-url 'https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git/plain/{path}?h={rev}' --source-rev v6.18.5
```

**没有本地内核源码树时，无需下载整个仓库。** 提供与采集匹配、带 DWARF 行号信息的
`vmlinux`，用内置 `--fast` 解析文件路径/行号，再由 `--source-url` 只下载这些位置涉及的
文件，按完整下载 URL 缓存，并将命中行前后各 5 行合成到离线报告。不需要传
`--kernel-src`；多个调用点或内联帧引用同一文件时共用已下载内容。

```bash
KERNEL_REV=COMMIT_MATCHING_VMLINUX
funcgraph trace.txt --vmlinux /path/to/vmlinux --fast --func-links \
  --timeline --filter --enable-fold \
  --source-url 'https://raw.githubusercontent.com/torvalds/linux/{rev}/{path}' \
  --source-rev "$KERNEL_REV" --source-browser github --source-browser-rev "$KERNEL_REV" \
  --output trace.html
```

将 `KERNEL_REV` 换成构建该镜像时对应的提交 SHA 或标签，不依据分析主机版本或 `latest`
猜测；自定义补丁应使用对应源码仓库。只有 `System.map`、`kallsyms` 或剥离 DWARF 的符号表，
不能可靠恢复指令到源码行的映射，下载源码也不能补出该映射。未找到的位置不猜测行号；
文件下载失败时保留已解析的位置，已有缓存仍可用于重建。`--source-browser` 只设置网页跳转，
不自动联网下载源码。无本地树、按文件请求、缓存重建和缺失信息的回归测试见
[Text 功能验收](text-validation.md)。

源码缓存是可选的加速层，不是展示源码的前提。缓存不可读时会尝试下载；目录不可写、
磁盘满或缓存发布失败时，已成功下载的源码仍用于本次报告，命令行只汇总警告一次。
可用 `--source-cache /writable/path` 指定其他目录，`--verbose` 查看受影响文件及错误。
缓存写入采用独立临时文件，完整写入后原子替换，避免并发生成报告相互覆盖临时文件；
失败时尽力清理，未完成的临时文件不作为缓存读取。缓存失败后不保证可离线重建，
网络也失败时只保留已解析位置，不补造源码。

原生 `function_graph` 记录没有调用点（`函数+偏移/长度`）时，`--func-links` 解析出的
函数入口位置也可用于 Text 的源码展开，以及 Timeline 的源码详情。源码仍需来自本地
源码树或显式指定、版本匹配的来源；详情标记为 `kernel function entry` / `Kernel function source`，
不把入口冒充调用行，不补造 caller 或内联帧。原生记录已有的调用点源码及部分解析结果
保持优先；返回行不重复增加入口展开按钮。没有可用源码片段时不新增展开按钮，已有路径
链接仍按原规则保留。`--no-text-view` 默认仍不带源码，需要时显式加 `--keep-source`。

顶栏只显示原始行数、已录制调用数和适用的地址空间，不再把解析候选称作 `expandable`、
把不同的调用点选择器称作 `kernel funcs`。信息面板的 `Call-site rows` 表示带录制调用点
选择器的行数，不是源码片段数，也不是唯一函数数；没有调用点的函数仍可能有入口源码。

`--source-url` 只编码替换进去的 `{path}` 与 `{rev}`，保留模板本身的查询参数和已有编码；
路径中的 `/` 保持目录分隔含义，版本值按单个 URL 组成部分编码。文件名里的 `#`、`?` 或 `%`
不会截断下载地址或与其他文件共用错误的缓存。

使用这两种来源时，工具会检查源码版本是否和 vmlinux 一致，结果显示在命令行输出和报告的 ⓘ 信息面板里，例如 `90% match the function names`。检查方法：内联链里外层帧的那一行应当调用了内层函数，所以内层函数名应该出现在那一行。版本正确时实测匹配率是 86% 到 94%，错误时是 26% 到 59%。低于 75% 时会警告"probably a different version than the vmlinux"，这时源码行号可能对不上。

**报告内容**

| 参数 | 含义 |
|---|---|
| `--enable-fold` | 文本视图支持折叠调用块 |
| `--filter` | 文本视图显示统一过滤器 |
| `--timeline` | 生成 Timeline 标签页 |
| `--compare BASE` | 生成 Compare 标签页，和 BASE 这份 trace 比较 |
| `--no-text-view` | 不生成逐行的文本视图；未加 `--keep-source` 时也不解析地址，只生成 Timeline/Compare。用于很大的 trace |
| `--keep-source` | 配合 `--timeline --no-text-view`，保留调用点源码及内联帧，不生成逐行 Text DOM；需要匹配的调试/源码信息，并承担正常地址解析开销 |
| `--btf FILE...` / `--no-btf` | 指定 BTF 来源（例如从目标机复制的 `/sys/kernel/btf/vmlinux`）/ 不使用 BTF |
| `--overhead CHILD[,SELF]` | 跟踪开销估计值（纳秒）。默认从 `fgcapture.sh --calibrate` 写入的文件头读取 |
| `--export FILE.json\|FILE.csv` | 另外导出分析结果（见第 9 节） |
| `--output FILE` | 输出的 HTML 文件，默认 `ftrace_viz.html` |
| `--report-mode single\|sidecar\|auto` | 默认离线文件，或专用报告目录；目录模式需 Timeline，sidecar 在首次使用时准备完整 Text |
| `--sidecar-threshold BYTES` | auto 必填：完整未压缩 UTF-8 HTML 严格超过字节阈值才 sidecar，否则保留离线 index.html；无默认值 |

**预过滤**：在转换前执行，保留完整的调用树，不会从中间截断。

| 参数 | 含义 |
|---|---|
| `--pid 1,2` | 只保留这些任务 |
| `--comm RE[,RE]` | 只保留进程名匹配这些正则的任务 |
| `--cpu 0,1` | 只保留这些 CPU |
| `--time-range START:END` | 只保留在这个时间窗口内开始的调用（连同它们的子调用）。可以写绝对秒数，如 `2003249.69:2003249.70`；也可以写相对第一个时间戳的偏移并带单位，如 `+2ms:+5ms`；两端都可以省略 |
| `--graph RE[,RE]` | 只保留这些函数的调用树 |
| `--notrace RE[,RE]` | 去掉这些函数的调用树 |

### 4.3 输入方式

```bash
python3 funcgraph.py ftrace.txt                  # 普通文件
python3 funcgraph.py ftrace.txt.gz               # 自动解压 .gz / .xz / .bz2
ssh target cat /sys/kernel/tracing/trace | python3 funcgraph.py -   # 从 stdin 读取
python3 funcgraph.py cpu0.txt cpu1.txt cpu2.txt  # 多个文件按时间戳合并
```

多个文件都有 `funcgraph-abstime` 时间戳时按时间合并；只要有一个文件没有时间戳，就按给出的顺序直接拼接，命令行会提示。

### 4.4 配置文件和预设

把每次都一样的参数写进 INI 文件，工具会按 `--config` 指定的文件、`./funcgraph.ini`、`~/.config/funcgraph/config.ini` 的顺序查找：

```ini
[default]
fast = true
filter = true
enable-fold = true

[preset pi4]
vmlinux = /vol_1t/raspi/linux/vmlinux
kernel-src = /vol_1t/raspi/linux
source-browser = github
source-browser-rev = v6.18
cross-compile = aarch64-linux-gnu-
timeline = true

[preset vm72]
vmlinux = /vol_1t/Qemu/trim_retval/x86_64/vmlinux
kernel-src = /vol_1t/Qemu/trim_retval
source-rev = HEAD
source-browser = github
source-browser-rev = v7.2
timeline = true
```

```bash
python3 funcgraph.py --preset pi4 --output r.html ftrace.txt
```

规则：
- `[default]` 段总是生效，`--preset NAME` 再叠加 `[preset NAME]` 段，命令行参数优先级最高。
- 键名就是长参数名去掉 `--`。开关类参数写 `true` 或 `false`；多值参数用空格分隔，例如 `module-dirs = a b`。
- `cross-compile` 和 `llvm` 会设置对应的环境变量（环境里已经设置了的话不覆盖）。
- 写错的键名会直接报错。`--no-config` 忽略所有配置文件。

## 5. 文本视图

### 5.1 页面布局

![text_view](img/text_view.png)

*文本视图（sample.html，过滤 `graph:udp_sendmsg` 并展开第一行）。1 页头，2 标签页，3 工具栏，4 过滤框（5.7 节），5 一行 trace（5.2 节），6 展开的源码块，按内联链排列（5.5 节）。*

- **页头**：trace 总行数、可展开行数、解析到的内核函数数；启用 Timeline 时另有 `N recorded calls`，从 Timeline 标签上移到这里。它表示报告内已记录调用的总次数（不是唯一函数数，也不是 trace 行数；一次调用可有入口/出口两行），不含合成的 inline/untraced 帧，也不随页面过滤改变。用于了解报告规模、比较采集量，不是待处理数量；悬停可查看口径，过滤命中数仍在各视图单独显示。过滤后会显示 `Filtered: N`。右侧依次是 **Theme**（切换深色/浅色）、**?**（快捷键说明）和 **ⓘ**（信息面板：运行环境、处理耗时、源码来源及版本一致性检查、生成参数）。
- **标签页**：Text / Timeline / Compare。
- 页头、标签页和工具栏保持在窗口宽度内，不会被超长的 trace 行撑宽；窄屏时统计信息另起一行，Theme、?、ⓘ 仍可直接点击。trace 正文独立左右滚动，保留原始排版与完整参数/源码。可用触屏横滑、触控板/鼠标横向滚动，或 `h` / `l`（也支持 `H` / `L`）；在输入框内仍正常输入文字。纵向滚动仍属于整页，键盘上下跳转、行号锚点及手动切换视图保留横向阅读位置。从 Timeline 直接跳到窄屏 Text 时，若目标行的函数名在屏外，正文会横向移动以露出函数名。旧 HTML 需重新生成。
- **顶部工具栏**（滚动时保持在顶部）：

窄窗口下，热力图图例按「色块 + 阈值」成组换行；筛选输入框可缩小但保留完整值，Apply、Clear 和帮助按钮仍留在窗口内。

| 按钮 | 作用 |
|---|---|
| Filter | 显示或隐藏过滤框 |
| Top | 回到页面顶部 |
| Expand All / Collapse All | 展开或收起未被筛选或折叠隐藏的全部源码块；窗口化 Text 随滚动按需加载源码 |
| Copy | 复制当前未隐藏的 trace 行为纯文本，不含行号和展开的源码；尊重筛选、调用折叠及 Events 开关 |
| Heatmap | 打开或关闭耗时热力着色，右侧显示图例 |
| Order: time / by task | 行的顺序：按时间（原样，所有 CPU 的行交错）或按任务分组，见 5.6 节 |
| Source: chain / flat | 源码块的排列方式，见 5.5 节 |

Copy 的「可见」指没有被隐藏的记录，包括滚动区外的行；窗口化 Text 也复制完整可见结果，
不会为复制而加载全部正文。成功后显示实际复制行数，权限或浏览器限制导致失败时显示
`Copy failed`，空结果不会覆盖剪贴板。兼容复制保留焦点、已选文字和滚动位置；连续点击后
按钮仍会恢复为 `Copy`。旧 HTML 需要重新生成。[实现与回归记录](text-copy.md)。

行号本身是指向原始 `#L<n>` 的链接。点击，或 Tab 聚焦后按 Enter，会定位该行并尝试
复制完整链接，不展开源码；双击行号也不会打开源码。Ctrl/Cmd 点击、中键及链接菜单保留
浏览器原生操作，Alt 点击仍是跳到 Timeline。剪贴板权限受限时，URL 定位仍然有效，
可从地址栏或链接菜单复制；兼容复制不打乱选区和焦点，后续行号或 Copy 操作也会阻止
旧请求再次触发兼容复制，避免把新内容覆盖为旧链接（或反过来）。
离线文件链接需要接收方也能访问对应报告；跨机器分享见 [fgview 指南](viewer.cn.md)。
旧 HTML 需要重新生成。[行号链接验证记录](text-anchors.md)。

### 5.2 一行 trace 的各列

以开了全部选项的一行为例：

```
2003237.699097 |   0)  true-130265   |  d.h1. | + 12.500 us   |    link_path_walk(); /* <-path_lookupat+0x84/0x180 ret=-2 */
└─ 时间戳 ────┘   └CPU┘ └─ 任务 ──┘     └flags┘ └─ 耗时 ─────┘   └ 缩进 + 函数 ┘     └─ 调用点 ─────────────┘ └返回值┘
```

| 列 | 来自哪个选项 | 含义 |
|---|---|---|
| 时间戳 | `funcgraph-abstime` | 事件发生时间，单位秒，精确到微秒 |
| CPU | `funcgraph-cpu` | 事件发生的 CPU |
| 任务 | `funcgraph-proc` | `进程名-pid`。`<idle>-0` 是 idle 任务 |
| flags | `latency-format` | 5 个字符，含义见下表 |
| 耗时 | `funcgraph-duration` | 函数耗时。叶子函数在调用行显示，非叶子函数在 `}` 行显示。前面的标记字符表示耗时等级，见下表 |
| 函数 | | 按调用深度缩进。`func() {` 是进入，`func();` 是叶子调用（进入和返回合成一行），`}` 是返回 |
| `/* <-caller+off/len */` | `funcgraph-retaddr` | 调用点：从哪个函数的哪个偏移调用的。`len` 是调用者函数的长度 |
| `ret=` | `funcgraph-retval` | 返回值，见 5.3 节 |

**flags 列**（与 `/sys/kernel/tracing` 文档中 latency-format 的定义一致）：

| 位置 | 字符 | 含义 |
|---|---|---|
| 1 中断 | `d` | 关中断 |
| | `D` | 关中断且关软中断（BH） |
| | `b` | 只关软中断 |
| | `.` | 都没关 |
| 2 需要调度 | `n` | 只有 NEED_RESCHED |
| | `N` | NEED_RESCHED + PREEMPT_RESCHED |
| | `p` | 只有 PREEMPT_RESCHED |
| | `l` | 只有 NEED_RESCHED_LAZY |
| | `L` | NEED_RESCHED_LAZY + PREEMPT_RESCHED |
| | `b` | NEED_RESCHED + NEED_RESCHED_LAZY |
| | `B` | NEED_RESCHED + NEED_RESCHED_LAZY + PREEMPT_RESCHED |
| | `.` | 不需要调度 |
| 3 上下文 | `h` | 硬中断 |
| | `s` | 软中断 |
| | `H` | 软中断中又来了硬中断 |
| | `z` / `Z` | NMI / 硬中断中的 NMI |
| | `.` | 进程上下文 |
| 4 preempt 深度 | `0`–`f` | preempt_count 的低 4 位，`.` 表示 0 |
| 5 migrate-disable 深度 | `0`–`f` | 禁止迁移的嵌套深度，`.` 表示 0 |

注意：第二列的 PREEMPT_RESCHED 是调度请求，不是第四列的关抢占计数。跟踪 hook 可能额外关一级抢占，入口和返回路径分别进行内部校正，不在详情中展示 baseline 数值；不能把所有记录的基线都写死为 1。flags 仍保留原始计数。八种调度组合、Text/raw/uftrace 一致性和测试边界见 [flags 解码说明](latency-flags.md)。

**耗时标记字符**（内核 `trace_find_mark()` 的定义）：

| 标记 | 耗时 | 热力图等级 | 热力图颜色 |
|---|---|---|---|
| （空格） | ≤ 10 us | 1 | 很淡的绿 |
| `+` | > 10 us | 2 | 浅绿 |
| `!` | > 100 us | 3 | 黄 |
| `#` | > 1 ms | 4 | 琥珀 |
| `*` | > 10 ms | 5 | 橙 |
| `@` | > 100 ms | 6 | 红 |
| `$` | > 1 s | 7 | 深红 |

热力图打开后，整行的背景色按这个等级着色。

### 5.3 语法高亮的颜色

| 元素 | 颜色（浅色主题） |
|---|---|
| CPU 编号 | 红色加粗 |
| 时间戳、耗时数字 | 蓝色 |
| 单位 `us` | 紫色加粗 |
| 函数名 | 紫色加粗；开了 `--func-links` 时是可点击的链接 |
| 模块函数名 | 青蓝色加粗 |
| 十六进制值（参数、地址） | 深蓝色 |
| 注释 `/* ... */` | 灰色斜体 |
| 括号、分号等 | 深灰加粗 |
| `ret=` 是已知 errno（如 -2） | **红色带浅红底**，后面附上名字，例如 `ret=-2 /* ENOENT */` |
| `ret=` 其他值 | 灰色加粗 |

新生成的 ftrace Text 会把连续且同样式的 `()[];` 放入同一高亮标签，减少冗余 DOM；
折叠使用的 `{` / `}` 仍独立。颜色、原文、参数、过滤与源码数据不变，无需新参数。
旧报告需重新生成；这是节点精简，不是 DOM 窗口化或内存上限，实测与显示保真见
[Text 标点节点优化](performance-text-symbols.md)。结构化 uftrace Text 不受此更改影响。

返回值的格式和内核版本有关：
- **6.18 等内核**：错误码以负的十进制打印（`ret=-2`），其他值都是十六进制（`ret=0x0`）。void 函数也会打印 `ret=`，内容是寄存器里的残留值，不代表任何意义。
- **带 BTF 感知 retval 的内核**（如 7.2 trim_retval）：void 函数不打印 `ret=`；bool 打印成 `ret=true/false`；有符号整数用十进制，无符号用十进制或十六进制；超过 long 宽度的类型后面带 `(trunc)`；返回 ERR_PTR 的指针打印成负 errno。

窄屏、矮窗口和触屏紧凑布局保留 **Filter**、**Top**、**More** 和 **In Timeline**（报告包含时间轴时）。**Filter** 在 trace 上方打开查询编辑器和字段快捷按钮，不改变 trace 行的位置；关闭后若显示 **Filter · On**，说明筛选仍生效。滚动筛选面板时，字段菜单随按钮移动；按钮完全滚出面板后，菜单关闭，但不会清除主筛选框中的草稿。事件开关、层级线、批量展开/收起、复制、热力图、顺序和源码模式收在 **More** 中。用 Enter 或空格打开 **More** 时，焦点直接进入第一项；按 Esc 返回 **More** 按钮，Tab 离开面板也会将它关闭。点击面板外同样可关闭，不会清除筛选。宽而高的桌面窗口保留内联工具栏及已保存的筛选编辑器显示设置；调整视口时，正在编辑的筛选保留焦点和草稿。

筛选框旁的 **?** 打开语法帮助，焦点移到关闭按钮。小屏上可在筛选面板内滚动阅读，不移动下方的 trace。按 Esc 先关帮助、回到 **?**，再按一次关闭紧凑筛选面板；筛选草稿和已应用的查询都不变。

### 5.4 折叠

桌面端开启 `--enable-fold` 后，每个 `func() {` 的函数名前有一个跟随原始缩进的细线空心箭头（向右表示已折叠，向下表示已展开）。细灰色层级线按完整行高连接，出口以小圆角收尾，并与箭头保持同一轴线。祖先线、箭头下方连接线和源码链边线共用主题对应的中性灰，悬停时稍加强调。

手机上，同一折叠按钮移到行号左侧的触控列，宽 44 CSS px、高一行，相邻按钮不会重叠。不必先横滑到深层调用的函数名，就能折叠它。触控列随 trace 横向滚动；向右阅读时仍可点按入口的 `{`。缩进、层级线配色、行高和复制出的 trace 原文不变。没有可折叠调用的报告不预留触控列。

新生成的 Text 报告每 512 条完整记录分成一个静态绘制块，减少大型页面悬停/聚焦时的浏览器重绘开销；每行和紧随的源码面板保持在同一块中，任务分组标题留在块外以保留粘性定位。支持 `overflow-clip-margin` 的浏览器启用绘制隔离，并留出 6px 避免裁掉边界折叠按钮和焦点轮廓；同时给块提供合成提示，降低大型 DOM 的鼠标命中测试成本，不给每行单独建层，也不移动文字。是否实际合成及保留多少层由浏览器决定；其他浏览器保留原始绘制方式。跨块原生拖选、滚动尺寸和源码展开保持不变。全部 trace 行、源码与 Timeline 数据仍在同一 HTML 中；这不是按需加载、虚拟列表或 sidecar，内存占用仍随报告增长。旧报告需要重新生成。

祖先线、箭头下方的连接线、出口拐角和悬停强调统一在一个视口画布中绘制，采用同一设备像素网格和线宽，避免分数 `ch` 的重复渐变将不同深度的线模糊成不同粗细。线宽约为 1 CSS px，取最接近的整数设备像素（DPR 1/1.25 为 1 像素，1.5/2 为 2 像素）；强调只换颜色，不加粗。缩进间距仍精确跟随原始文字，不能通过取整层级间距来换取线宽一致，否则深层会逐渐错位。只定位可见绘制块及其中的可见行，不为每层增加 DOM，也不再缓存整份报告的行引用来绘线。

- 点击空心箭头折叠或展开这个调用块；按住 Shift 点击会递归折叠或展开所有子块。
- 入口的 `{` 也可以折叠，但不会触发源码展开；参数很长、括号移到屏幕外时，函数名前的箭头仍可使用。箭头获焦后可用原生 Enter/Space 激活；点击带源码行的其他位置仍打开源码块。
- **Tree guides: on/off** 在桌面端直接显示，在手机端位于 **More** 中。它只控制层级线，不隐藏折叠控件。设置按报告保存，在解析 trace 行之前恢复；关闭前后列位置和行高不变。以前生成的 HTML 需要重新生成，才会包含新开关。
- 鼠标悬停箭头、左括号或收尾拐角时，轻微强调该调用在可见后代中的同一列层级线及入口/出口标记；键盘聚焦箭头也有同样反馈，其他列不变亮。层级线依据原始缩进和已配对的调用，不代表推断出的完整调用栈；任务交错、过滤行和展开的源码块可能打断线条。任务交错影响阅读时可切换 **Order: task**。
- uftrace 用户态/混合报告统一在函数列预留箭头位置，主干线与折叠控件同轴；调用内已记录的 `callsite` 等事件按当前线程和地址空间归入真实调用，主干线、悬停强调和父调用折叠均覆盖这些事件。未记录入口、丢失记录后的未知区间、其他线程和未验证时钟的跨空间记录不会借用当前调用的层级。线条仍为统一细线，不通过加粗或高饱和配色强调。需重新生成旧 HTML 才能应用修复。
- 折叠父调用时，所有后代调用及其已打开的源码块都会一并隐藏，不影响其他调用树或父调用自己的源码块。重新展开父调用后，只恢复可见调用的源码块，并保留各子调用原来的折叠/展开状态；刷新报告或按任务分组后也遵循相同规则。
- 过滤与折叠共同决定显示：应用或清空过滤不会打开已折叠的祖先，展开调用也不会显示过滤拒绝的行及其源码。**Clear** 只为可见行恢复保存的源码展开状态。摘要始终统计完整已记录子树，不只统计过滤命中的调用。深度、递归和保存状态恢复先统一修改折叠状态，再一次投影行。Sidecar/auto-sidecar 在首次打开 Text 的准备过程中协作生成完整记录和折叠元数据，完成后才挂载行，不再让首次折叠承担建模成本；准备可取消、重试，不挂载部分行，也不为此额外下载过滤索引。内嵌 Text 仍保留惰性同步建模。两种路径仍保留完整 DOM，初始化/布局仍可能阻塞，准备总时间也可能增加，不能保证每种交互都加速。
- 新报告预先索引精确的折叠成员范围：单个子树不再扫描全 trace 查找成员，递归/批量操作只更新实际改变状态的子树并集，同一行只投影一次。范围保留任务交错的空隙，任务/时间排序及过滤不改变原始调用树。该索引有准备和常驻内存成本；导航候选刷新、深度控制和完整 DOM 布局仍有全量工作，不等于已经实现 Text 按需分块、窗口化或内存上限。旧报告需要重新生成。
- 按数字键 `1`–`9`：只显示深度不超过 N 的调用；`0`：展开全部。
- 折叠后显示 `{ … }`，紧接简短摘要，再显示调用点尾注：全部已记录后代调用次数（包括叶子调用，不计出口和入口自身）、可获得的实测包含耗时、返回值。普通返回值保持灰色，已知 errno 才保留错误配色。次数只统计 trace 中记录到的调用，不代表 CPU 上执行过的全部函数。
- 折叠状态保存在浏览器的 localStorage 中，按报告区分。

已分类的错误会在摘要中附上名称，例如 `ret=-11 (EAGAIN)`；原始返回标量不会被替换，
指针位模式也仍然保留。名称只来自该行已有的 errno 元数据，不根据负号或注释猜测，
用户态负值仍保持普通配色。名称表在报告内置，无需启用 Filter 或加载 Timeline、源码；
旧报告需重新生成才能获得名称。

折叠相关的行背景色：

| 颜色 | 含义 |
|---|---|
| 很淡的绿 | 调用块的入口行 `func() {` |
| 很淡的蓝 | 调用块内部的行 |
| 很淡的红 | 调用块的出口行 `}` |
| 很淡的中性灰 | 已折叠的入口行 |
| 低对比度灰色细线及拐角 | 缩进层级和配对调用的边界，可关闭 |

![Text 层级线、局部悬停反馈和折叠摘要](img/text_folding.png)

### 5.5 源码块

带调用点的行可以展开，点击行或按 Enter 都可以。展开后显示调用点对应的源码：前后各 5 行，当前行高亮，标成 `>行号<`。

调用点落在内联代码里时，faddr2line 会给出一条内联链。**Source** 按钮在两种排列之间切换：

- **chain**（默认）：仅按解析器明确给出的 `(inlined by)` 标记，从外到内排列。标 `function` 的是 DWARF 中包含该调用点的函数，不代表其入口一定被采集；下面依次是各层 `inline` 函数，每层缩进一级、可以折叠，并注明"→ inlines X here"。只有最内层（"← the traced call happens here"，真正发起这次调用的那一行）默认展开。每层右边的 ↗ 是在线源码链接。多条独立候选位置不会被拼成内联链，原有位置、源码及链接均保留。
- **flat**：和 faddr2line 的原始输出一样，最内层在前，全部展开。

Text 工具栏与 Timeline 调用点面板的 Source 按钮保持同步。在支持弱引用的浏览器中，切换只重排已填充的源码面板，不扫描整份 trace 的空占位块，也不会提前解析尚未使用的源码池。未打开的块首次展开时直接使用当前模式；被替换的详情面板不会被登记表强引用保留。旧浏览器仍可切换模式，但使用兼容扫描路径。这不改变源码内容。sidecar 展开时只请求对应的校验源码块，收起的 Timeline 源码面板等到打开才读取；等待显示 **Loading source…**，失败提供 **Retry**。收起、替换/关闭详情或切换视图会取消当前面板的请求，不影响同块其他消费者；返回视图时重启仍展开的未完成面板，成功块复用缓存。单文件报告仍同步读取内嵌源码。

### 5.6 按任务分组

ftrace 按时间输出所有 CPU 的事件。同时运行的任务越多、切换越频繁，同一个任务的调用就越零散：实测相邻两行属于不同 CPU 的比例在 25% 到 58% 之间。

点 **Order** 切换成"by task"后：
- 每个任务的行连在一起，保持原有顺序。行数多的任务排在前面，idle 任务排在最后。
- 每组上方有一个固定在顶部的标题：`任务名 pid · 行数 · 运行过的 CPU`。
- 每次上下文切换后插入一行灰色斜体的摘要，例如 `⇣ switched out on CPU 0 → idle-0; resumes at line 19703 after 7.640 ms (1 lines of other tasks in between)`，含义是：在 CPU 0 上被切走，换上了谁，多久之后在第几行恢复，中间插了多少行其他任务。切换标记之间的分隔线和空行会被隐藏。
- 折叠、过滤、热力图和源码展开在分组模式下都照常可用。切回"time"后按行号恢复原顺序。

新报告按完整记录模型准备并复用时间/任务排列、标题和切换摘要，不再反复读取每行 DOM
来判断任务归属。分组标题的行数仍是完整记录口径，不是当前过滤后的命中数；折叠、过滤
不会改写这份排列。sidecar 恢复已保存的任务顺序时，在挂载前分阶段准备。
这不是 DOM 窗口化，重排和布局仍可能阻塞；实测与边界见[Text 重排优化](performance-text-order.md)。

### 5.7 统一过滤器

在过滤框中输入 `字段:值`，可以用 `AND`、`OR`、`NOT` 和括号组合，按 Enter 或 Apply 生效。也可以点下面的字段按钮，从下拉列表里选。

优先级是 `NOT` 高于 `AND`、`AND` 高于 `OR`；相邻条件之间省略运算符等同于 `AND`，
可以与显式 `AND` / `&&` 混用，不会忽略后续条件。`!` / `||` 分别等同于 `NOT` / `OR`。
例如 `cpu:="1" pid:="7" AND comm:="worker"` 必须同时满足三个条件。

字段弹窗打开后，焦点进入首个复选框或输入框，可直接用 Space、Tab 和 Enter 操作。
**Add / OK** 追加条件并应用；**Cancel / Escape** 放弃尚未应用的选择，回到原字段按钮，
不清空已有过滤。再次点击同一字段也可关闭。手机上第一次 Escape 只关字段弹窗，
第二次才关闭 Filter 面板。切换视图、收起 Filter 或点击外部时不会残留弹窗或抢回焦点。
窄屏触控版使用至少 44px 的选项行与操作按钮，输入框字号为 16px；桌面尺寸不变。
420px 及以下的触控布局让查询输入框独占一行，操作按钮排在下一行。
大体量单文件报告从输入框按 Enter 或点击 Apply / Clear 时，会先显示处理提示，再更新结果；
确认输入法候选词的 Enter 不会误提交。
旧 HTML 需重新生成；详见[字段筛选交互与验证](filter-field-interaction.md)。

已应用条件的标签保留完整文本，长条件自动换行；桌面标签区限高并可滚动，窄屏沿用
Filter 面板滚动，不撑宽整页或遮满正文。标签的 **×** 与 **AND / OR** 都可用 Tab
聚焦、Enter / Space 激活；后者切换全部顶层条件的连接方式，括号内分组不变。
删除后焦点移至下一个删除按钮，末尾则移至前一个；全部删除后回到输入框，保留
`sort:` 排序设置。触控按钮至少 44px，配色沿用原样。详见[Text 功能验收](text-validation.md)。

**列表勾选是精确匹配，手写表达式仍支持正则。** 例如选择 CPU `1` 生成
`cpu:="1"`，不会再匹配 CPU `10`；选择 flags 的 `.` 不会匹配 `d`。
`字段:="…"` 支持 `cpu/pid/comm/ret/irqs/resched/hirq/preempt` 与 `func`，
区分大小写，双引号内使用 JSON 字符串转义。带逗号、括号、引号、空格或 `@` 的
任务名按原值保留。多选生成 OR 条件；**ret → all** 仍生成 `ret:all`。
已有的 `cpu:1`、`comm:bash` 等手写正则及数值比较语义不变。

共享 Text / Timeline 的表达式会复用各条件的正则编译结果，包括非法表达式的原有
回退，不再逐行重复编译或抛异常；完整匹配集合、字面选项和数值比较不变。单次合法
正则匹配仍可能阻塞页面；旧 HTML 需重新生成。见[完整索引实测与边界](performance-filter-matchers.md)。

uftrace 的混合/单地址空间报告中，`ret` 使用与 Timeline 一致的已知内核 errno 分类，
需匹配的 BTF；用户态负值不会被当作内核错误。折叠摘要仍保留已记录的标量返回值
（含 `0`、`false`）；未解码的返回字节和 `void` 不伪造标量。详见[uftrace 用法](uftrace.cn.md)。

| 字段 | 匹配 | 示例 |
|---|---|---|
| `cpu` | CPU 编号（正则） | `cpu:0`、`cpu:0\|1` |
| `pid` | 进程 pid（正则） | `pid:1234` |
| `comm` | 进程名（正则） | `comm:bash` |
| `func` | 本行的函数名（正则），只匹配这一行 | `func:mutex` |
| `func:="…"` | 完整原始函数名的字面匹配，区分大小写；双引号内使用 JSON 字符串转义 | `func:="inode_has_perm.isra.0"` |
| `graph` | 匹配函数的**整棵调用树**（类似 `set_graph_function`） | `graph:vfs_read` |
| `notrace` | 隐藏匹配函数的整棵调用树（类似 `set_graph_notrace`） | `notrace:__schedule` |
| `ret` | 返回值的数字（正则）；`ret:all` 匹配所有已知的错误码 | `ret:-22`、`ret:-2$`、`ret:all` |
| `result` | `result:failure` 匹配已分类的内核错误和用户态 API 失败提示；不把其余结果宣称为成功 | `space:user AND result:failure` |
| `params` | 参数文本（正则） | `params:folio` |
| `duration` | 耗时（us），支持 `>` `<` `>=` `<=` | `duration:>10` |
| `irqs` | flags 第 1 位 | `irqs:d` |
| `resched` | flags 第 2 位 | `resched:N` |
| `hirq` | flags 第 3 位 | `hirq:h`、`hirq:s` |
| `preempt` | preempt 深度，支持比较 | `preempt:>1` |
| `sort:desc` / `sort:asc` | 按耗时对可见行排序 | `duration:>0 sort:desc` |

`sort:asc` / `sort:desc` 是展示指令，不是过滤条件：可单独使用，也可附在表达式后；不改变匹配行集合或 Timeline 的时间顺序。在 Timeline 输入单独排序指令会保留到 Text 打开时执行，不提前下载过滤索引或 Text。排序保留 trace 行与相邻源码块，不覆盖已有 **Order** 任务/时间偏好；清空过滤或移除排序指令后恢复该偏好，也可用 **Order** 手动切换。过滤匹配使用完整原始记录模型，而非当前显示的行或折叠摘要；延后加载的 Text 在挂载前准备，内嵌 Text 则在首次过滤/折叠使用时惰性准备。后续查询复用模型，单独排序不请求过滤索引。完整模型和 DOM 仍占用内存，排序和展示更新仍可能阻塞，不是虚拟列表。

示例：

```
comm:cat AND graph:anon_pipe_read             cat 进程里 anon_pipe_read 的完整调用树
graph:vfs_read AND notrace:security_          vfs_read 调用树，但去掉 security_ 开头的子树
ret:all AND comm:ls                           ls 进程里所有返回错误码的行
irqs:d AND duration:>50                       关中断状态下耗时超过 50 us 的调用
```

过滤结果会同步到时间轴（见 6.6 节）。

### 5.8 键盘与鼠标

顶栏右上角的 **?** 是统一帮助入口，内容随当前视图区分：Text 显示键盘与折叠操作，Timeline 显示缩放、导航、Search/Filter 区别与图例，Compare 显示筛选、排序和导出说明。普通布局不再重复显示 Timeline 工具栏的 **?**；只有最大化隐藏页头时，工具栏才显示帮助按钮。支持按钮原生 Enter/Space、关闭按钮和 Escape；切换视图会关闭 Text/Compare 的共享提示。Timeline 尚在准备时会等待完成，不强制同步初始化；准备取消或切到别的视图后不会再弹出过期帮助。

帮助不再限时自动消失。打开后焦点进入关闭按钮；可按 Escape、再次点击 **?**、
点击外部或切换视图关闭。关闭后回到原入口，点击外部或切换视图时则不抢回焦点。
长帮助滚动时关闭按钮仍可见，帮助内的导航键不再操作背后的 trace。滚轮和触摸滑动到帮助的顶部或底部时，也不会继续带动背后的页面；帮助外部和关闭后的页面仍可正常滚动。
Timeline 帮助尚未准备好时，Escape、Tab、重复点击入口或点击外部可取消该帮助请求，
不会取消图表准备，也不会在稍后抢回焦点。交互与验证见[帮助面板说明](help-interaction.md)。

![tl_help](img/tl_help.png)

| 操作 | 作用 |
|---|---|
| `j` / `k` 或 ↓ / ↑ | 移到下一个/上一个可展开的行 |
| `h` / `l` | 左右滚动 |
| Enter 或点击 `+` / `−` | 立即展开或收起当前行的源码块；窄触屏上的按钮在行号旁，不用横向滚到行尾。远程源码尚未加载时显示加载状态 |
| Space / PageDown / PageUp | 翻页 |
| `gg` / `G`（或 Home / End） | 跳到开头/结尾 |
| `1`–`9` / `0` | 折叠到深度 N / 展开全部 |
| Esc | 取消选中 |
| `?` | 显示快捷键说明 |
| 点击行号 | 复制这一行的锚点链接（`#L行号`），可以分享给别人直接定位 |
| Alt + 点击一行，或在行上按 `Alt+Enter` | 在时间轴中定位这一行对应的调用 |

也可以先点击、点按或用键盘选中 Text 行，再选工具栏上的 **In Timeline · L…**。紧凑工具栏同时显示 Text 模式切换时，360px 或更窄的窗口会把目标行号放在同一个 **In Timeline** 按钮的第二行。过长的行号在视觉上可省略，提示和无障碍名称仍保留完整行号。如果详情已展开并遮住图表，跳转会重新显示图表，不更改保存的分割比例。按 Esc 清除选中时也会清除跳转目标。没有对应切片时，
若定位到前一条已记录调用，界面会明确提示。用键盘激活 **In Timeline · L…** 且准确定位到入口或返回行时，焦点进入图表，可以直接用 Timeline 快捷键；如果仍选中同一个调用，再按 Enter 可返回原行。任一方向直接跳转后，点击标签栏旁的
**Return to Text** 或 **Return to Timeline** 返回（窄屏显示 **← Text** 或 **← Timeline**；有 **Compare** 标签的极窄窗口只显示 **←**，辅助功能仍会读出目标视图）。返回只保留一步，不使用浏览器历史；
手动切换标签页会清除这一步。返回 Text 会保留阅读位置；如果视口宽度变了（例如旋转屏幕），Windowed Text 会在重排后尽量恢复工具栏下的原行及行内偏移。如果来源行仍可见且可聚焦，可以直接从该行用 `j` / `k` 继续阅读。来源行被筛选、被吸顶的任务标题遮住或已离开视口时，焦点回到 Text 标签。
从 Text 跳到仍打开的同一个 Timeline 切片时，会保留已经展开的详情，例如调用栈，不用重新展开。
如果跳到 Timeline 后进入全屏，**← Text** 会移到时间轴顶部工具栏；点击它可直接退出全屏并返回原阅读位置。
单独退出全屏不会清除返回记录，按钮会回到标签栏。触屏上的视图标签和返回按钮至少为 44 × 44 CSS 像素，宽屏和全屏也适用。
返回 Timeline 时，焦点回到仍可见的出发控件（图表、行号按钮或 Actions 按钮），不额外滚动，也不重开菜单。
等待 Timeline 跳到 Text 的行时，也可按 Esc 取消并返回。若打开了 Text 工具面板，Esc 先关闭面板；跳转完成后恢复为清除 Text 选中。
如果跳转前已进入全屏，**Return to Timeline** 会恢复全屏及滚动位置；浏览器拒绝全屏时改用页面内全屏。
出发控件不可见时，普通视图聚焦 Timeline 标签，全屏视图聚焦退出全屏按钮。手动切换标签不会重新进入全屏。
从 Timeline 定位折叠内的调用或返回行时，只展开挡住目标的调用块，不修改已保存的折叠偏好。Windowed Text 仍只加载目标附近的行；加载失败或在加载中返回，不会展开原来的窗口。
如果 Timeline 所指的 Text 行被当前过滤器隐藏、找不到或加载失败，Text 标签栏下会说明原因，并保留返回按钮。跳转不会清除过滤条件，也不会选中或滚动到隐藏行。

点击或 Tab 聚焦行内的折叠三角/花括号后，仍可使用阅读导航和 `1`–`9` / `0`；
`j`/`k`、上下箭头以当前聚焦的调用为起点，而不是之前选中的其他行。
Enter / Space 只激活该折叠按钮，不误触发源码展开或翻页。工具栏按钮、链接、
输入框等仍保留原生按键；输入法组合输入和已被其他控件处理的按键不触发 Text 快捷键。
Ctrl / Cmd / Alt 组合键通常交还浏览器；例外是正文及行内折叠按钮上的 Ctrl/Cmd+A（选择 trace 正文），以及焦点在正文行上时的 `Alt+Enter`（跳转到 Timeline）。
旧 HTML 需要重新生成。

Text 的焦点与滚动分开处理：初始化、恢复选中或其他明确要求不滚动的操作保留原生行焦点，但不会自动跳动页面；键盘导航需要定位时才显式平滑滚动。顶部固定工具栏的实际高度也计入可见范围，窄窗口里换行后的工具栏不会遮住导航选中的行。

`j`/`k` 和方向键按当前 Text 展示顺序导航，首尾循环；从注释或出口行出发，选择该方向最近的可见、可展开源码的调用，不再额外跳过一条。时间/任务顺序与耗时排序保留选中的 trace 行身份，过滤和折叠同步更新导航候选。Home/End 选择首尾可见的可展开行；没有可展开调用时退回可见普通行，没有可见行时不操作。逻辑查找使用完整数字行号索引，行点击、锚点选中和候选刷新不再查询所有已挂载行。源码、焦点与滚动仍需要目标 DOM 节点，完整渲染/布局仍可能阻塞；旧报告需重新生成才能使用这些修复。

新 sidecar 索引为每个可展开行记录准确的源码池 ID，包括有效的 `0`；`null` 明确表示不能展开源码。延迟 Text 从这些完整记录准备导航，不再单独扫描 DOM 的展开能力。已加载索引时直接复用，否则在读取文档外完整行的同时采集同样的元数据，不会仅为导航额外请求过滤索引。旧版 version-1 索引仍可读取，其源码能力是未知而非不存在，因此退回原始行采集。这只是模型解耦，不是视口虚拟化：Text 仍完整加载并挂载所有行，源码展开、焦点和滚动仍需要已挂载元素。

## 6. 时间轴视图

[uftrace 混合报告](uftrace.cn.md)在每个匹配的内核调用顶边画细分界线，线段只覆盖
该调用的实测时段。工具栏图例和调用栈标记解释两态的转换；默认 Context 配色下
用户态有独立配色。单态报告无分界线。Text / Timeline 共用的 Filter 支持
`space:user` 和 `space:kernel`。
可打开[混合示例](../sample_mixed.html)实际体验，操作和重建步骤见 [uftrace 指南](uftrace.cn.md)。
选中 `dispatch_datagram` 可看采集到的函数地址、参数和返回值。Text 将这些字段放在对应的入口、
退出行；无法解码的 payload 保留为原始字节，不猜测其含义。
跟踪真实工具和依赖库的编译与操作步骤见 [pigz + zlib 压缩实战](pigz.cn.md)。
采到 `sched_process_exec` 或 `sched_process_exit` 时，**Exec / exit** 显示实测生命周期事件，
可跳到 Text；**Markers** 切换轨道刻度。缺失事件不会由 `main` 或最后一帧推算。
每页最多显示 100 条，翻页不跳回标题。到达首尾页时，键盘焦点移到仍可用的翻页按钮。
共享过滤和 Overhead 不会改变实测事件或页码；CSV 仍导出全部事件。

### 6.1 布局

![tl_layout](img/tl_layout.png)

*时间轴（sample.html，选中 `__x64_sys_sendto`），编号对应下面的列表。*

从上到下依次是：

1. **主工具栏**：函数 Search 与匹配导航、缩放 / **Fit trace**（显示整份 trace）、紧随其后的 **Inline: hidden / shown**（内联帧，快捷键 `I`）、**Notes**、**Full screen**（全屏，快捷键 `M`）。空间不足时，**Inline** 用勾号表示已开启，开关不改变按钮宽度；没有内联信息时隐藏该按钮。手机上全屏按钮与 Search 并排，其余按钮在下方换行；低矮窄横屏把缩放和 Fit trace 放进 **Tools**。
2. **视图与分析工具**：Color、Overlay、错误导航、Tracks（展开或收起轨道）、Tasks（7.7 节）、Go to…（6.10 节）、Overhead、Errors、**Critical sections**（临界区）、**Scheduling latency**（调度延迟），以及与 Text 共用的 **Filter**（6.6 节）。桌面和手机均把这些工具收进 **Tools ▾** 分组下拉菜单，不再把按钮平铺在画布上方。打开菜单不挤压画布；点击空白处或按 Escape 关闭，Tab 可导航其中的控件。导航、显示和分析按钮分别分组。帮助统一使用页头 **?**，全屏时在工具栏显示替代入口。
3. **提示条**：说明这份 trace 缺少哪些信息、有什么限制，例如"No timestamps…""Arguments are not printed…"。蓝色是提示，黄色是需要注意的问题。
4. **概览条**：整份 trace 的缩略图。蓝色柱子表示顶层调用/KVM 区间的相对覆盖密度，可能包含等待，**不是 CPU 利用率**；过滤和折叠轨道不会改变这份全局概览。红色竖线是错误源头（高的表示传到了用户态，矮的橙色表示被调用者处理掉了），蓝框是当前看到的范围。点击或拖动可以跳转，在上面滚动滚轮可以缩放。轨道宽度不变时，切换主题、调整详情高度和返回 Timeline 会复用密度计算，标尺及叠加标记仍正常重绘；见[概览性能说明](performance-timeline-overview.md)。
5. **时间刻度**：右侧显示当前范围的跨度（`span`）和起始的绝对时间（`start`）。框选范围后会显示 `selected`。光标位置的时间显示在轨道底部，并在靠近右缘时移到光标左侧，不遮挡标尺。
6. **CPU 轨道**（只在有时间戳时显示）和**任务轨道**。时间从 trace 中最早的事件算起（可能是第一个调用之前的调度事件），所以第一个调用不一定在 0。初始视野聚焦全部调用及已记录的 exec / exit 里程碑，避免较长调度上下文挤压短业务；没有调用和里程碑时显示完整范围。概览条和 **Fit trace** / `0` / `Home` 始终覆盖全部调用、运行、等待、唤醒和临界区/调度延迟窗口边界。**Tools → Navigate → Fit calls** 仅定位全部已记录调用，不受共享过滤影响，也不改变选择或分析；没有调用时禁用。开放等待只按报告边界补齐几何宽度，不代表观察到了恢复。
7. **底部面板**：点击切片或打开分析面板时出现，拖动上方的横条可以调整高度（6.5 节）。

窄屏或矮窗口中，工具栏按钮会自动换行；工具栏和提示条各自可以上下滚动，不会把画布和详情面板挤出屏幕。窄屏的切片详情改为单列。可点击 **Notes** 收起提示条，或使用 **Full screen / M** 获取更多画布空间；调整后的面板高度偏好仍会保留。
纵向分割条的最大高度不受提示条当前高度影响。把焦点放在分割条上按 `End`，详情会一次到达上限；提示条仍可滚动阅读。

![tl_compact](img/tl_compact.png)

*390 × 844 窗口中的时间轴：工具栏、提示条和详情独立滚动，画布仍在可视区域内。*

**时间模式**取决于 trace 里有哪些列，在时间刻度右侧注明：

| 模式 | 条件 | 横轴含义 |
|---|---|---|
| abs | 有 `funcgraph-abstime` | 真实时间，空隙也是真实的 |
| rel | 有相对时间戳 | 同上 |
| compressed | 只有耗时 | 每个任务内的调用按耗时首尾相接，看不到空隙，标为"compressed time" |
| count | 都没有 | 每个叶子调用算一个单位，只表示调用顺序 |

### 6.2 轨道

**任务轨道**：每个任务一条，任务越繁忙越靠上，idle 任务排在最后并默认收起。

- 标题：`进程名 pid`，后面是运行过的 CPU、调用次数、错误数。过滤时还有匹配数（`N matched`）；任务改过名字时显示 `was: 旧名字`（例如 exec 前叫 bash）。没有 `funcgraph-proc` 时标题是 `CPU N (no funcgraph-proc)`。
- 点击标题可以收起或展开这条轨道。收起后只剩一行很窄的条，显示最外层的调用。
- 轨道内横轴是时间，纵轴是调用深度，最外层在最上面。**切片的宽度就是函数的实测耗时。**

**CPU 轨道**（顶部的 `CPUs`）：每个 CPU 一行，显示这个 CPU 上依次运行了哪个任务。

- 每段的颜色按任务名取色（同一任务颜色相同），宽度足够时标上 `任务名 pid`。
- 段底部的细条表示中断占用：**橙色**是硬中断，**绿色**是软中断，**紫色**是 NMI。
- 悬停区分有 `sched_switch` 支持的运行段与仅由 CPU 标记形成的观察跨度；后者不能证明持续运行，也不表示任务或 main 的生命周期边界。softirq、hardirq 和 NMI 按各自记录范围与该段求交后分别累计，嵌套时可能重叠，不能直接相加当作 CPU 利用率。点击跳到对应任务，并选中该时刻最内层的真实调用（支持从非零深度开始采集）。没有重叠调用时清除旧切片详情，打开单任务范围的 Tasks，保留当前时间视野。仅有调度记录的轨道按需显示头部，不伪造切片。

在同一 CPU 时间段内移动鼠标会复用最近一次中断统计；首次悬停、更换时间段及 CPU 轨道重绘会按时间索引定位相关中断，避免在窄窗口中扫描整份历史。嵌套中断、原始叠放顺序和悬窗内容保持不变，全范围仍处理完整数据。见 [CPU 悬窗复用](performance-cpu-hover.md)与[中断区间索引说明](performance-cpu-intervals.md)。

画布内的切片标签和详情标题会隐藏已识别的编译器末尾后缀，例如 `inode_has_perm.isra.0`
显示为 `inode_has_perm`，支持 GCC 的 `.constprop.N`、`.part.N`、`.cold` 等、
LLVM 的 `.llvm.<十六进制摘要>`，以及已解码的已知 `[clone ...]` 标注。
未知后缀、符号中间的点号和 `.plt`/`.ifunc` 不会被当作优化后缀删除。
**仅简化展示名称**：普通调用、内联/未跟踪帧、函数分布标题、悬窗、CALL STACK 和详情调用点
使用相同规则。标题或符号的原生悬停提示保留完整符号；调用点的偏移、长度、模块名和
`offset unavailable` 状态不变。CSV、原始记录、正则搜索、精确过滤、源码解析、参数类型、
函数配色和统计仍使用原始身份，同名显示不代表克隆函数合并。
偏移仍相对原始克隆符号；手动解析地址时请使用完整名称，而不是展示简名。
旧 HTML 需重新生成才能使用。验证范围见[符号展示一致性](symbol-display-validation.md)。

### 6.3 配色模式（Color）

在 **Timeline → Tools → Color** 中切换，不改变切片位置、宽度、选择或筛选。

| 模式 | 颜色表示什么 |
|---|---|
| **Context**（默认） | 执行上下文。**蓝色**：进程上下文；**绿色**：软中断；**橙色**：硬中断；**紫色**：NMI。同一上下文中不同函数的色相和亮度有轻微差别，方便区分相邻的切片 |
| **Function** | 按函数名取色，同名函数颜色相同，用来找同一个函数在各处的调用 |
| **Total time** | 总耗时，包含子调用及记录到的等待。对数刻度，**蓝色 → 红色**表示由短到长，用来找耗时较长的整段调用 |
| **Self time** | 自身耗时（总耗时减去直接子调用耗时，最低为零）。与 Total time 相同的蓝到红色阶，用来区分父函数自身与子调用的耗时 |
| **CPU** | 调用运行在哪个 CPU 上，每个 CPU 一种颜色。未知时为灰色。用来观察迁移 |
| **Module** | 所属的内核模块，每个模块一种颜色；内核本体的函数是浅灰色。trace 里没有模块函数时不显示这个选项 |

两种耗时模式的色阶位于 Tools 菜单内，范围从零到**整份报告中全部真实调用的最大值**，各自计算，使用 20 档 `log1p` 刻度。缩放、搜索、筛选不会重新缩放色阶，同一调用的颜色因此可比较。比如 A 总耗时 10 ms、直接子调用 B 耗时 9 ms，Total time 按 A 的 10 ms 取色，Self time 按剩余的 1 ms 取色。**两者都不是 CPU 执行时间**，Self time 仍可能包含未跟踪的工作和等待。

切换 **Overhead** 后，配色及菜单色阶同步采用修正后的估算耗时；切片几何宽度仍保持记录值。全零耗时显示蓝色，不生成无效色阶；无耗时的调用顺序模式或没有调用的报告隐藏这两个选项。内联/补齐的合成帧保持中性色，不冒充真实测量。**Errors** 叠加层优先于耗时配色，如需纯耗时对比可先关闭它。混合模式的 User/Kernel 颜色图例仅在 Context 模式显示，跨态边界不变。实现与验证边界见[耗时配色说明](timeline-colors.md)。

没有 `latency-format` 时，Context 模式下的上下文是根据中断入口函数名（如 `gic_handle_irq`、`__sysvec_*`、`handle_softirqs`）推断出来的。这些切片的悬停提示里会标注 `(inferred)`。

### 6.4 叠加层（Overlay）和标记

每个叠加层都可以单独开关。trace 里缺少相应数据时，对应的按钮会隐藏。

| 叠加层 | 显示 | 含义 |
|---|---|---|
| **Errors** | **深红实心**切片 | 错误源头，且错误一直返回到了用户态（调用链上有 `*_sys_*`） |
| | **橙色实心**切片 | 错误源头，但被某个调用者处理掉了 |
| | **橙色实心**用户态切片 | 按明确 API 符号约定识别的失败提示，不代表已经确认 errno 或处理结果 |
| | **浅红底 + 红边框** | 错误传播：返回了和子调用相同的错误码 |
| | **浅橙底 + 橙边框** | 被处理掉的错误的传播帧 |
| | 小**三角**（红/橙） | 错误源头太窄、放不下标签时，在它上方画一个三角 |
| | 切片标签 `func = ENOENT` | 错误源头会在函数名后附上 errno 名字 |
| **IRQs off** | 切片上的**斜纹** | 这次调用开始时中断是关闭的 |
| | 轨道标题底部的**深灰色细线** | 关中断的时间段（真实的起止） |
| **Resched delay** | 切片右上角的**琥珀色三角** | 这次调用开始时已经设置了 need-resched，也就是该调度了但还没调度 |
| | 轨道标题底部的**琥珀色横条** | need-resched 窗口：从设置到真正发生调度的这段时间，即调度延迟 |
| **Off-CPU** | 灰色斜纹段，标注 `off-CPU 7.640 ms · do_wait [S]` | 任务不在 CPU 上的时间，画在当时打开的那一帧的下一层。标注依次是：时长、在哪个函数里等待、换出时的状态（`S` 可中断睡眠、`D` 不可中断、`R` 仍可运行） |
| | 同样的段带**琥珀色底** | 被抢占（任务本来还能继续运行） |
| **Wakeups** | **青色箭头**从唤醒请求指向目标任务恢复运行的位置；另有可运行标记 | 请求来源取自 `sched_waking`，可运行标记取自匹配的 `sched_wakeup` |
| | 只有一个小三角 | 唤醒挤在一起时只画终点。悬停或选中某个任务、悬停某段 off-CPU 时，会画出相关的完整箭头；时间标尺在空间足够时显示“N of M wakeups bunched”，不遮挡轨道标题 |
| **Preempt depth**（默认关闭） | 切片底部的灰色条，越深表示 preempt 深度越大 | |
| **Markers** | 切片右边缘的**点线** | 只看到了进入，没看到返回（采集窗口在这里结束，或者事件丢失） |
| | 切片左边缘的**点线** | 只看到了返回，没看到进入（调用在采集开始之前就已经开始） |
| | 切片左上角的**紫色小方块** | 调用点所在的函数与记录中的父切片不同；可能是尾调用、内联或未跟踪代码，原因尚未确定，不等于漏采了一层函数 |
| | 切片左上角的**灰色小箭头** | `--tail-calls` 在提供的二进制中找到通向该函数的直接尾跳转；是静态证据，不是本次执行的分支记录 |
| | 切片底部的**红色下划线** | 在原子上下文中调用了可能睡眠的函数（见 7.4 节） |

缩放后，Wakeups 仍会显示穿过当前时间窗口的箭头，即使唤醒时刻在左侧屏外。等待链和导出继续使用完整记录。

![tl_errors](img/tl_errors.png)

*错误路径（第二次 `recvfrom`）：`udp_recvmsg` 是源头（实心红，标签 `= EAGAIN`），往外各帧是浅红底加红边框的传播帧；悬停提示给出 errno 和去向。*

![tl_irqoff](img/tl_irqoff.png)

*关中断：`do_softirq`、`__do_softirq` 带斜纹（进入时中断关闭）；轨道标题下的深灰色细线是关中断的时间段；软中断里的调用是绿色。*

![tl_offcpu](img/tl_offcpu.png)

*Off-CPU 和唤醒（tests/data/pi4_sched.txt）：淡灰斜纹段是任务不在 CPU 上的时间，青色箭头从唤醒者指向被唤醒的任务；悬停 off-CPU 段显示状态和唤醒者。*

![tl_untraced](img/tl_untraced.png)

*未跟踪帧（tests/data/pi4_nodur.txt）：`_raw_spin_unlock` 和里面的 `unwind_find_stack` 等之间缺了两层，画成虚线框 `untraced frame`；这份夹具没有调用点，所以名字未知。*

容易看错的两点：

- **斜纹只反映进入调用那一刻的状态**。latency 列记录的是每一行打印时的中断状态，切片用的是入口那一行。函数中途关中断或开中断（例如 `spin_lock_irqsave` 之后的那些调用），切片本身看不出来。关中断真实持续了多久，看轨道标题下的深灰色细线，或者 Sections 面板（7.3 节），那里列出每一段的开始、结束和期间运行的代码。
- **两种斜纹**：切片上颜色较深的斜纹是关中断，只覆盖那一个切片；灰色很淡、带 `off-CPU …` 标注、从某一层一直铺到轨道底部的斜纹段，是任务不在 CPU 上的时间，和中断无关。

其他视觉效果：

- **变暗**：被搜索或过滤排除的切片显示为原透明度的 18%。
- **密集块**：多个宽度不足 1.5 CSS 像素的切片从同一像素开始时，该像素用中性灰表示，不借用任何一个切片的颜色。只有一个短切片的像素保留该切片的配色。匹配统计覆盖全部成员：**任意一个帧**同时满足函数搜索与统一过滤器，该像素就保持明亮；未匹配的像素变暗。悬停先显示该像素的**帧数**以及筛选后的匹配数，再显示代表帧；点击选择首个匹配帧（无匹配则选首帧）。这是同任务/深度下的像素分组，不是新运行时调用或实测耗时合计；合成帧只计为帧，不冒充真实被跟踪调用。鼠标实际落在宽调用内时优先选择宽调用。可放大或使用记录树导航逐个检查；起点位于视野左边界的零耗时调用也会显示。
- **选中**：粗的深色边框。**悬停**：细边框。选中后（参照 Perfetto）画布上用两条蓝色竖线标出切片的起点和终点，中间加浅蓝底；时间标尺上用蓝色区间标出同一段时间，并显示它的时长；概览条上也标出它的位置。框选范围时不显示这些标记。
- **内联帧**（Inline 视图下）：柔和中性底色加细虚线框；宽度足够时在函数名前显示小号 `inl`，窄切片优先显示函数名。悬停时底色略加深，选中边框与真实调用一致。见 6.8 节。
- **未跟踪帧**（始终显示）：灰色半透明底加虚线框，标签是 `untraced 函数名`。内核打印的调用深度有时一下跳了两级或更多，例如 arm64 上 `unwind_find_stack` 直接出现在 `__might_sleep` 下两级（中间的 `arch_stack_walk` 没有入口记录），中断入口 `irq_enter_rcu`、`do_interrupt_handler` 也一样（中间是不可跟踪的 `el1_interrupt`）。以前这里会空出一行。现在这些调用归到外层切片下（外层的 self 时间不再包含它们），缺的那一层画成未跟踪帧：名字取自这些调用的返回地址（也就是它们的调用者），缺多层时外面几层显示 `untraced frame`（名字未知）；范围是里面第一个到最后一个调用，真实的起止时间不知道。悬停和详情面板会说明这一点，调用栈里也会列出这些帧（标为 `untraced`）。

![tl_dense](img/tl_dense.png)

*真实调度 trace 中的密集帧：过滤后仍保留内部匹配，悬停说明像素分组，而非让用户误以为只有代表帧存在。*

点击或点按密集像素后，详情也会说明当时的帧数、匹配数及代表帧的选择依据。点 **Zoom into pixel** 可放大整组所在的时间范围，而不是只放大代表帧；所选帧和筛选保持不变。窄窗口或矮分栏还可用 **Actions → Zoom into pixel**，不用先滚动详情。若已达缩放上限，可用 **Find** 或 Text 定位具体调用。

内联/未跟踪帧只要任一真实孩子同时满足搜索与统一过滤器的**交集**，就保持明亮。重复悬停复用当前合成帧的原始范围/覆盖事实，Overhead 不改变这份几何。行匹配前缀与合成匹配结果按搜索/过滤身份缓存，重绘、主题、窗口调整和 Overhead 不会反复扫描全部分组成员；改变任一过滤后首次重绘才准备新的匹配事实，不再仅抽样第一个帧。

#### 可选：尾调用的静态证据

```bash
python3 funcgraph.py --timeline --tail-calls --fast --func-links \
    --vmlinux /path/to/vmlinux --kernel-src /path/to/linux \
    --output report.html trace.txt
```

尾调用可能用 `jmp` / `b` 替代普通调用，保留更外层的返回地址。因此“返回地址所在函数 ≠ 记录中的父函数”不能直接解释成漏采。默认报告只提示原因未确定；加上 `--tail-calls` 后，才会检查提供的二进制是否含有父函数通向子函数入口的直接尾跳转。没有该选项，不读取 ELF 做尾调用分析，也不启动反汇编工具。

未开启分析时，详情标题显示低调的 **caller mismatch**，不会默认判为 `inline` 或尾调用；有直接跳转的静态证据时显示 **tail jump (static)**。内联帧必须有明确的 DWARF 内联链，与尾调用分析开关独立：同一调用点可以包含真实的内联代码，同时其父/子关系仍未确定，或另有静态尾跳转证据。

![tl_tail](img/tl_tail.png)

*示例中的 `__x64_sys_read → ksys_read`：调用栈右侧有低调的 `⇢ tail jump` 标记，详情单独列出跳转指令及可点击源码位置，不把静态位置替换成原始调用点。*

- **显示方式**：Markers 开启时，足够宽的切片用灰色小箭头替代未确定原因的紫色方块；调用栈保留原有对齐，不新增缩进或高饱和颜色。详情列出全部匹配的静态跳转点；已有 DWARF 解析结果时显示源码链接，否则明确显示 `Source unavailable`。
- **证据边界**：只说明提供的二进制里存在直接跳转，不证明本次执行走过该指令，也不自动证明 trace 与二进制版本一致。函数可能还有普通调用路径。记录中的父子关系、层级、切片宽度、耗时、自身耗时、调用数和导航保持不变；不补造返回事件或栈帧。
- **依赖与覆盖**：需要 pyelftools（`pip install 'funcgraph[fast]'` 或 `[all]`）及对应架构的 GNU/LLVM objdump，沿用 `CROSS_COMPILE` / `LLVM`。当前仅支持带符号表的 ELF64 小端 x86-64 / arm64 已链接二进制。模块、间接跳转、符号缺失/歧义、深度缺口、预算超限或工具不可用都保留为未确定，不能据此断言“没有尾调用”。`funcgraph-tail` 只是出口行函数名选项，与这项分析无关。
- **raw 输入**：与文本共用同一分析流程，但必须有可解析的返回地址，形成 caller/parent 不匹配关系。没有这类数据时不会仅凭嵌套形状猜测尾调用；裸 `trace_pipe_raw` 仍不支持。
- **开销与导出**：按不同的父/子函数与模块组合去重，只读取候选父函数代码，一批调用 objdump，不逐次调用反汇编。开启会增加生成阶段成本，浏览器不会运行反汇编。`--export result.json` 增加独立的 `tail_calls` 证据；命令行导出发生在 HTML 源码补充之前，因此不保证包含静态点的源码位置。上下文 CSV 追加 `relationship`、`relationship_basis`、`tail_jump_sites`、`trace_binary_version_verified`，其中静态证据的版本核验值为 `false`；普通函数统计 CSV 不变。`--no-text-view` 仍默认跳过源码解析，需 `--keep-source` 才保留这些位置。

### 6.5 悬停提示和详情面板

![tl_detail](img/tl_detail.png)

*`udp_sendmsg` 的详情面板（已向上拖大）：左栏是各项数值、调用点 `net/socket.c:800` 和它的源码块；右栏是耗时拆分、带可点击源码位置的调用栈（斜体为内联帧）和子调用。源码路径悬停时强调；顶端按钮在记录父调用、子调用和兄弟调用之间切换。*

**悬停在切片上**时显示：

| 字段 | 含义 |
|---|---|
| 函数名 `[模块]` | 模块函数会附上模块名 |
| 耗时、`self` | 实测耗时和自身耗时。标了 `(estimated)` 表示没有 duration 列，耗时是由时间戳推算的 |
| start | 相对 trace 起点的时间，括号里是绝对时间戳 |
| task | 任务和 CPU |
| context | 上下文，后面附上 flags 的解读：irqs off、BH off、need-resched 类型、preempt N、migrate-off N。`(inferred)` 表示是推断的 |
| return | 返回值。是错误时后面附上 errno 名字、角色（error origin 错误源头 / propagated 传播）和去向（returned to user space 返回到用户态 / handled by caller 被调用者处理 / propagates beyond trace 传出了采集范围）。`unverified: no BTF type` 表示没有类型信息，只是根据数值判断的 |
| caller | 记录的返回地址。与父切片不符时说明可能原因；有尾跳转静态证据时显示证据及版本未核验提示，不再一律称为漏采帧 |
| source | 已解析的调用点源码位置 `文件:行号`，即发起这次调用的那一行（需要地址解析，通常提供 `--vmlinux`，但不要求挂载 Text 视图） |
| inlined in | 调用点所在的内联函数链 |
| args | 函数参数（采集时开了 `funcgraph-args` 才有） |

新报告使用紧凑调用点位置索引生成这部分悬停提示，内联链选择最内层的实际调用位置。悬停已解析或明确没有可用位置的调用点，不再解析整份源码池和 Text 源码行映射；不可用的调用点不会借用函数入口行号。旧格式或尚未支持的位置表示仍保留原有源码 HTML 回退；打开源码详情时仍按需解析内嵌的代码池。本次不引入外部源码分块，也不是 Text 虚拟化。

悬停提示是预览：窗口过矮、符号或参数过长而无法完整容纳时，会限制预览高度，
并明确显示 **Select for full details**；点击切片仍可查看完整详情，不裁剪原始数据。
同一切片内移动会复用稳定的悬窗尺寸，内容、窗口或字体改变后重新测量。
见[悬窗布局实测与边界](performance-tooltips.md)。旧报告需要重新生成。

**悬停在 off-CPU 段上**：等待时长、在哪个函数里等待、换出时的状态、从哪个 CPU 换出又在哪个 CPU 上恢复、唤醒者。

**点击切片**会在下方打开详情面板：

- 标题旁的标签：上下文（`?` 表示推断；`H`/`Z` 保留嵌套中断含义）、irqs off、BH off，以及按实际组合分别显示的 need-resched / lazy-resched / preempt-resched。preempt off 的 `×N` 表示校正后仍多关了几层，悬停可看原始计数和推断的校正深度；其余包括 migrate off、error origin/propagated、may sleep in atomic context、no exit、no entry、estimated。
- **Preempt 状态**：详情和悬窗保留原始 flags；只有校正后仍有额外抢占禁止层级时才显示 `preempt off` 标识，其悬停提示包含原始计数和推断的校正深度。不在详情、Notes 或 Sections 中展示内部 baseline 数值，也不把校正深度为 0 直接标成“可抢占”。function_graph 的记录路径可能额外关一级抢占，入口和返回仍分别校正，以兼容入口 `...1.`、返回 `.....` 的内核；事件和用户态记录不参与函数基线推断。Preempt depth、Sections 和睡眠风险提示保留原有分析逻辑，Sched latency 对事件保留原始计数。`preempt:>1` 是原始计数筛选，不是适用于所有记录的统一状态判断。睡眠风险提示不是内核已输出的 BUG，也不能仅凭校正深度为 0 判断可以安全睡眠。技术细节见 [校正说明](preempt-baseline.md)。
- 左栏：duration、self（及占总耗时的比例）、start、task、depth、flags、return、caller site、args、trace lines（入口和出口在 trace 中的行号，点击跳到文本视图）。
  - 详情字段直接对齐展示，不再有 **Trace metadata** 标题或折叠分组：依次为耗时/self/开始时间、task/CPU 与 flags/上下文告警、调用位置与参数/返回值、depth/原始入口地址/trace 行号。已记录的 **flags** 保留原始 preempt 计数和实际调度请求类型，纯内核报告也一样；`none` 表示这一行没有 IRQ/BH 禁止、调度请求或深度值，不代表所有执行上下文都允许睡眠，具体上下文见标题标签。未采集时不显示 flags 行，包括没有内核标志的用户态调用。原始返回位紧随 BTF 解码返回值，仍保留原始数据与解释。
  - **call site** 下面是调用所在的源码位置（`文件:行号`，点击打开在线源码）；调用点在内联代码里时附上 `in 内联函数 (inlined)`。
  - **Call site source**：调用点的源码块，和文本视图展开一行时看到的完全相同（语法高亮、`>行号<` 标出调用所在行、内联链按 Source 按钮的 chain/flat 布局）。点标题可以收起，状态会被记住。Text 和 Timeline 共享去重源码池及“trace 行号 → source ID”索引，不要求对应 Text 行已存在于 DOM 中。没有 `--kernel-src` / `--source-rev` / `--source-url` 时只显示位置链接；普通 `--no-text-view` 不保留两者，加上 `--keep-source` 可在纯 Timeline 报告中保留已有的源码/位置/内联信息。
- 右栏：
  - **Where the time went**：一条堆叠条，分解记录中的区间。按真实父子关系处理深度缺口和超过 256 层的栈，不把合成的 inline/untraced 帧算成额外调用。长时间扫描会显示 **Calculating time breakdown…**，其余详情可以先用。切到其他视图会暂停，关闭详情或换选调用则丢弃未完成的计算。

    | 颜色 | 部分 |
    |---|---|
    | 深蓝 | own code：函数自身的代码 |
    | 浅蓝 | traced callees：被跟踪的子调用 |
    | 橙色 | interrupts / softirq：打断这次调用的中断和软中断 |
    | 灰色 | blocked：阻塞、睡眠的时间 |
    | 黄色 | preempted：被抢占的时间 |
    | 紫色 | unattributed：已有分类无法解释的区间余量 |

    下方注明里面有多少次真实的被跟踪调用，以及大约多少时间是跟踪开销（有估计值时）。这份分解始终使用原始几何，不受 Overhead 和共享过滤影响。若记录重叠或不一致导致分类合计超过记录区间，会明确提示超出量，并以分类合计为百分比分母，不再误导性地显示“占区间 160%”。调用顺序和压缩几何会明确标注，不冒充实际调度时间。
  - **Error chain**：完整的记录内传播路径，按最外层传播帧到源头排列，不再默默停在 64 帧。顶端/长度元数据不一致、无效父子边或循环会明确提示，不冒充完整路径。
  - **Call stack**：从最外层到选中调用的全部已记录祖先，不再限制为 128 帧。耗时属于真实调用；内联帧和缺失深度分别标为 `inline` / `untraced`，不编造实测值。只有最早可见祖先确实从非零深度开始，才显示“... N frame(s) outside trace window”，不会把显示上限隐藏的祖先误称为采集范围之外。
  - **Children**：跨过缺失深度后的真实直接记录子调用，按函数分组、总耗时排序，`×N` 表示调用次数。紧凑预览最多显示八个函数，超过时标注前八项及总数。原生按钮打开对应函数的**最长**调用，不再随意选第一个。**Explore all children** 可查看完整分组及逐次调用（7.8 节），包括预览之外的函数。
    分组需要较长时间时，详情先显示 **Preparing child summary…**，其余控件仍可操作；汇总完成后才启用 **Explore all children**。短窗或窄屏可从 **Actions → Explore all children** 直接打开列表，不必先滚动详情。若列表区域太矮，会临时占用图表区域；点击 **← 父函数名** 返回原分栏和滚动位置，焦点回到 **Actions**。离开 Timeline 会暂停，换选调用或关闭详情会丢弃旧任务；切换 **Overhead** 只显示新口径的结果。
    原生 ftrace 标记的叶子调用不会显示子调用占位，也无需等父子索引才开始计算耗时拆分。附近能确定的兄弟调用可以立即跳转；还不能确定的一侧单独等待索引。触屏上的预览行和 **Explore all children** 至少高 44 CSS 像素；鼠标布局保持紧凑。
- 右上角 **Actions ▾** 菜单收纳 **Duration distribution**（见 7.2 节，快捷键 `H`）
  和 **Open in Text**（快捷键 `Enter`），不再把两个链接平铺在函数名旁。支持鼠标、触屏
  和键盘；短窗口中用上下箭头或 Home / End 会自动在菜单内滚动到聚焦项，不移动页面、
  详情区或轨道；滚轮到达菜单边界也不再带动整页、意外关闭菜单。不包含 Text 的报告
  将跳转项禁用并说明原因。交互细节见[详情布局](detail-layout.md)。
  紧凑布局还可从 **Actions** 直达函数原型、已记录参数、返回值、源码片段或调用栈。
  打开菜单不会提前展开这些区块；定位参数或返回值也不会自动展开枚举候选和原始记录。
  详情分栏低于 140 CSS 像素时，查看原型、参数或返回值会暂时借用图表空间。
  点击 **← Call details** 恢复原分栏、阅读位置和 Actions 焦点，保留已展开的内容。
  直接点开原型、枚举或原始值的标题时，如果详情自动借用了图表空间，收起同一区块会恢复原来的分栏和阅读位置；手动展开的详情区不受影响。
  如果在自动展开期间又用了 **Actions**，返回时只在原来的区块仍打开的情况下保留阅读视图；否则恢复图表，并把焦点还给 **Actions**。
  仍在短分栏时，返回按钮显示为标题旁的 **←**，无需滚动即可点按。
  展开的原型、值详情或源码片段超出详情窗的阅读区域时，区块末尾才会另显示返回按钮。焦点在跳转区块内时，按 `Esc` 可返回而不取消切片选择；输入框保留原来的按键行为。

调用栈中的耗时/类型、函数符号、源码位置使用整份可见列表共享的三列，而不是各行分别计算列宽。较长耗时、`inline` / `untraced`、窗口外提示和加粗选中帧不会单独推移函数名；增大字体时也保持同列对齐。显式行高为下划线和下伸字母保留空间，不用隐藏前导下划线来制造“对齐”。加载更多和切换 Overhead 时，列宽随已显示内容统一更新，不额外扫描 trace。

**记录调用导航**：详情中的 **↑ Parent**、**↓ First child**、**‹ Previous**、**Next ›** 与 ↑/↓/`[`/`]` 行为一致。导航依据最近的**真实记录父节点**，而不是相邻绘图深度行：缺失深度不同的孩子仍属于同一记录父节点，另一个父调用下的函数不会被误当作兄弟。没有记录父节点的调用按同一任务内的根调用切换，不表示已知它们有共同运行时调用者。顺序使用原切片索引，支持起点相同和零耗时调用；到达端点不会循环跳转。

紧凑视口的上下分屏中，详情窗较矮时，可直接在 **Actions** 的 **Navigate calls** 分组里使用这四个方向，无需先把详情滚到导航行。按钮并排，菜单太窄时会自动换行。跳转后焦点落在新调用的 **Actions** 上，方便继续导航。横向分屏和展开后的详情仍使用原导航行。

导航栏只保留这四个按钮，移除功能重叠的 **Back** 和 **Dive deeper**。连续点击 **First child** 即可逐层下探，连续点击 **Parent** 即可逐层返回。First child 始终进入第一个直接记录子调用，即使它是叶子；需要选择其他分支时，先用 **Previous** / **Next** 切换兄弟，再继续下探。Parent 依据记录层级返回，不回溯选择历史，也不补造缺失帧。调用栈和子调用列表中的按钮仍可直接跳转。

第一次选中大型轨道里的调用时，详情先显示。若轨道索引还在分批准备，子调用和兄弟导航会暂时禁用，索引就绪后原位启用；**Parent** 不必等索引。

**每帧源码位置**放在函数符号右侧，与耗时、函数名组成列对齐的紧凑列表。调用栈按帧顺序自上而下排列，不再额外缩进；长函数名最多两行，长路径省略但保留右侧行号。源码用低调灰色，链接悬停或键盘聚焦时才强调；完整路径及位置口径放在悬停说明中，不在每行重复 `call site` / `entry` 标签。真实帧与内联帧都可显示：调用点是该帧内部通向下一帧的源码位置；最内层或无法匹配调用点的真实帧使用已有的函数入口解析结果，不把它冒充调用行或函数声明。入口位置需要生成时启用 `--func-links`；没有对应 DWARF/解析结果时明确显示 `Source unavailable`，不猜测行号。路径是与选中调用按钮分离的原生链接，支持 Tab/Enter、新标签打开和复制链接；只有配置了 `--base-url` / 模块 URL 的位置才链接到相应源码站点，未配置时保留路径文字。复用已有解析结果及 URL 规则，不在浏览器里重新符号化、不扫描 Text DOM；`--no-text-view --keep-source` 也适用。上下文 CSV 的 `source_file/source_line/source_kind/source_url` 保留相同来源与口径。

内联/未跟踪帧详情提供记录父调用与 **First recorded call**；合成帧不混入真实同级序列。统一过滤器不改写上下文关系，Overhead/Inline 不改变导航链接。按钮的安全悬停提示保留目标函数全名，缺少目标时禁用。聚焦调用导航按钮后，可按 Enter/Space 或直接用 ↑/↓/`[`/`]`。跳转后优先聚焦所用方向的按钮；到达端点时，焦点移到可用的反向按钮，但不会自动跳转。两个按钮都不可用时，焦点回到图表，或在展开详情时回到「恢复分屏」按钮。快捷键没有对应目标时，保留当前焦点；详情窗较矮时，只滚动详情窗，让聚焦的按钮保持可见。

**上下文列表**每页最多显示 100 行。可用列表顶部或底部的 **Previous / Next** 翻页；翻页只移动详情面板内的阅读位置，并把焦点放到页首可用的翻页按钮。多页调用栈和内联链的 **Current frame** 直接打开并聚焦选中帧，不改变 Timeline 的选中项或缩放。调用栈、错误路径、内联链和内联/未跟踪帧内的真实调用使用同一分页机制。真实帧行是原生按钮，Tab 聚焦后可按 Enter/Space 选中该调用。长名称最多显示两行，悬停查看完整名称和源位置；窄屏或矮窗口的标题随内容纵向滚动，不遮住列表。

窗口宽度 ≤ 960 px 时，调用详情采用单栏。窗口宽度 ≤ 960 px、高度 ≤ 480 px，或详情分栏实际高度不足 140 CSS 像素时，选中新调用会显示 **Call stack** 按钮和已记录帧数，首次展开才渲染第一页。工具栏或提示栏占用较多空间时，实际分栏可能比保存的大小更短。鼠标和触屏都可通过 **Actions → Show call stack** 直达；折叠时也可用 **Export stack CSV** 导出完整调用栈。较大的窗口和分栏仍直接显示调用栈；调整大小不会收起已经展开的栈。

**Export stack / error chain / inline chain / calls CSV** 导出选中列表的全部记录，包括尚未加载的行，不展开 DOM。字段保留行类型/顺序、真实及所属切片索引、深度/显示层级、trace/任务索引、返回值/调用点/参数/模块、内联文件行号、实际窗口外帧数、耗时/自身耗时及原始起止。错误路径还保留原始源头/顶端/声明帧数、errno、结果和 `path_status`。只有真实调用填写实测列；仅有源码的内联/调用点、未跟踪及窗口外上下文不填写伪造的耗时。`_units` 表示调用顺序单位，`_ns` 表示时间值；`time_mode`、`duration_basis`、`position_basis` 区分开销修正和压缩几何。CSV 复用 UTF-8、引号与电子表格公式防护。

达到 4,096 行时，CSV 分批准备并显示进度，可继续翻页，也可点 **Cancel CSV** 取消，不会下载半成品。切到 Text 等其他视图会暂停，回到 Timeline 后继续；关闭详情或换选调用会取消。导出使用点击时的 **Overhead** 设置，中途切换不会混用实测和扣除开销后的耗时。

列表内容独立于共享过滤条件，保留完整上下文。真实选中调用不再匹配时仍会关闭详情；合成帧只要还有任一真实子调用匹配，就保持选中。Overhead 仅改变耗时/自身耗时数值，不改变原始位置和上下文顺序。同一选择的 Inline/过滤/Overhead 刷新保留当前页。祖先帧时长相互包含，不能当作选中区间的分区相加。

详情面板和各个分析面板共用底部区域。拖动面板上方的横条可以调整高度，画布随之变高或变矮；双击横条恢复默认高度（窗口高度的 32%，限制在 180 到 400 像素之间）。高度按占窗口的比例记在浏览器里，换一份报告或换一个窗口尺寸也保持同样的比例。

也可以用 Tab 聚焦横条，按 ↑ / ↓ 每次增高 / 降低详情 16px，Home / End 调到当前允许的最小 / 最大高度，Enter 恢复默认。横条显示键盘焦点，并提供当前高度与上下限的无障碍读数；这些按键不会切换调用、平移时间轴或跳到 Text。最小详情高度为 60px，图表仍至少保留 160px。窗口过矮、按键无法再调整时，不会覆盖原来保存的比例。若浏览器禁止写入偏好，拖动、键盘调整和恢复默认在当前报告中仍可使用，但不能跨刷新保存。

调整高度会保留当前选择、时间范围和完整记录数据。画布尺寸更新与重绘在同一动画帧完成，避免拖动期间图表空白；相同尺寸的重复更新不会清空画布。这只修复调整尺寸的路径，不代表消除了大型单文件 Text/源码报告的首次 DOM 开销。旧的独立 HTML 内嵌自身运行时，需要重新生成才能获得界面修复，无需删减调用、参数、flags 或源码信息。

当面板高度不足 140px 时，关闭按钮旁会出现**展开图标**。调用状态徽标移到正文的导航按钮下方，给函数名和标题按钮留出一整行；滚动即可查看，增高面板后徽标回到标题。紧凑触屏布局中的函数详情不受这个高度限制，手机竖屏也可以直接展开。点击后，详情临时借用图表区域；再次点击恢复分屏，关闭详情或按 Esc 也会恢复图表。它与 **Full screen / M** 扩大整个时间轴的作用不同，不会修改已保存的分屏比例，也不清空查询、当前任务页或调用选择。展开状态在本次视图切换、窗口调整和面板导航期间保留，不保存到下一次打开报告；帮助按钮仍正常可用。极矮窗口仍可滚动详情。

想让画布更大时，点击 **Full screen**（快捷键 `M`），隐藏页头并请求浏览器全屏；点击 **Exit full screen**、按 `M` 或 `Escape` 恢复。浏览器不支持或拒绝原生全屏时，自动回退到占满页面视口，并给出简短提示。浏览器自行退出全屏时按钮也会同步。切换到 Text 会退出全屏，再打开 Timeline 不会自动进入。缩放、调用选择、筛选、模型和已保存的详情分屏比例不变。详情面板的展开按钮仅借用图表区域，与全屏相互独立。**Notes N** 收起或展开采集提示，状态仍会记住。已有报告需要重新生成才能获得新控件。

Timeline 的 **Open in Text**、**Enter** 和真实 trace 行号链接统一聚焦可见的
**Text** 标签；全屏进入请求即使在跳转后才完成，也会退出并恢复焦点。旧完成事件
不会覆盖新的跳行、输入或焦点选择。原生焦点恢复可能晚于 `fullscreenElement`
清空的时刻，见[文本跳转与全屏焦点](detail-layout.md#text-handoff-and-full-screen-focus--文本跳转与全屏焦点)。

窗口极矮、工具栏与最小图表/详情高度无法同时容纳时，全屏 Timeline 区域允许整体竖向滚动，让详情及其展开、关闭入口仍可访问；不自动隐藏图表，也不把图表压缩到 160px 以下。普通窗口的分屏方式不变。滚动会清理旧悬窗和已移位的 Actions 菜单，Tools 会重新定位，不改变选择、时间范围、筛选或保存的分屏比例。参见[短窗口全屏说明与验证](fullscreen-short-viewports.md)。

### 6.6 搜索和过滤

选中一个真实调用，打开详情的 **Actions → Focus this task / Focus this function**，
可以直接生成筛选草稿，无需手写任务号或转义函数名。它将当前草稿（若有）加括号后与新条件用
`AND` 组合，打开已有 Filter 并聚焦输入框；**Apply** / Enter 确认前不改变结果。
任务使用完整 PID/TID，空闲任务还限定 CPU；缺少任务身份时禁用该操作，不拿 CPU 轨道冒充任务。
函数按完整原始符号、大小写和地址空间匹配，包含 `.isra.0` 等编译器后缀；不会混入另一地址空间的同名函数，
也不会展开整棵调用树。字符串中的空格、括号、引号和反斜杠由工具转义。
应用成功后，Filter 内临时出现 **Undo focus**，一键恢复这次操作前已生效的筛选（不是多步历史）；
有未提交草稿或正在筛选时先禁用，其他筛选生效后移除。没有共享 Filter 的报告不增加这两个菜单项。
不自动隐藏轨道、缩放或修改 Find；上下文和原始数据按现有规则保留。

![从当前调用生成精确筛选草稿](img/timeline_focus.png)

- **搜索框**（快捷键 `/`）：输入不区分大小写的函数名正则，只搜索真实被跟踪的函数，不搜索参数、调用点或合成的内联帧。不匹配的切片变暗。
- **输入延迟**：普通表达式停输约 90 ms 后开始查找；需要后台 Worker 的复杂正则仍等待约 150 ms，避免每敲一键就重启 Worker。Enter / Shift+Enter 不等这段延迟，直接查找并跳转。
- **匹配导航**：点击搜索框旁的 ◀ / ▶，或在搜索框内按 Shift+Enter / Enter；离开输入框后也可用 Shift+`N` / `N`。右侧显示 `当前位置 / 总数 calls`，例如 `2 / 17 calls`；当前选中项不在结果中时只显示总数。按任务、任务内时间顺序循环跳转；未选中时，下一个从首项开始，上一个从末项开始。
  匹配项在当前时间窗口外或仅贴到边界时，会平移到画布内；只要调用能放进当前窗口，就不改变缩放比例。
- **搜索状态**：输入时显示 `Searching…`；无结果显示 `0 calls`，正则语法错误显示 `Invalid regex` 并标红输入框，两个导航按钮均禁用。错误表达式不会保留旧的高亮或跳转结果；Esc 清空搜索并离开输入框。相同表达式的匹配结果会缓存，连续跳转无需重新扫描所有切片。
- **复杂正则**：在可用时使用可取消的后台 Worker，避免单个名称的回溯匹配卡住页面；普通字面表达式和 `.*` 保留快速路径。Escape、修改查询、组合输入及离开 Timeline 都会取消旧任务，不发布部分结果，不加载 Text。Worker 不支持/启动被阻止时兼容页面线程并在提示中说明阻塞风险；后台启动后失败则显示 `Search unavailable`。匹配语法、原始名称与共享筛选口径不变，实测及边界见[正则查找性能说明](performance-timeline-regex.md)。
- **输入法与键盘**：组合输入时显示 `Composing…`，暂停未完成查找，确认文字后再搜索但不自动跳转。候选确认/取消、旧式 IME 的 229 键码、Ctrl/Cmd/Alt 组合以及已被处理的按键，不会误触发查找、筛选草稿提交/丢弃或 Tools/全屏关闭。正常 Enter、Shift+Enter、Escape 保持原行为；旧报告需重新生成，验证边界见 [Timeline 输入说明](timeline-input.md)。
- **Filter 栏**：语法和文本视图的统一过滤器完全相同（5.7 节），两边同步。不匹配的调用变暗，错误导航、范围内调用汇总和耗时样本使用匹配调用，窗口必须实际重叠匹配调用；右侧显示 `N of M calls`。需要上下文时会保留完整范围：off-CPU 范围、等待链和所选调用的原始分解不受过滤影响，快慢对比只筛选根调用，仍包含其全部真实后代。**Hide unmatched** 隐藏没有任何匹配的轨道，**Clear** 清除过滤。
  **Hide unmatched** 只改变轨道显隐，不改变调用匹配结果。视口顶部的任务仍可见时保留原位置，否则尽量从下一条可见轨道继续；已打开的范围统计或耗时分布保持当前结果。
- **组合使用**：搜索计数和跳转只包含通过 Filter 的调用；修改或清除过滤条件会立即更新搜索结果，不会跳到隐藏的未匹配轨道。用 Tab 聚焦按钮后，Enter / Space 正常激活按钮；执行画布导航快捷键后，焦点回到画布，此时 Enter 可在文本视图打开当前调用。

![tl_search](img/tl_search.png)

*搜索 `recv`，通过搜索导航定位第二个匹配调用；计数与当前切片选择同步。*

### 6.7 实测耗时与扣除开销

有跟踪开销估计值时（`fgcapture.sh --calibrate` 写入的文件头，或者 `--overhead` 参数），工具栏会出现 **Overhead** 按钮（快捷键 `O`）：

- **measured**：显示实测耗时。
- **subtracted**：悬停提示、详情面板、各种汇总和分析面板里的耗时，都改成扣除开销后的值。计算方法：`实测 - 每个子调用的开销 × 被跟踪的子孙调用数 - 每次调用的开销`，最小为 0。

**切片的位置和宽度始终按实测时间绘制**，只有显示的数字会变。这个修正值是估计：开销会随 CPU、频率和内核配置变化，在中断较多或缓存行为不同的路径上会有偏差。

实测自身耗时只计算一次，扣除开销后的自身耗时在首次启用时计算，之后反复切换会复用结果及配色尺度，不再每次重扫全部调用。当前详情、分析面板和画布仍会刷新；这并不意味着整个切换没有其他开销。详见[切换性能与数据一致性验证](performance-overhead-switch.md)。

### 6.8 内联帧视图（Inline）

![tl_inline](img/tl_inline.png)

*Inline 视图：淡底色、小号 `inl` 标记与细虚线框区分内联帧（`__do_sys_sendto` 等）；悬停提示说明了它们的范围是怎么来的。未跟踪帧仍使用完整虚线框和 `untraced` 标签。*

开启 `--vmlinux` 并有 `funcgraph-retaddr` 时，工具会知道每个调用点是否位于内联代码中。**Inline** 按钮（快捷键 `I`）在两种视图间切换，选择会被记住：

- **hidden**：只显示被 ftrace 跟踪到的帧。
- **shown**：在父切片和子切片之间插入内联帧。同一个父切片下，连续几个调用如果位于同一段内联代码里，会合并成一个内联帧。

切换不改变时间缩放，也不会展开折叠的轨道。时间轴尽量保留正在浏览的轨道和位置，不会跳回已经滚出视口的选中调用；关闭 Inline 时，如果选中的是即将隐藏的内联帧，则清除该选择。

内联帧的**开始和结束位置**是它里面第一个被跟踪调用的开始和最后一个被跟踪调用的结束。内联代码本身没有进入和返回事件，所以真实的开始可能更早、结束可能更晚，这一点在提示和详情里都有说明。

细虚线框表示这种范围限制；缩放后框线随切片裁剪，不在视口边缘补画边框。函数名仍使用与真实调用相同的字体，`inl` 只是低对比度辅助标记；空间不足时省略标记，完整内联身份仍可在悬停和详情中查看。配色始终保持中性，不把推导范围当作实测耗时着色。此样式不改变层级、范围、筛选或点击命中。

内联帧的悬停提示和详情面板显示：

| 字段 | 含义 |
|---|---|
| traced extent | 第一个到最后一个被跟踪调用的跨度 |
| start / end | 开始和结束时间 |
| inlined into | 内联到哪个函数的哪个文件哪一行 |
| defined in | 这个内联函数定义在哪个文件 |
| traced calls | 里面有多少次被跟踪的调用，合计多少时间 |
| between them | 跨度减去这些调用的时间：内联函数自身的代码、没被跟踪的调用和中断 |
| Inline chain at the call site | 完整的内联链，当前这一层加粗 |
| Traced calls inside | 里面的全部真实调用，支持 100 行分页、键盘跳转和全量 CSV |

两种视图下，调用栈都会列出内联帧。

直接点击内联切片，详情会打开 **Inline source context**，不用再选择里面的真实调用。它复用第一个被跟踪调用的内嵌源码链，默认展开当前选中的内联层级，多层内联中的中间层也可直接查看；**Source: chain/flat** 与 Text 保持同步。这是该次调用路径中的源码位置，不是内联函数入口或完整函数体。只有位置而没有源码片段时保留源码链接，并明确说明报告没有附带片段。仅 Timeline 的报告需要 `--keep-source` 才会保留这些信息；旧 HTML 需要重新生成。

相邻嵌套记录沿用同一个返回地址时，只展示一次对应的内联源码上下文，不反复插入同一条内联链；所有真实调用和时间保持不变。共享地址本身不等于尾调用证明，静态尾跳转标记仍需 `--tail-calls` 的证据。具体见[识别边界与读文件示例](tail-inline-context.md)。

内联/未跟踪帧详情缓存当前帧的原始跨度信息，刷新不再反复扫描所有子调用。内联链导出区分解析出的调用点所在函数与实际 trace 调用，不给仅有源码的帧编造切片索引或耗时。

### 6.9 键盘和鼠标

| 操作 | 作用 |
|---|---|
| `W` / `S`，或 Ctrl + 滚轮 | 以鼠标位置为中心放大 / 缩小 |
| `A` / `D`、← / →、拖动、Shift + 滚轮 | 左右平移 |
| 滚轮 | 上下滚动轨道 |
| `0` 或 Home | 显示全部 |
| `F` | 放大到选中的切片或框选的范围 |
| 双击切片 / off-CPU 段 | 放大到这个切片 / 这段时间 |
| 点击切片 | 选中并打开详情面板 |
| 点击 off-CPU 段 | 打开等待链（7.5 节） |
| 点击轨道标题 | 收起或展开这条轨道 |
| Shift + 拖动 | 在当前轨道内框选一段时间并汇总（7.1 节） |
| Shift + Alt + 拖动 | 在所有轨道上框选并汇总 |
| ↑ / ↓ | 选中记录父调用 / 第一个真实记录子调用（跳过合成帧） |
| `[` / `]` | 上一个 / 下一个记录兄弟；根调用限定同一任务，端点不循环 |
| `E` / Shift + `E` | 下一个 / 上一个错误源头 |
| `/`、`N` / Shift + `N` | 搜索、下一个 / 上一个匹配 |
| `G` | 打开精确定位对话框，不更改选中调用（6.10 节） |
| `H` | 选中函数的耗时分布 |
| `O` | 实测耗时 / 扣除开销 |
| `I` | 隐藏 / 显示内联帧 |
| `M` | 进入 / 退出全屏；Escape 也可退出 |
| 拖动面板上方横条 / 双击 | 调整底部面板高度 / 恢复默认 |
| 聚焦横条后 ↑ / ↓、Home / End、Enter | 详情高度 ±16px、允许的最小 / 最大高度、恢复默认 |
| Enter | 在文本视图中打开选中的调用 |
| Esc | 优先关闭菜单或帮助；否则退出全屏，普通模式下取消选中和框选 |
| `?` | 帮助和图例 |

### 6.10 精确定位（Go to…）

点击 **Go to…**，或在 Timeline 非输入区域按 `G`。桌面和手机的入口均位于 **Tools** 下拉菜单内。
**Start / center** 填目标坐标；**End** 留空时保留缩放比例并将目标移至中央，靠近报告两端时仍受现有平移边界限制。
同时填写起止位置则直接显示这个精确区间，例如 `100 us` 到 `0.2 ms`。
这只改变视窗，不选择附近函数，也不更改过滤、选中调用、轨道或底部分析面板的统计范围。

![精确定位对话框](img/timeline_position.png)

- **实测时间轴**：默认是相对报告原点的偏移，支持 `ns`、`us`、`µs`、`μs`、`ms`、`s`，省略单位时按纳秒解析。
  原点可能早于首个函数调用，不能将它等同于第一个可见调用的开始。
- **Recorded timestamp**：仅在报告包含可信的精确原点时显示。这里省略单位时按秒解析；可直接输入记录的时间戳。
  整数纳秒原点先精确相减再转为前端坐标，大于 JavaScript 安全整数的绝对时间戳也不会因此丢失低位。
  时间戳不是日历时间；混合 trace 未验证共享时钟时不提供这一选项，偏移定位也不证明跨态时钟已经对齐。
- **无时间戳的持续时间/压缩模式**：输入的是该报告构造的坐标，不是原始时间戳。
  压缩坐标不能用于推算真实空闲间隙；对话框会显示当前模式提示。
- **调用顺序模式**：使用 `u` / `unit` / `units`，默认单位为 `u`，支持精确的千分之一单位。
  这是绘图坐标，不是“第几个调用”的索引；不能输入时间单位。

只接受十进制值，不接受十六进制、科学计数法、非整数纳秒、负偏移、越过报告末端或超出安全整数的相对坐标。
结束坐标必须大于开始坐标。无效输入保留在原字段并就地说明原因，不移动视窗；切换坐标基准时会精确转换两个有效字段。
`Enter` 提交，`Esc` / **Cancel** 关闭且不改变视窗；对话框内的按键不会触发底层 Timeline 快捷键，关闭后恢复可用控件的焦点。

### 6.11 保存分析现场（Saved views）

在 Timeline 中定位到值得保留的调用或区间后，打开 **Tools → Saved views…**，填写名称，
按需展开 **Add a note (optional)** 添加备注，再点击 **Save current view**。
点击列表里的名称即可恢复；不需要另开常驻侧栏，工具栏也不会增加一排按钮。

![保存分析现场](img/timeline_saved_views.png)

- 保存当前视窗、选中调用或框选区间、已经应用的共享过滤条件、Find 输入、轨道折叠、
  纵向阅读位置，以及 Inline / Overhead 口径。未提交的过滤草稿不保存；过滤进行中请等待或取消。
- 不保存源码展开状态、分析面板内部页码，也不覆盖主题、全屏、详情区高度、配色和叠加层等个人偏好。
  恢复不会重建 Timeline 模型或改写原始记录；无时间戳的报告仍使用其原有坐标，不会变成实测时间。
- 书签保存在当前浏览器中，重新打开报告后从该菜单显式恢复，不自动跳走。每份报告最多 50 个，
  总大小不超过 1 MiB；超过限制会说明原因，不会静默删除旧书签。
- 展开 **Import / export** 可导出 JSON，再在匹配报告中导入。文件仅包含位置、筛选条件和备注，
  不包含 trace、源码或截图；请另行提供报告。备注和筛选条件可能包含敏感信息，分享前自行检查。
- 数据指纹绑定生成时的 Timeline 数据，忽略生成耗时，支持匹配的单 HTML / sidecar 报告。
  更换 trace、采集内容、解析结果或源码注解后，不保证指纹相同；不匹配时拒绝导入，绝不按名称或行号猜位置。
  导入合并而不覆盖现有书签，重复内容跳过；损坏、超限或不兼容的文件整体拒绝。
- 浏览器禁用存储或配额不足时，仍可在当前标签页保存和导出，但关闭后可能丢失；对话框会明确提示。
  损坏的既有存储不会被新内容覆盖。**Remove** 只删除书签，不删除调用或 trace 数据。

对话框在第一次打开时才创建。保存、恢复和传输只在明确操作时运行，悬停、缩放和 Text / Timeline
切换不会扫描书签或重新计算指纹。列表在标题栏下方滚动，关闭按钮始终可见，不会盖住聚焦的书签。
导入结束时，如果没有主动移走焦点，焦点会回到导入按钮；删除书签后焦点移到相邻书签，列表为空时回到名称输入框。
`Esc` 先关闭对话框，不退出全屏；关闭后恢复工具按钮焦点。

## 7. 分析面板

分析面板都显示在时间轴下方的详情区，会跟随过滤条件和 Overhead 开关更新。表头可以点击排序（当前排序列带下划线），表格行可以点击跳转到时间轴。

### 7.1 范围汇总（Shift + 拖动）

![an_range](img/an_range.png)

*混合示例的完整范围汇总：326 个函数按自身耗时排序，U / K 区分用户态和内核态。截图采用旧版分页布局。*

在一条轨道上按住 Shift 拖动，可以框选一段时间；同时按住 Shift 和 Alt 则框选所有轨道。也可以打开 **Tools → Select range**，选择 **All tracks**（全轨）或 **Start track**（以第一点所在轨道为准），再点两次图表选取边界。两点之间仍可平移或缩放；按 **Cancel** 或 Esc 取消，不会清除原来的选区。用键盘操作时，焦点在图表上按 Enter 选取当前视口中心，按左右箭头平移后再按 Enter。选区完成后显示：

- 标题标签：范围长度、轨道、调用次数，以及各上下文的自身耗时（task / softirq / hardirq / NMI）和 off-CPU 时间。
- 表格：**calls** 统计在左闭右开区间 `[start, end)` 内开始的调用，包含起点处的零耗时调用，不包含终点处的调用。**self** 和 **inclusive** 按重叠比例估算；对于部分重叠的调用，这并不能精确还原区间内实际执行的工作。**max** 取整次调用的耗时；**errors** 统计与区间重叠的错误源头调用，不代表错误发生的时间一定在区间内。off-CPU 时间统计所选轨道，不受调用过滤条件影响。
- 点击列标题排序，当前排序列有下划线。每页最多 100 个函数。可按 **Previous / Next** 翻页，也可在 **Page** 输入页码后按 Enter 或 **Go**。状态显示当前函数区间和总数。重开同一范围和 Text 往返保留页码；范围、轨道、匹配的调用、Overhead 或排序改变时返回首页。分页复用统计与排序缓存，不重新遍历调用。点击函数行会高亮同名调用，但不会选中某一次调用。
- **Export CSV** 导出当前范围、轨道、过滤条件和排序下的**全部**函数，不限于当前页。大导出分批准备，期间可以翻页，也可以点 **Cancel CSV**，不会留下不完整的下载。切到 Text 会暂停，返回 Timeline 后继续；换选区、排序或过滤条件会取消当前导出。UTF-8 CSV 包含范围起止、轨道、off-CPU 总量、过滤表达式、`time_mode` 和 `duration_basis`。自身/总耗时列明确命名为 `self_estimate_ns` / `inclusive_estimate_ns`，`max_call_ns` 保留整次调用的耗时；扣除 Overhead 后的数值仍是估算。在调用顺序模式（`count`）下，列名改用 `_units`，不再冒充纳秒（一个单位对应一个调用顺序步长）；压缩模式（`compressed`）中的位置来自按耗时紧密排列，并非真实时间戳。函数名和其他字符串单元格均防止被电子表格解释为公式。

不超过 100 个函数时不展示分页条。分页条平时停靠在面板底部，极短面板中移到表格前并随内容滚动，无需滚过整页才能翻页。窄屏标题随内容纵向滚动，避免遮住表格；横向滚动宽表时，标题和分页控件仍留在视窗内。触控分页和导出控件至少 44px 高。布局、全量导出校验和性能数据见[范围分页记录](performance-range-summary.md)。

即使框选前打开过其他分析面板，修改过滤条件或切换 Overhead 也会保持范围面板。没有匹配调用时会显示明确提示并禁用 CSV 导出；窄窗口中的标题栏自动换行，导出和关闭按钮仍可操作。

### 7.2 耗时分布（H）

![an_dist](img/an_dist.png)

*耗时分布（tests/data/pi4_sched.txt 里的 `unwind_find_stack.constprop.0`，115 次调用）：分位数、对数直方图与耗时降序排列的第 1–50 条调用。图中向上拖动了详情分隔条；默认高度下也可以用 **Histogram** 收起图表，把空间留给调用列表。*

选中一个切片后按 `H`，或打开详情标题的 **Actions ▾ → Duration distribution**：

- 大样本分批计算，期间显示 **Preparing duration distribution…**，不会显示上一次的统计。切到其他视图会暂停，返回 Timeline 后继续；关闭面板或改变统计范围会丢弃旧计算。
- **统计值**：当前函数和所选调用点中，满足过滤条件的调用的 min、p50、p90、p99、max 和 mean。所有分位数（包括调用点表格）统一取升序样本中下标为 `round(p × (count − 1))` 的值。Overhead 开关更新耗时和自身耗时，但时间轴位置仍按原始测量值。
- **Histogram 开关**：默认显示直方图；标题右侧的按钮支持鼠标、触控和 Enter / Space。收起后六个统计值紧凑排列，区间选择、当前页、调用行和 CSV 范围不变。选择在当前报告内跨刷新、重开及切换函数保留，重新加载页面后恢复默认；不会修改保存的详情分隔位置。手机上控件至少 44px 高，区间菜单仍有可访问名称。布局实测与紧凑视图截图见[分页与布局记录](performance-duration-calls.md#compact-histogram-follow-up)。
- 触屏横屏下，点 **Expand details** 展开详情，可并排查看直方图和调用列表；收起 **Histogram** 后列表恢复全宽。旋转屏幕不会清掉已选区间。
- 用标题区的 **Jump to…** 直达当前可用的 **最慢调用**、**快慢对比**或**按调用点查看**，无需滚过调用表。焦点随跳转移动；不会自动展开对比，也不改变筛选、页码或时间轴位置。
- **直方图**：横轴是耗时（对数刻度），纵轴是调用次数（对数刻度）。蓝色竖线是 p50，琥珀色竖线是 p99；包含错误源头的柱子画成红色。点击柱子，或通过支持键盘操作的 **Duration bucket** 菜单，筛选调用列表及其 CSV 导出；**All durations** 取消区间选择。区间标签为便于阅读经过舍入，CSV 保留左闭右开的数值边界。分位数和总量始终描述整个函数/调用点的样本，而非仅描述所选柱子。直方图随窗口调整尺寸，主题切换后也会重新绘制。
- **最慢的调用**：耗时、自身耗时、任务、开始时间、调用点，`×p50` 表示是总体中位数的多少倍。每页最多 50 次调用，**Previous / Next** 替换当前页，不随浏览累积调用行；状态显示当前范围和总数。普通刷新和重开保留页码；函数、调用点、耗时区间、共享过滤器或 Overhead 改变样本时从首页开始。普通面板的翻页栏停靠在调用列表底部，不覆盖对比或调用点表格；很矮时翻页栏移到表格前，方便连续翻页。点击某一行只高亮这次调用，不关闭耗时分布面板。触控翻页、区间和导出控件至少 44px 高；实测和限制见[耗时调用分页记录](performance-duration-calls.md)。
- **By call site**：按调用点分组，显示调用次数和 p50/p99/max。用表格上方的 **Previous / Next** 每次浏览最多 12 个调用点，不改变当前调用筛选或导出范围。点击或按 Enter/空格选择调用点，再选一次或用 **All call sites** 取消。翻到其他页时，已选调用点继续生效。若共享过滤器排除了它的全部调用，面板会显示空状态并保留重置按钮。
- **Export calls CSV** 导出当前函数、共享过滤条件、调用点及耗时区间内的全部调用，不限于当前页，按耗时从高到低排列。内容包含耗时、自身耗时、相对报告原点的测量起止位置、任务、调用点、trace 行号、错误源头标记、过滤条件、区间边界、`time_mode` 和 `duration_basis`。耗时和自身耗时随 Overhead 开关变化，起止位置不变。时间列使用 `_ns`；调用顺序模式使用 `_units`（一个单位对应一个调用顺序步长），压缩模式的位置来自紧密排列，并非真实时间戳。UTF-8 编码、引号转义及电子表格公式防护与范围导出保持一致。
- 大导出分批写入并显示 **Preparing CSV…**；可以继续翻页，也可以点 **Cancel CSV**，不会下载半成品。切到其他视图会暂停，返回 Timeline 后继续；更改筛选、耗时口径、统计范围或关闭面板会取消旧导出。
- **Slow vs fast** 比较最慢的 `ceil(count / 10)` 和最快的 `floor(count / 2)` 次匹配根调用，至少需要六次。展开时自动将对比操作栏滚动到可视区，不移动时间轴。样本跟随函数、共享过滤条件和调用点，**不受耗时柱子区间影响**。按当前耗时降序、原始切片索引升序排列，耗时并列时两组也不重叠。过滤/调用点/Overhead 刷新后保留展开状态，样本不足时明确提示；**Hide comparison** 可折叠，保留已准备的结果。
- **完整对比表**：按每次所选根调用，比较每个真实后代函数的平均调用次数和自身耗时，以及 `(own code)`、`(interrupts / softirq)`、`(blocked off-CPU)`、`(preempted)`。排除合成的 inline/untraced 帧；递归后代针对每个被选中的祖先分别计入。即使后代不满足根调用的过滤条件，也保留其上下文。表格上方的 **Previous / Next** 可前后翻页，每页最多 100 行，包括没有变化的函数和零耗时调用。排序或更换统计范围时回到第一页。**fast** / **slow** 实例按钮支持 Enter/空格，直接高亮实际后代调用，不替换耗时分布面板。
- 大样本分批生成和排序，显示 **Preparing comparison…** 或 **Ordering comparison…**，就绪前不展示旧结果。离开 Timeline 会暂停；收起对比、关闭详情或更改统计范围会丢弃未完成的工作。
- **解释口径**：函数自身耗时随 Overhead 更新，可能包含 off-CPU；own code 为原始 on-CPU 自身耗时扣去估计的自身开销，最低为零。中断/阻塞/抢占行保留原始调度几何，**不能与函数行相加**。展开 **Scope and interpretation** 可查看口径和递归计数规则。差异只是关联，不是因果证明；调用顺序或压缩位置不是实际调度时间。
- **Export profile CSV** 按当前对比排序导出全部行，不限已加载项：类型/名称索引、每根调用的次数和数值、带符号差值、快慢实例切片索引、分组/总体大小、根调用平均耗时、`selection_basis`、逐行 `value_basis`、过滤条件及调用点。**Export cohorts CSV** 导出两组确切的根调用成员，包括原始切片/trace/任务索引、耗时/自身耗时、不变的起止位置及范围元数据。调用顺序模式列名为 `_units`，其余为 `_ns`，使用 UTF-8 和电子表格公式防护。导出不会展开表格，排序、分页、折叠后重新展开均复用已准备的对比结果。

- 大批量 profile 或 cohorts 导出会显示进度，可继续翻页或点 **Cancel CSV**。切离 Timeline 会暂停，返回后继续；重排对比、改变统计范围或关闭面板会取消导出，不下载半成品。

![an_slowfast](img/an_slowfast.png)

*真实调度 trace 的快慢对比：完整后代统计、明确的分组与数值口径，以及可直接跳转的实例。*

切换函数、共享过滤条件或 Overhead 后，会重置耗时区间选择。切换调用点复用已经排序的样本缓存，不再反复扫描和排序整份 trace。窄窗口中，过长的函数标题和所选调用点标签会缩略显示（悬停可看全文），避免标题占满详情面板，挡住关闭和重置按钮。

横向滚动宽表时，比较控件、口径说明和分页按钮仍留在视窗内。窄屏或矮窗口中，分布标题随内容纵向滚动，比较表头不会保留已经失效的标题高度偏移。

### 7.3 临界区（Sections）

![an_sections](img/an_sections.png)

*Sections 面板（tests/data/pi4_sched.txt）：irqs off / preempt off / BH off 三类区间，每行是一段区间，带开始、结束的位置和其中自身耗时最多的函数。*

列出进程上下文中每一段**关中断**、**关抢占**、**关软中断**的区间，用顶部的按钮在三类之间切换，按钮上显示各类的数量：

| 列 | 含义 |
|---|---|
| duration | 区间时长，真实时间模式超过 100 us 的标红 |
| start / task | 开始时间和任务 |
| started in / ended in | flag 变化时栈顶的被跟踪函数。`top level` 表示不在任何函数里；`switched out / end` 表示任务被换出或者采集结束；`interrupt` 表示中断进来了（说明中断其实已经在没被跟踪的代码里重新打开了） |
| max depth | 关抢占时 preempt 深度的最大值（只在 preempt off 这一类中显示） |
| top self (est.) | 区间内匹配调用的自身耗时估算最高的 3 个函数；按这一列排序时比较第一名的估算值 |

preempt 深度扣除了推断的跟踪开销，入口和返回分别校正；面板不展示内部 baseline 数值。不同内核和记录路径可能不同，不能统一写死为 1，详见 [校正说明](preempt-baseline.md)。

精度说明：开关中断、开关抢占的操作通常是内联代码，不会出现在 trace 里，所以区间的起止只能定位到"flag 变化前后的两个被跟踪的调用"之间。点击一行会在时间轴上框选出这段区间。

**过滤与耗时口径**：应用共享过滤条件后，只保留与匹配的真实调用重叠的区间；三类按钮的数量、当前类别的 total / max 都按这些完整区间计算，而不是按整条任务轨道是否有命中判断。未过滤时，即使没有被跟踪的调用覆盖，记录到的区间也会保留。开始 / 结束位置及对应函数始终保留原记录，不会被过滤条件裁剪。自身耗时只累计匹配调用，按调用与区间重叠的比例分摊；它不是精确的 on-CPU 耗时，也不能证明因果归属。Overhead 会更新自身耗时估算，**不会改变区间的起止和长度**。

**排序、分页与导出**：duration、自身耗时和（preempt off 类的）max depth 降序，start / task 升序；可用键盘 Enter / Space 激活表头按钮。每页最多 100 行，用 **Previous / Next**（触控版为箭头）翻页，或在 **Page** 输入页码后按 Enter / **Go** 直达，不累积保留旧行。三类区间分别记住各自的页码，普通刷新、重开和 Text 往返保留当前页；排序、共享过滤器或 Overhead 改变时回到首页。已准备的统计和估算复用缓存，新访问的区间按需计算自身耗时估算。**Export CSV** 导出当前类别、过滤条件和排序下的**全部区间**，不受页码限制。CSV 包含原始 `section_index`、任务、起止位置、区间长度、开始 / 结束函数及行号、前三函数的自身耗时估算、`time_mode`、`self_duration_basis`、`window_duration_basis` 和 `filter`；没有贡献的函数留空。

CSV 的时间列在时间模式使用 `_ns`；count 模式使用 `_units`（调用顺序单位），不是纳秒。`window_duration_basis` 区分 `timestamp_span`、`packed_estimate`、`call_order`；`self_duration_basis` 区分实测 `measured`、扣除开销估算 `overhead_subtracted_estimate`、调用顺序 `call_order`。没有时间戳的 packed / count 坐标不能当作真实调度延迟或临界区墙钟长度。窄窗口中标题栏换行，导出与关闭按钮仍可访问，标题随详情一起滚动，避免遮住表格。

不超过一页时不展示翻页按钮。临界区和调度延迟的分页条平时停靠在面板底部，极短面板中移到表格前，不用滚过整页，且不会覆盖表格。横向滚动宽表时，标题和分页控件仍留在视窗内。触控翻页、类别、排序及导出控件至少 44px 高。翻页不改变当前时间轴定位或窗口选择，详细实测见[窗口分页记录](performance-window-paging.md)。

换排序列时回到第一页，保留表头、分页控件和当前列的键盘焦点；再次激活当前排序列不翻页，也不重绘结果。

临界区和调度延迟的大批量 CSV 导出会分批准备，显示进度。可以继续翻页，也可以点 **Cancel CSV**；切到 Text 会暂停，返回 Timeline 后继续。更改排序、类别、共享过滤器或 Overhead，或者离开该分析面板，会取消旧导出。只有全部行准备好后才开始下载。

### 7.4 错误汇总（Errors）

![an_errors](img/an_errors.png)

*Errors 面板（tests/data/pi4_sched.txt，已勾选 Show minor）：按系统调用、源头函数和 errno 分组，保留每次出现的位置；`?` 表示至少一条链含未经类型验证的帧。*

- 顶部（如果有）：**Sleeping functions called in atomic context**。列出在关中断、关抢占、关软中断或中断上下文中调用的可能睡眠的函数（`__might_sleep`、`mutex_lock*`、`down*`、`wait_for_completion*`、`msleep`、`schedule_timeout*` 等），按函数、原因和父函数分组，不会把不同调用者混成一行。**即使没有 errno 错误链，也能浏览这些调用**。数量和列表只统计符合共享过滤条件的真实调用，不受 minor 开关影响；每页最多 100 组，使用 **Previous / Next** 前后浏览。
- 表格：把错误链按 **syscall / entry → origin → errno** 分组：

| 列 | 含义 |
|---|---|
| syscall / entry | 错误所在的系统调用（去掉了 `__x64_sys_` 等前缀）；不在系统调用里时显示最外层函数，并标 `no syscall` |
| origin | 错误源头：第一个返回这个错误码、且它的子调用都没有返回同一个错误码的函数 |
| errno | 错误码和名字 |
| count | 发生次数 |
| to user | 其中一直返回到用户态的次数（标红） |
| handled | 其中被某个调用者处理掉的次数 |
| unknown | 错误离开了已跟踪的调用窗口，无法确定最终结果的次数；不等于被处理或返回用户态 |
| tasks | 涉及几个任务 |
| chain | 传播链最长有几帧；`?` 表示其中有未经类型验证的帧，悬停可看未经验证的链数 |
| occurrence | 当前访问的位置 / 全部出现次数；左右按钮访问上一次 / 下一次 |

点击一行跳到第一次出现的位置，再次点击依次跳到下一次；Shift + 点击或 `◀` 可反向访问，首次反向访问从最后一次开始。组内按源头调用起点、原始索引排序，首尾循环，**不再只保留前 50 次**；原子睡眠表也支持完整导航。左右按钮支持 Enter / Space，行内显示进度并同步时间轴选择，保留当前 Errors 面板。排序或切换 Overhead 不丢失组内位置；改变过滤条件或 minor 范围时重置错误组导航。

**排序与分页**：syscall / entry、origin、errno 升序，其余计数和最大传播深度降序；所有可排序表头都是原生按钮，相同值按原始首条错误链索引稳定排序。错误组每页最多 200 行，原子睡眠组每页最多 100 行，**Previous / Next** 替换当前表格行，不随浏览累积 DOM。两张表独立记住页码；翻页、重开、刷新和 Text 往返保留组内已访问的位置，Overhead 切换也保留页码。排序或 minor 开关变化只重置错误组页码，原子睡眠页码不受影响；共享过滤变化重置两者。翻到端点时焦点移到仍可用的按钮，单页范围不显示分页按钮。汇总按过滤位图和 minor 开关缓存，原子睡眠另按过滤位图缓存；排序、分页和 Overhead 切换不会重新汇总错误链。

触控窗口的分页、逐次定位、排序和导出按钮至少高 44px，逐次定位箭头也至少宽 44px。横向滚动宽表格时，导出和分页区域仍留在视野内。原子调用、User API 提示和内核错误链各有独立的翻页栏：高面板中翻页栏停靠在各自表格的底部；极短面板中翻页栏移到表格前，表头也不再固定，因此无需滚过整页才能翻页。完整统计和 CSV 导出都独立于当前页，见[错误分页实测记录](performance-error-paging.md)。

**过滤和导出**：共享过滤条件匹配错误链的**源头调用**，或原子睡眠调用本身；顶部数量、表格及导出使用同一范围。`count = to user + handled + unknown`。普通最外层函数始终标记 `no syscall`，即使它与去掉前缀的 syscall 同名也不会合并。Errors 包含全部结果类型；工具栏错误导航的 `to user / all` 开关只限制工具栏导航，不改变这个汇总。

- **Export groups CSV**：导出所有排序后的错误组，包括未加载行；包含入口及是否 syscall、源头、errno、三类结果次数、任务数量与标签、最大链长、已验证 / 未验证链数、minor 数量以及过滤范围。
- **Export occurrences CSV**：在内核错误链区导出每条错误链，按当前组排序及组内出现顺序排列。包含原始 `chain_index`、源头 / 顶端切片与 trace 行号、任务、结果、验证与 minor 标记、起止及调用耗时。
- **Export atomic CSV**：导出全部原子睡眠调用，而不只是每组的第一个；包含原始 `slice_index`、函数、父函数、原因及位掩码、任务、trace 行号、起止、总耗时和自身耗时。

错误组、逐次错误、原子调用和用户 API 提示的 CSV 都导出全部匹配记录。小文件直接下载；大文件分批生成，按钮变为 **Cancel CSV**，旁边显示进度。生成期间仍能翻页和定位调用。切到 Text 暂停，回到 Timeline 继续；关闭或更换面板，或更改排序、过滤、minor、Overhead 时取消未完成的导出。不会下载半成品。

`group_id` 只标识当前过滤 / minor 范围内的组，不是跨范围的全局 ID；`chain_index` 和 `slice_index` 保留源报告的原始索引。调用级 CSV 的耗时随 Overhead 更新，但起止不变；`time_mode`、`duration_basis` 和 `filter` 明确记录口径。count 模式使用 `_units`，不是 `_ns`；packed 的起止是排列坐标，不能当作真实墙钟时间。CSV 复用 UTF-8 BOM、引号和公式注入防护。窄屏 / 矮窗口的标题随内容纵向滚动，不留下空白表头偏移；横向滚动宽表时，导出与关闭仍固定在视窗内。

**次要错误（minor）默认隐藏**：只有一帧、马上被调用者处理掉、并且这个函数的负返回值在整份 trace 里从来没有向上传播过的错误源头。这类通常是带符号但不是 errno 的数值（例如 `memcg_state_val_in_pages` 返回 -1 这样的页数增量），或者正常的探测路径（尝试各个 binfmt 处理器时 `load_script` 返回 -ENOEXEC）。它们不在切片上标记，不计入错误导航、概览条和对比。错误面板里勾选 *show N minor* 可以显示它们，`--export` 导出时标记为 `"minor": true`。

**用户态失败提示**：已记录可读返回值时，`open/read/write` 等明确 API 返回 `-1`、
`fopen/opendir` 返回 NULL，会在详情、悬浮提示和 Text 中显示失败提示；**不会把 `-1` 标成 EPERM**。
`pthread_create/join/detach` 和 `posix_memalign` 直接返回正错误号时保留原值，并附上已知名称。
这些是按符号名匹配的 API 约定，不是已经验证的库身份；同名自定义函数可能采用其他约定。
未知函数、比较函数、分配器的 NULL、只有原始字节的返回值均不猜测。
**Errors → User API failure hints** 按函数和提示分组，每页 200 组，保留全部出现位置，支持完整 CSV 导出。
`result:failure` 筛选两种空间的已识别失败，`space:user AND result:failure` 只筛用户态；
`ret:all` 和精确 `ret:` 仍只查询内核 errno。用户态失败不参与内核错误传播链，也不根据内核子调用推断用户态 errno。
有用户态提示时错误导航默认 **all**；切到 **to user** 后只导航原有到达用户态的内核错误链。
没有提示不等于调用成功。采集行为不变；已有返回值的 trace 只需重新生成 HTML，未记录的返回值需重新采集。
详见[规则、限制与验证](user-api-failures.md)。

**内核错误是怎么判定的**：

1. 有 BTF（`--vmlinux` 的 `.BTF` 段、`--btf` 指定的文件，或者内核本身就按 BTF 格式化返回值）时，按函数的返回类型判断：
   - void、无符号、bool、枚举：不算错误；
   - 有符号整数：先截断到类型宽度，值在 [-4095, -1] 内算错误；
   - 指针：按 `IS_ERR` 判断。返回 NULL 不算错误，但会单独标记。
   - 名字里带 `cmp`/`compare` 的比较函数不算错误，因为它们返回的是差值。
2. 没有 BTF 时只能根据数值判断，void 函数的寄存器残值会造成误报。这类结果在报告里标为 unverified（未验证）。

原生文本和 raw 解码后的 `ret=0x...` 保留完整十六进制位模式，再按类型宽度判定负 errno、`ERR_PTR` 和 NULL；非零指针不会因为以 `0` 开头而被标为 NULL。无法完整识别的返回值 token 不参与错误判断，不能用其数字前缀代替原值。

错误导航按钮（工具栏上的 `◀ N errors · to user ▶`）：点中间的文字，可以在"只看返回到用户态的错误"和"全部错误"之间切换。

### 7.5 等待链（点击 off-CPU 段）

可先跟做[混合样例](examples.cn.md#读懂一次-off-cpu-等待)。**Off-CPU** 是从换出到实际记录到恢复运行的整个区间，不等于阻塞时间。有匹配的 `sched_wakeup` 确认可运行边界时，等待条区分 **Switch-out → wakeup** 和 **Wakeup → resume**，点哪一段，标题就显示哪一段的时长。只有 `sched_waking` 时可能知道唤醒请求来自哪里，但不能拆分等待。只有 `sched_wakeup` 时，如果也记录到了恢复，就能算出唤醒延迟，但不能据此确定唤醒者。

内核提供 `sched:sched_blocked_reason` 时，纯内核 `--sched` 和默认混合调度采集会同时记录它。悬浮提示和等待链将内核记录的阻塞位置及 `I/O wait` 标记，与调用栈推断出的等待函数分开显示。只给匹配目标 PID 的已观测等待段标注；无标记表示未知，不是 `no`。`I/O wait: yes` 也不表示整个 off-CPU 区间都是设备 I/O 时间。报告存在匹配记录时，等待链 CSV 增加 `blocked_function` 和 `io_wait`（`1`/`0`，未知留空）。

窄幅详情默认显示 **任务、等待时长、等待函数、唤醒者**，不必横向滚动。点 **All columns** 可查看唤醒函数、唤醒延迟、恢复 CPU 和关联间隔；不会重置当前页，CSV 始终导出完整字段。

时间轴缩得很小时，同一行、同一像素内开始的密集短等待会合并成一个斜纹标记。指针落在实际等待内时，优先选中那条；点击标记内的间隙时，打开该组第一条真实记录，提示和详情会说明这一选择。放大后可逐条查看；范围统计和 CSV 不受这些标记影响。

![an_wait](img/an_wait.png)

*等待链（`tests/data/pi4_sched.txt`）：选中的 `python3` 等待及其唤醒记录。*

一行表示一次等待，从被点击的这段 off-CPU 开始：

| 列 | 含义 |
|---|---|
| task / waited | 任务和等待时长 |
| waiting in | 在哪个函数里等待（栈上第一个不属于调度器的函数），方括号里是换出时的状态 |
| woken by | 唤醒请求的记录来源；中断上下文有标签，未知显示 `not recorded` |
| waker was in | 唤醒者当时在执行什么：跳过了 `try_to_wake_up`、`__wake_up*` 等唤醒函数之后的第一帧，例如 `anon_pipe_write` |
| wake latency | 从记录到可运行到记录到恢复运行的时间；超过 1 ms 标红，缺任一边界显示 `not recorded` |
| run again on | 在哪个 CPU 上恢复运行 |
| link gap | 时间关联候选行恢复运行，到上一行唤醒事件之间的间隔；首行选中的等待没有关联间隔 |

首行选中的等待及其关联的唤醒事件来自实际记录。后续每行只是**时间关联候选**，不证明它的等待造成了上一行的等待：取唤醒者在上一行唤醒事件之前最近结束的 off-CPU 区间，关联间隔**最多 50 ms**。表格上方始终显示这一性质和阈值，展开提示可查看详细解释。同一次等待关联多个唤醒事件时，显示最后记录的事件。表格上方的状态提示解释停止原因：未记录唤醒、唤醒者为 idle/仅 CPU 轨道、中断上下文、没有更早的已结束等待、间隔超过 50 ms，或重复访问同一区间。没有时间戳时只显示选中的区间，不推断时间关联。

表格上方的 **Previous / Next** 可前后翻页，每页最多 100 行。总数后的 `+` 表示还有未解析的关联；前翻只解析下一页，回看已读页不重算。**Export chain CSV** 解析并导出整条链，包括尚未显示的行，保留原始 off-CPU/任务索引、原始时间戳或调用顺序单位、关联间隔、50 ms 阈值和最终停止原因；导出不改变当前页。范围始终包含全部任务，不受文本过滤影响，Overhead 也不会改变记录中的调度位置或延迟。点击一行，或在任务按钮上按 Enter/空格，会显示该任务及唤醒者并缩放到对应区间，不替换当前面板。

已解析的短链直接下载；未解析完的链和长链分批生成，未知总数时显示已处理行数。仍可翻页和定位，切到 Text 暂停、返回 Timeline 继续。点击 **Cancel CSV**、关闭面板或换一条链会取消未完成的文件。见[等待链导出实测](performance-wait-csv.md)。

trace 结束时仍未闭合的等待，在时长前显示 **≥**，表示下界。此时恢复 CPU 和唤醒延迟未知，CSV 将结束时间/恢复 CPU/延迟字段留空，并标记 `end_status=trace_end_lower_bound`。即使没有调度事件，已有等待信息仍可查看，同时提示如何采集。长任务名/函数名不会把关闭、导出按钮挤出紧凑窗口；宽表格在面板内部横向滚动。

CSV 中的 `ready_time_ns` 是记录到的可运行边界。唤醒延迟用 `wait_end_ns − ready_time_ns`，不能改用 `wake_time_ns`。`sched_wakeup` 有时在目标 CPU 的 IPI 里记录，不能把记录该事件的线程当成发出请求的线程。纯内核采集可加 `fgcapture --sched`，启用目标内核提供的调度事件，包括可用的 `sched_waking` 和 `sched_wakeup`。

### 7.6 调度延迟（Sched latency）

![an_lat](img/an_lat.png)

*Sched latency 面板（tests/data/pi4_sched.txt）：每个 need-resched 窗口的长度、期间最大的 preempt off 深度，以及关中断调用与各函数的自身耗时估算。*

列出每个 **need-resched 窗口**，也就是从设置 need-resched 标志到任务真正调度出去或者标志被清除的这段时间：

- 标题标签：窗口数量、总时长、最长的一个。下方标签按所有保留窗口内**全部匹配函数**的估算总量列出前 8 名，不只累计每个窗口的前三名；这些是排查线索，不是"该函数造成调度延迟"的证明。
- 表格列：latency（真实时间模式超过 100 us 的标红）、start、task、max preempt off（窗口内的最大抢占深度，已扣除 trace 基线）、irqs-off self (est.)（入口带关中断标志的匹配调用自身耗时的比例估算，**不是精确的关中断区间长度**）、top self (est.)（前三函数及自身耗时估算）、ended by（flag cleared 标志被清除 / switched out 被换出 / trace end 采集结束）。所有表头都可排序：start / task / ended by 升序，其余降序；相同值保持原窗口索引顺序。
- 点击一行，会在时间轴上框选这个窗口。
- 与 Sections 相同，每页最多 100 个窗口，可用 **Previous / Next** 翻页或输入 **Page** 后按 Enter / **Go** 直达；重开与 Text 往返保留页码，排序、共享过滤器或 Overhead 改变时回到首页。**Export CSV** 导出当前过滤和排序下的全部窗口，不限于当前页。导出包含 `window_index`、原始窗口起止与长度、最大抢占深度、是否观察到关中断、`irqoff_self_estimate_ns`、结束原因、前三函数自身耗时估算，以及与 Sections 相同的模式、估算口径和过滤元数据；count 模式的耗时列改为 `_units`。
- 与 Sections 相同，过滤逐窗口检查重叠的真实调用，统计数量 / total / max 使用保留窗口的原始长度；自身耗时只来自匹配调用。Overhead 仅更新自身耗时估算。每轨道按调用深度建立重叠索引，排序和追加行复用统计，不为每个窗口反复扫描整条轨道。

需要 `latency-format` 和时间戳才能计算。

这里的 pending 窗口涵盖 NEED_RESCHED、NEED_RESCHED_LAZY、PREEMPT_RESCHED 的全部非零组合。lazy-only 不表示必须立即抢占，也不能仅凭窗口较长就认定发生调度故障；在详情 flags 和标题标签中可以区分具体请求类型。

### 7.7 任务导航（Tasks）

![an_tasks](img/an_tasks.png)

*sample.html 中全部 7 个任务身份都可访问，包括 6 个没有跟踪调用的任务；时间范围覆盖最后一次调用之后的调度尾部。*

- **Find** 按当前/历史名称、PID 和 CPU 标签做不区分大小写的字面匹配，`[` 等字符不是正则。只改大小写或首尾空格会保留当前页。**Kind** 区分普通任务、idle、CPU 回退和全局回退身份。**Reset** 清除这些条件，以及 CPU 点击产生的单任务范围。
- 列包括任务/PID、类型、观察到的 CPU、真实调用数、统一过滤器匹配数、**含 minor 链的错误源头数**、记录的运行区间条数与 trace span。点击可排序表头：名称升序，数值统计降序，同值保持原任务索引顺序。CPU 0 不会被漏掉；内联/未跟踪合成帧不增加调用和错误数。
- **Trace span** 是此身份的调用、运行、等待、唤醒和窗口记录的最早到最晚几何跨度，包含空隙，**不是 CPU 时间、运行耗时或任务生命周期**。未观察到恢复的等待延伸到报告边界，跨度带 `≥`（下界），不表示已经恢复。没有任何边界的身份显示 `—`，禁用 Show。count 模式使用调用顺序单位，compressed 模式使用压缩耗时，不伪称真实经过时间。
- **Show** 显示并展开对应轨道、缩放到其跨度，清除旧调用选择，但保留 Tasks 当前页。如果详情已展开并遮住图表，**Show** 会恢复分栏，并把键盘焦点移到图表。不会默认把所有仅有调度记录的任务都加入画布；**Tracks** 仍负责整体折叠或展开。
- 每页最多 100 个任务，**Previous** / **Next** 替换当前页。也可在 **Page** 输入页码，按 Enter 或点 **Go** 直达；单页不显示翻页控件。普通刷新和重开保留当前页，新的查询、类型、排序或匹配条件从首页开始。正常高度面板的分页条固定在底部；极短面板或窄屏展开 **Filters** 时，分页条移到表格前，不必滚过整页。横向滚动后仍可翻页，触控按钮至少 44px 高。
- **Export CSV** 导出当前查询、类型、仅匹配任务、单任务范围和排序下的全部记录，包括未浏览页；包含原任务索引、名称历史/CPU、计数、起止/跨度、开放等待和下界标记、位置/跨度口径以及查询/统一过滤元数据。count 模式的位置列使用 `_units`，其余使用 `_ns` 并明确实测/压缩口径。边界与实测见[任务分页性能记录](performance-tasks.md)。
- 紧凑触控布局默认收起任务查询与筛选。点击面板标题栏的 **Filters** 即可打开，不用滚到表尾；输入时 **Find** 保持可见。在筛选控件内按 `Esc` 可收起并把焦点还给 **Filters**，保留查询和页码。**Filters · on** 表示筛选条件已生效。桌面布局直接显示筛选控件。
- 统一过滤器只影响 matches 列及可选的 **Matching calls only**，不改变原始计数或任务边界。若切换筛选后每个任务的匹配调用数都不变，保留当前页和焦点；CSV 仍标注当前筛选。Overhead/Inline 不改变这些事实。首次打开复用 Timeline 的调用范围和 CPU 索引，按需生成任务名称和搜索文本；排序、查询和重开复用缓存。窄屏控件保持横向可访问，长名称最多两行，提示/CSV 保留全文。
- 大批量任务 CSV 分批生成，标题区显示进度并提供 **Cancel CSV**；期间仍可翻页和使用 **Show**。切到 Text 暂停，返回 Timeline 继续。关闭、更换面板或修改查询、排序和过滤范围会取消未完成的导出。小文件仍直接下载。

### 7.8 直接记录子调用（Explore all children）

![an_children](img/an_children.png)

*tests/data/pi4_sched.txt 中 `path_openat` 的全部 10 个直接记录子函数，不再只有预览中的 8 项。*

- 打开真实调用详情，选择 **Explore all children**。**Groups** 列出全部函数的次数、inclusive 合计、self 合计、均值与最大值；**Calls** 列出逐次子调用的耗时/自身耗时、原始起点、CPU 和调用点。原生可排序表头按名称/起点升序，其余数值降序，同值保持原切片索引顺序。
- 大列表在分组、查询或排序期间显示 **Preparing child list…**，仍可编辑 **Find**、切换 Groups / Calls 和更改排序。结果就绪后才能翻页和导出，避免把旧结果误当作当前范围。切到其他视图会暂停并在返回后继续；关闭列表或回到调用详情会丢弃未完成的工作。
- 分组行的 **Calls** 限定为这个父调用下该函数的所有直接子调用；**All functions / reset** 清除这个范围与不区分大小写的字面 **Find** 查询，但不清除统一过滤器。两个 CSV 按钮分别导出各自排序下、当前查询/函数范围/统一过滤条件内的全部分组或调用，无需先打开相应模式或加载全部页。
- 大导出分批排序和写入，显示 **Ordering CSV…** 或 **Preparing CSV…**。期间可以翻页；点 **Cancel CSV** 不会下载半成品。离开 Timeline 会暂停，返回后继续；更改列表条件或 Overhead、切换 Groups / Calls、关闭或离开详情面板会取消导出。
- **Longest** 和 **Show** 选中并缩放到实际记录的调用，不替换当前面板；列表会标记当前调用，即使图表已收起。**Details** 打开完整详情，点标题旁的 **← Child calls** 可回到原列表、页码和滚动位置；若统一过滤器排除了当前调用，则自动回到过滤后的列表。列表标题中的父函数按钮返回父调用详情。预览也选择实际最长的一次；耗时相同时保留最早原切片索引。
- 关系是**最近的真实记录父节点**，不是完整运行时被调函数清单。深度缺口可能隐藏中间未跟踪/内联执行；合成帧和孙辈不计作直接子调用。分组按函数名；逐次导出保留模块、调用点、参数、返回值和原切片/trace/任务/深度索引，以及深度缺口。
- inclusive 合计可能重叠，**不是父调用的时间分区**；self 排除各子调用自己的记录后代。统一过滤器匹配子调用而不是父调用所在行；空范围保持面板和重置入口。紧凑预览仍保留未过滤上下文，探索面板则展示匹配的子调用。
- **Previous 100 / Next 100** 每页最多保留 100 行，显示当前范围和完整总数。普通面板的翻页栏固定在底部；较矮但仍足够宽的面板将分页放到筛选栏旁，避免盖住首行。极矮面板则将分页放在表格之前并随内容滚动。Groups / Calls 各自保留页码，单页或空范围隐藏翻页按钮。CSV 始终导出全部匹配行，不受当前页限制。
- 排序只重置当前模式的页码；更改有效的 Find 查询、切换函数范围或重置会将两个模式都恢复到第一页。仅改变大小写或首尾空格不改变匹配结果，也不重置页码；CSV 仍保留输入原文。统一过滤器改变实际孩子集合时重置两个模式，等价集合的重新通知不重置。Overhead 可以改变数值和排序，但保留页码、选中调用及原始位置；Inline 不增加合成调用。切换 Text 或查看子调用详情再返回同一父调用时保留页码；探索另一个父调用才重置范围和模式。
- 真实孩子集合及耗时口径聚合仍按当前父调用缓存，过滤聚合、查询和排序保持独立；分页限制的是显示 DOM，不是总数据内存或首次聚合成本。触屏紧凑布局的翻页、导出、排序及行操作按钮至少 44px 高，Find 使用 16px 字体。基准与验证见[子调用分页记录](performance-child-paging.md)。
- CSV 保留父调用身份、完整分组/逐次指标、首个/最长索引、父子关系/查询/过滤范围及明确的耗时/位置口径。count 模式使用 `_units`，compressed 位置为压缩耗时而非经过时间。复用 CSV 引号/公式防护，长名用安全提示保留全文。宽表的标题/工具/页脚保持横向可访问，紧凑窗口标题纵向滚动。

![an_children_calls](img/an_children_calls.png)

*样例中这个 `__skb_recv_udp` 下的两次 `__skb_try_recv_from_queue`，范围限定为该父调用，而不是报告内此函数的所有出现。*

## 8. 对比视图

![compare](img/compare.png)

*对比历史 samples/sample_io_slow.txt（7.2.0+）和当前 samples/sample_io.txt（7.4.0-rc2）。此图演示不同采集之间的函数级差异，不是受控的性能回归基准：内核版本、跟踪开销和实际执行的工作量均不同。*

```bash
python3 funcgraph.py --compare before.txt --output cmp.html after.txt
```

当前 trace（这里是 `after.txt`）和基准 trace（`before.txt`）会按相同的方式重建调用、按函数汇总。预过滤参数会同时作用于两份 trace。不需要 `--timeline` 也能生成对比视图，排序控件和浏览器 CSV 导出均可独立使用。

**返回类型与模块**：提供 `--vmlinux`、`--btf` 和 `--module-dirs` 时，两侧分别按自身实际记录的模块选择返回类型，包括仅出现在基准中的模块；不会把当前 trace 的模块类型表直接套到基准上。同一次报告复用已解析的内核和模块 BTF，连续生成新报告则重新读取，不沿用前一次的内核类型。上述路径仍同时适用于两侧，请使用与采集匹配的二进制；这不提供两套不同内核构建的自动匹配。缺少类型的错误判断仍属未验证，不能据此确认某个负值必然是错误。

- **顶部标签**：traced time（最外层调用的总时长）、calls、error chains 三项的变化，`+` 表示增加、`-` 表示减少。变化小于 5% 显示为灰色，增加为红色，减少为绿色。两份 trace 的时间模式不同时（例如一份有时间戳一份没有），会显示黄色警告。
- **表格**：每个指标都有三列：基准值、当前值、差值 Δ。

| 指标 | 含义 |
|---|---|
| calls | 调用次数 |
| self time | 自身耗时（总耗时减去被跟踪的直接子调用） |
| inclusive | 总耗时 |
| mean incl | 平均每次调用的总耗时 |
| max | 最长的一次 |
| errors | 错误源头次数 |

- **Δ 列的颜色**：**红色**表示增加，**绿色**表示减少，**灰色**表示变化不到 5%。排序列旁边的横条长度表示变化幅度。函数名后的 **new** 表示只在当前 trace 里出现，**gone** 表示只在基准里出现。
- **控件**：函数名正则过滤；**changed only** 只显示有变化的函数，调用次数、总耗时、自身耗时、最大耗时或错误数任一变化都会保留；排序方式：`|Δ|`（变化的绝对值）、`Δ`、`Δ%`、`current`、`base`。点击表头按钮或按 Enter / Space 切换排序指标；重复选择当前指标或排序方式不会跳回首页。两份 trace 都有开销估计值时，会出现 **subtract tracing overhead** 选项。过滤后无结果时会显示提示。
- **筛选响应性**：复杂正则在可取消的后台 Worker 匹配，期间保留上一份完整表格。**Cancel** 或 Escape 恢复上次完成的表达式；编辑或切换视图会取消旧任务，输入法组字不会提前提交。语法错误与后台故障分别提示，均不清空表格；后台故障可按 Enter 重试。受限浏览器明确提示回退页面线程，复杂表达式仍可能阻塞。见[实测与限制](performance-compare-regex.md)。
- **窄屏与滚动**：表格高度随窗口和上方控件自动调整；横向滚动时函数名固定在左侧，纵向滚动时表头固定。可用 Tab 聚焦表格区域后通过方向键滚动；完整函数名可悬停查看。
- **Export CSV**：按当前正则、changed only、排序和开销修正选项，导出全部匹配函数，不仅是当前加载的行。无需重新生成报告，导出前会应用尚未提交的输入并等待完整匹配；筛选进行中、非法正则、后台故障或无匹配结果时不能开始新导出。大结果分批生成，期间可以继续浏览；文件保留开始生成时的结果和顺序。点 **Cancel CSV** 或离开 Compare 会停止生成，不会下载文件。取消等待中的筛选也会取消相应下载。按 Enter 可立即应用过滤。
- **CSV 格式**：第一列 `function`，每项指标有 `base_`、`current_`、`delta_` 三列，差值为当前减去基准；耗时列后缀 `_ns` 表示纳秒，次数和错误数无单位。文件为带 BOM 的 UTF-8，正确转义逗号、引号和换行；可能被电子表格识别为公式的函数名会加单引号前缀。文件名中的 `raw` / `adjusted` 区分实测值与开销修正值；顶部汇总标签始终使用实测值。
- **大表格**：每页最多 400 行。结果超过一页时，可以用 **Previous / Next** 逐页浏览，也可以在 **Page** 中输入页码，按 Enter 或 **Go** 直达。翻页栏显示总页数；窄屏的当前行范围显示在工具栏的计数行。翻页替换当前行，不累积 DOM，也不重新过滤或排序。新过滤、排序、changed-only 或开销选项从第一页开始；切换视图和调整窗口保留当前页。翻页回到表格顶部，保留横向滚动位置；变化横条始终使用全部匹配结果统一缩放。CSV 导出全部匹配项，不限当前页。
- **小屏控件**：窄屏或触控布局将查询、**Sort order** 排序菜单、changed-only 和开销选项收进 **Filters**；按钮上的圆点提示有非默认设置或查询草稿，展开/收起不清空设置、不改变当前页。窄窗口及短横屏默认仅显示 **Self time** 的 Base / Current / Δ，可用指标菜单换列并排序；按函数名排序时仍显示 Self time。桌面宽窗口保留全部指标列，CSV 始终包含全部指标。短窗口把摘要移到表格后；窗口太矮时可滚动页面，表格不会缩到只剩表头，两层表头随表格滚动一起固定。触控筛选控件和翻页按钮至少 44 px 高。见[分页验证和测量边界](performance-compare-paging.md)。

需要注意：两份 trace 的跟踪开销要相近（用相同的选项、在同一台机器上采集），差值才有意义。

## 9. 导出与自动化

`--export FILE.json` 或 `--export FILE.csv` 会在生成 HTML 的同时导出分析结果，不需要开 `--timeline`：

```bash
python3 funcgraph.py --export result.json --output report.html ftrace.txt
```

JSON 中的耗时单位都是 ns，时间都相对第一个事件：

| 键 | 内容 |
|---|---|
| `meta` | trace 名、时间模式、能力（caps）、开销估计值、调用总数 |
| `functions` | 每个函数的 `name, calls, total, self, max, p50, p90, p99, errors`，按 self 从大到小排序 |
| `errors` | 每条错误链：`origin, top, entry, errno, name, fate`（user 返回用户态 / handled 被处理 / escaped 传出采集范围）`, verified, frames, task, pid, start` |
| `sections` | 临界区：`kind`（irqs_off / preempt_off / bh_off）`, duration, task, pid, start, started_in, ended_in, max_depth` |
| `sched_latency` | need-resched 窗口：`task, pid, start, duration, max_preempt, irqs_off` |
| `atomic_sleep` | 原子上下文中调用的睡眠函数：`function, reasons, parent, task, pid, start` |
| `off_cpu` | off-CPU 段：`task, pid, start, duration, waiting_in, state, preempted, woken_by` |

CSV 只包含 `functions` 表。

用在 CI 中的例子：

```bash
python3 funcgraph.py --export r.json --no-text-view --timeline --output r.html ftrace.txt
python3 - <<'EOF'
import json, sys
d = json.load(open('r.json'))
f = {x['name']: x for x in d['functions']}
if f.get('vfs_read', {}).get('p99', 0) > 50_000:            # p99 超过 50 us
    sys.exit('vfs_read p99 regression')
if any(s['kind'] == 'irqs_off' and s['duration'] > 200_000 for s in d['sections']):
    sys.exit('irqs off for more than 200 us')
if d['atomic_sleep']:
    sys.exit('sleeping function called in atomic context')
EOF
```

## 10. 常见问题

| 遇到的问题 | 先查哪里 |
| --- | --- |
| 命令找不到、采集被拒绝、输入读不进来 | [安装、采集与输入](#安装采集与输入) |
| 报告用错了预设、没有预期中的调用 | [用原记录生成一份对照报告](#用原记录生成对照报告) |
| 时间轴没有空隙、缺少唤醒或参数 | [核对采集证据](#核对采集证据) |
| 源码缺失、行号对不上、返回值像误报 | [核对源码和类型](#核对源码和类型) |
| 报告太慢，或拷贝后打不开 | [按查看方式选择大报告](#按查看方式选择大报告) |

### 安装、采集与输入

- **`fgreport` / `fgcapture` 找不到：** 在安装 wheel 的同一环境运行 `python3 -m pip show funcgraph`；如果装在虚拟环境中，先激活它，或用虚拟环境中命令的完整路径。已经有单文件 HTML 时不必安装工具。
- **`tracing is active` 或 `another fgcapture session owns tracefs`：** 采集器在保护正在使用的 tracefs。不要修改 `tracing_on` 或删除锁文件来绕过；确认会话归属，换空闲的测试环境，或[重放样例](examples.cn.md)。只有内核或混合采集需要 root；生成和查看报告不需要。
- **手上的 `.dat` 或 `.data` 读不进来：** `.dat` 若是 trace-cmd 容器，生成 HTML 前先配置 [raw 解码器](raw-input.cn.md#可选依赖)，或用 [KernelShark](../README.cn.md#试用-kernelshark-桌面包) 直接打开。uftrace **目录**用 `fgreport --uftrace capture.data` 并[确认补丁版采集器可用](uftrace.cn.md#安装和选择采集程序)；已经导出的 FuncGraph JSONL 可直接当文件传入，不需 uftrace。每个 CPU 一份 ftrace 文本时，把所有文件传给同一条 `fgreport`，按时间戳合并。

### 用原记录生成对照报告

先看报告是否开了共享筛选；在 Timeline 的 **Tools → Filter calls** 中清除筛选，再用 **Fit calls** 回到已记录调用的范围。若生成时传了 `--pid`、`--graph` 等预过滤，界面不能恢复被排除的记录。保留原报告，另生成一份不使用预设和配置默认值的对照报告：

```bash
fgreport -P -n -o diagnostic.html trace.txt -- --no-config
fgreport -P -o diagnostic.html trace.txt -- --no-config
```

把 `trace.txt` 换成实际的 ftrace 文本；其他格式见[按输入选命令](../README.cn.md#已有记录直接生成报告)。第一条打印实际调用但不写文件，第二条才生成报告。`-P` 只阻止包装器选预设，`-- --no-config` 才让转换器忽略配置默认值。仍缺少的记录请回查采集范围或丢失记录提示，报告不能补回未录到的数据。

### 核对采集证据

| 现象 | 如何验证与处理 |
| --- | --- |
| Timeline 显示 `compressed time` | 没有可用的事件时间戳，横轴只是同任务内按耗时排列。不能从中推断真实空隙或跨任务先后；需要这些信息时，用支持 `funcgraph-abstime` 的采集重新录制。 |
| 缺少 off-CPU 段、唤醒者或唤醒延迟 | 查 `sched_switch` 有没有换出和恢复，`sched_waking` 有没有请求来源，有没有匹配的 `sched_wakeup` 标记可运行边界。中断或 `<idle>` 不代表业务线程；`not recorded` 不等于零。重新采集纯内核记录时加 `--sched`，启用可用调度事件。 |
| 中断或临界区只显示 `(inferred)`，或缺少关中断、调度延迟 | 检查原始文本的 flags 列（`latency-format`）。从函数名推断的上下文不等同于实测 flags；需要完整分析时请按[采集选项](#33-每个选项影响报告的哪部分)重新录制。 |
| 参数或返回值没显示 | 内核记录先查原始文本中的参数和 `ret=`；有些内核同时开启 `funcgraph-args` 和 `funcgraph-retaddr` 时不输出参数，`--args` 不会改变这个组合。用户态的 `fgcapture` 默认请求自动采集参数和返回值；如未使用 `--no-args` 仍缺失，查[采集要求与手动规格](capture.cn.md)。报告不能补齐从未记录的值。 |

### 核对源码和类型

- **源码缺失：** 检查记录是否含调用点或调试位置，再按[报告参数](#42-参数分组说明)提供与采集匹配的资料。内核用 `--vmlinux`、`--kernel-src`；仅有网页源码时，可配 `--source-url` 和固定的 `--source-rev`，生成时需联网，单文件报告仍可离线打开。用户态用 `--user-src` 指向记录对应的目录，不要套用内核源码路径。没有调用点证据时，函数入口不是调用点。
- **文件对了、行号却错：** 看报告 ⓘ 面板中的 **Source** 信息，确认内核镜像和源码版本与**采集时**相同。`--source-rev` 决定嵌入内容；只改网页链接的 revision 不会修正嵌入源码。
- **出现像 `do_raw_spin_unlock = -1` 的可疑错误：** 可能是 `void` 函数的残留寄存器值，不要据此确认故障。用匹配的 `.BTF` 内核镜像，或通过 `--btf` 提供从目标机复制的 `/sys/kernel/btf/vmlinux`，再检查[错误汇总](#74-错误汇总errors)。

### 按查看方式选择大报告

| 需求或症状 | 建议 |
| --- | --- |
| 要离线分享一个文件并保留 Text | 先用默认单文件；新生成的大报告通常已自动采用窗口化 Text。要明确指定，用 `fgreport --report-mode single-windowed trace.txt`。需要浏览器全文查找或打印时再切到 **Full Text**，它会挂载更多内容。 |
| 希望按需从磁盘读取 Text，或目录报告显示 `Sidecar data needs HTTP` | 用[目录模式](viewer.cn.md)生成报告，通过 `fgview trace.report --open` 打开，不要双击 `index.html`；移动或分享时带上整个目录。 |
| 只看一段时间、某个 PID 或调用树 | 保留原 trace，用 `--pid`、`--comm`、`--graph` 或 `--time-range` 生成范围更窄的报告。只需要 Timeline 时用 `--no-text-view`；还要源码时加 `--keep-source` 并提供匹配的调试资料。 |
| Timeline 长时间显示准备状态 | 可按 **Back to Text** 或 `Escape` 取消后再试；旧 HTML 的显示问题优先用当前工具从原 trace 重新生成。若生成报错或读取目录失败，见[查看器故障排查](viewer.cn.md#常见问题)。 |

## 11. 报告行为与实现参考

以下说明用于排查旧报告的显示差异，或了解大报告的行为与性能边界。

### 大型报告的准备与交付

若要没有 Text 行但仍保留源码分析，使用 `--timeline --no-text-view --keep-source --vmlinux vmlinux --kernel-src /path/to/linux`。默认轻量 `--no-text-view` 行为不变；新选项保留完整解析后的源码池、内联链和原始 trace 行号，不生成逐行 Text DOM，点击 Text 跳转仍会说明视图已省略。源码面板自带 **Source: chain/flat** 按钮，点击、Enter、Space 均可切换且不会误收起面板，并与 Text 工具栏保持同步。源码解析会增加生成耗时和报告大小。这仍是内嵌数据、可离线打开的报告，不是异步源码分块、Text 虚拟化或自动 sidecar。

保留文本时，停留在 **Timeline** 或 **Compare** 后重新打开报告，页面会提前读取已保存的标签页，在解析逐行文本之前抑制 Text 渲染；主题也在这时恢复，初始化不会抢焦点到隐藏的文本行。不会删除文本或源码，切回 Text 后仍可过滤、折叠和跳转。带 `#L行号` 的链接优先打开 Text；`--no-text-view` 报告仍默认打开 Timeline。

内嵌 **Timeline JSON 达到 1 MiB** 时，首次打开时间轴还会**分阶段准备**，显示读取数据、准备列、构建内联/未跟踪帧、索引任务轨道、绘制等状态。阈值按 JSON 字符数判断，不是 HTML 文件体积或 trace 行数；小报告、已经初始化完成的时间轴仍走同步路径。

![可取消的 Timeline 准备阶段](img/tl_loading.png)

截图暂停了真实 sample 的第一个准备阶段，不表示时间轴已经可用。点击 **Back to Text** 或按 **Escape**，回到之前的 Text 滚动位置并聚焦 Text 标签；切到 Text/Compare 也会取消。取消不保留半成品，再打开重新准备；完整模型才会缓存。Alt+点击文本行会等准备完成后再选中目标，取消后的请求不会稍后抢回视图。失败时显示安全转义的错误信息和返回按钮。原生按钮支持 Enter/Space，时间轴快捷键尚未注册时也可操作。

准备仍在**主线程**执行。新报告将内联/未跟踪帧的扫描、深层展开、列复制和填充，以及任务轨道的分组、排序拆成协作式批次；已按时间/原始索引排序的行不再重排，无序长行使用分块排序及归并。分批不会省略调用、改变合成帧或将尚未完成的画布显示出来；取消后仍从完整的原始数据重建。8 ms 是协作式工作预算而非硬上限：JSON 解析、分配、单个原生操作、样式/布局和 GC 仍可能阻塞。状态已显示、能取消，**不等于画布已经就绪**；更细的批次也可能增加总准备时间。这个机制不决定 Text 是否窗口化，也不限制内存。旧报告需重新生成才能使用，复现与对照见 [Timeline 准备实测](performance-timeline-preparation.md)。

默认单文件逐段写出 UTF-8，成功后原子发布，失败保留旧文件。其目标必须为普通文件（非 `/dev/null`、FIFO 或目录），上级目录必须可写；保留已有权限和输出符号链接，旧 `generate_html()` 字符串 API 不变。显式 `--report-mode sidecar` 发布独立目录，按需传输 Text。可选 `--timeline --report-mode auto --sidecar-threshold BYTES --output DIRECTORY` 仅在完整 HTML 未压缩 UTF-8 字节数严格超过显式阈值时切换，否则在该目录保留离线 `index.html`。该格式选择阈值没有默认值，与 Text renderer 的选择无关。CLI 会输出判断结果，两种结果均可用 `fgview DIRECTORY` 打开，目录模式的 `fgreport --open` 前台服务至 Ctrl+C。配置、安全更新及临时磁盘要求见[查看器指南](viewer.cn.md)。生成阶段仍解析完整 trace，见[生成实测](design.md#83-分段写出的生成阶段内存2026-11-10)，带内核符号流水线的峰值 RSS 几乎不变。

CPU 轨道的运行区间收集、稳定排序、边界裁剪、列填充及中断根扫描也已分批。相同起点的原始顺序、嵌套中断和完整 CPU 数据保持不变，可在这些阶段取消后重新打开。它主要改善连续阻塞与取消响应；乱序长历史的总准备时间可能增加，不保证报告更快打开。见 [CPU 准备实测与取舍](performance-cpu-preparation.md)。

任务轨道分组直接遍历调用 ID 区间，不再为普通/内联视图复制整段 ID 数组；合成帧筛选也按批次执行。完整切片、轨道成员和原有排序均保留，不增加按钮或改变展示。受控大数据测试中的总准备时间下降，但部分阶段仍可能因分配、原生操作和 GC 出现较长阻塞，也不是内存上限或所有报告都会加速；详见 [轨道分组实测](performance-timeline-preparation.md#track-identity-ranges-november-18-follow-up)。旧报告需要重新生成。

### 渲染器与交互细节

Text / Timeline（以及启用时的 Compare）标签栏在正文滚动时固定在页面顶部，
Text 工具栏位于其下方，无需回到页首即可切换视图。往返保留 Text 的纵向/横向阅读位置，
以及 Timeline 的选择、时间范围和筛选；跳行仍会定位到目标记录。旧 HTML 需重新生成。
切换与悬浮提示的实现、验证和性能边界见[视图往返说明](performance-view-roundtrip.md)。

Timeline 的 Tools 与紧凑布局 Notes 在短窗口中会自动限高或向上展开，内容在面板内
滚动，不必滚动整页来寻找底部按钮。面板保持在粘性标签栏之上，配色及操作入口不变；
可见窗口变化时重新定位。重新打开 Tools 保留内部阅读位置，焦点落在当前可见的可用控件；
只有说明文字时聚焦面板，不跳回屏幕外的筛选框。菜单内的方向键、Home / End 和翻页键
不会移动下方时间轴，输入框和下拉框仍保留原生键盘操作。旧 HTML 需重新生成。
见[菜单定位与验证边界](toolbar-overlays.md)。

Timeline 的 Help 在普通和全屏模式下都按可视窗口定位。短屏滚动后仍可打开，
内容在面板内滚动，关闭时保留时间范围、选择和原阅读位置。旧报告需重新生成，
详见[短窗口全屏说明与验证](fullscreen-short-viewports.md)。

紧凑 Timeline 的查找区按输入、跳转按钮和完整计数的宽度换行，避免短横屏窗口中
“下一个”被全屏按钮覆盖。原有按钮、查询语义和触屏目标尺寸不变；旧报告需重新
生成。实现和验证范围见[查找工具栏说明](search-toolbar.md)。

在 Text 展开源码后切回 Timeline，会保留源码面板和阅读位置，不卸载正文。
鼠标拖选的文字会在 Text 隐藏期间暂存，返回时恢复；空光标选区不保留，避免浏览器
反复扫描隐藏正文，导致 Timeline 的 slice 高亮和悬浮提示迟滞。输入框的编辑选区不受影响。

包含 trace event 时，Text 工具栏上的 **Events: shown / hidden**（手机端在 **More** 中）可隐藏事件及任务切换
提示行，函数调用、丢失警告和原始数据不变。设置会记住；明确跳转到隐藏事件时自动
恢复显示。完整 Text 只更新事件行，不重新处理无关的已展开源码；单文件报告首次
切换也不会为此构建完整的分析/折叠模型。按钮获得焦点后可用
Enter / 空格激活；链接、表单控件及可编辑内容保留自身的键盘操作，不再误触发 Text
行导航快捷键。旧报告需要重新生成才能获得这些修复。
窗口化筛选准备期间切换 Events 会保留待应用条件，复用已算好的完整命中集合；取消、
排序变更或 Full Text 交接后不会被旧显隐重试覆盖。见[筛选交互说明](windowed-filter-transactions.md#event-visibility-while-filtering)。
验证方式及性能边界见[事件显隐优化说明](performance-text-events.md)。
大单文件会复用浏览器精确测得的事件显示/隐藏宽度，避免每次切换都重测全部块；
筛选、折叠或布局改变后仍按需重测，不截断长内容。见[宽度复用实测与边界](performance-text-event-widths.md)。

报告启用筛选且包含可识别的事件名时，点击 Text 工具栏的 **Event type**（手机端在 **More** 中），
即可按记录数浏览事件类型，勾选一个或多个类型后点击 **Apply**。类型之间是 OR，可以和 CPU、PID
等条件组合；再次打开可修改选择，取消全部勾选再应用则移除类型筛选。若事件之前被隐藏，选中类型会恢复事件显示。
计数基于当前报告的全部具名事件行，不随显示筛选、折叠或滚动变化，也不把任务切换提示行算成额外的事件。
这是 Text 与 Timeline 的共享行筛选，不是单纯隐藏事件；要恢复完整调用视图，可清除筛选。

至少 4,096 行的单文件报告在首次打开 Text 时显示短暂的 **Preparing trace text…**，
避免浏览器在解析期间反复绘制增长中的正文；完成后仍保留全部原始行，不自动切换
窗口化显示。完整初始化与内存仍有开销，见[大单文件启动说明](performance-text-startup.md)。

Text 跳行统一处理键盘、`#L<n>` 和 Timeline → Text 的定位请求。连续操作只采用最新
目标，离开 Text 或按 Escape 会取消待完成定位，旧加载或延迟滚动不会把焦点拉回。
完整 renderer 中已挂载的行仍同步响应。新生成的分块 sidecar 达到 65,536 条记录
或 64 MiB Text 正文时默认使用 **Windowed Text**；未达到阈值也可点击同名按钮
或加 `?text=windowed` 启用。窗口最多挂载 160 条 trace 行，筛选、折叠和重排依然
使用完整记录；整篇浏览器操作使用 **Full Text** 或 `?text=full`。同一个 Text 工具栏按钮
会在 **Full Text** / **Windowed Text** 之间切换，原位保留筛选、排序和阅读位置。
任务分组时，工具栏下方固定当前视口对应的任务提示，跨窗口淘汰和横向滚动不丢失
上下文；标题行数仍是完整任务组的数量，不是筛选命中数。时间/耗时排序不显示该提示。
用法与限制见[窗口化说明](performance-text-window.md)，旧报告需重新生成。
窗口化筛选在排序、远端块加载及校验完成前保留上一份完整结果和等待状态；取消会
停止后续重建，迟到响应不会覆盖原窗口。失败可重新 Apply，不把取消当成无匹配。
匹配和行准备进度显示在 Text 现有提示区；取消会清除旧提示，不增加工具栏控件。
见[筛选准备与取消](windowed-filter-transactions.md)。
内部按行取块能力与验证边界见[按行读取与定位](performance-text-rows.md)。旧报告需重新生成。

窗口模式会复用未改变的完整耗时排列与导航索引，减少折叠/筛选后重建的重复工作；
滚动反馈不再打断进行中的重建。全量模型计算和分散 HTML 解析仍可能卡顿，见
[两种真实 trace 的三轮交互对照](performance-text-rebuild.md)。

重建还复用任务/耗时排列中的原始记录 ordinal，在构造可见序列时同时计算高度；
无筛选时，折叠状态复用完整范围索引，只在范围内修正 entry 可见性，随后按原始
ordinal 读取临时掩码；有筛选时保留逐匹配记录的祖先判断。嵌套折叠、原始行号和
源码配对不变。ordinal 数组最多另增每行 8 字节；范围掩码按次增加每行 1 字节，
无匹配折叠范围时不分配。完整模型处理仍可能阻塞，见[折叠范围实测](performance-text-fold-visibility.md)
及[前一阶段的热点对照](performance-text-geometry.md)。

窗口重建一次提交完整二进制导航掩码，全部验证后才发布状态；未改变的项不再逐行
查 Set/Map。已挂载行的本地投影和完整重排校验保留。私有导航缓存与每次临时输入
各增加每行 1 字节，和折叠掩码、ordinal 数组另计。见[导航实测与限制](performance-text-navigation-visibility.md)，
冷读取和同步全量处理仍可能阻塞。

窗口耗时排列缓存未命中且完整记录超过 16,384 条时，分批稳定排序数字位置，批间
让出主线程；准备时保留旧窗口并显示进度，完成后才提交完整排列。新重建、离开
Text、改变宽度或 Full Text 会取消过期排序；回到同宽 Text 也会恢复请求的排列。
失败可 Retry，Full Text 失败仍可重试排序或完整加载。小输入和非有限耗时仍用
原生排序。额外临时 typed buffers 共 `16 × N` 字节（输出另计），并非总内存上限；
完整模型和分散 DOM 解析仍可能阻塞。见[协作式排序及测量](performance-text-cooperative-ranking.md)。

若耗时排序已完成、仅等待行块，切换 Events 或重试加载会复用完整排列，不必再次
全量排序；仅保留一份待提交排列，方向或完整顺序 plan 改变仍需重算。不会复用
被中断的排序或省略记录，但会额外保留全量数组。见[完整待提交排序复用](performance-text-prepared-ranking.md)。

窗口重建还会避免逐行临时键值对和冗余任务边界索引；完整行号、排列及源码校验
保留，隐藏任务和 gap 的显示语义不变。无需新增参数，也不保证总内存上限；
见[重建分配实测与限制](performance-text-rebuild-allocation.md)。

窗口排序后需要的多行若属于同一个 HTML 网络资源，会合并读取，避免小缓存反复淘汰
同一资源而重复下载、校验和解码；显示顺序不变，所需绘制块仍逐行完整校验。
无需新增参数；用法、实测和仍有的解析开销见[分散窗口读取](performance-text-block-locality.md)。

以下离屏布局和完整分块交付描述的是**默认完整 renderer**；前述显式窗口模式使用
另一条挂载路径，两者的首次加载范围和 DOM 规模不能混为一谈。

新分块 sidecar Text 在浏览器支持 `content-visibility`、内在块尺寸和 `:has()` 时跳过离屏布局。完整行与分析模型仍保留；选中/聚焦块及已展开源码正常布局，过滤、折叠和重排会更新离屏占位估算。已访问块在内容变化或窄/宽屏切换时清除旧尺寸，避免留下空白尾部。该模式下远距离跳行立即到达，避免布局变化导致平滑滚动目标漂移；近距离导航仍平滑。不支持的浏览器和打印使用完整布局，遇到更长行时横向范围可能增长。这减少不必要的离屏渲染，不减少 DOM/模型记录，也不保证内存上限；旧报告需重新生成。

内嵌完整 Text 达到 **4,096 行**（含头部/注释）时，也会自动使用上述浏览器离屏渲染机制，减少 Timeline → Text 反复切换的重绘；纯 Text 报告同样适用，无需新增参数。内嵌模式额外批量测量各块的真实 trace 行宽，保留尚未滚到的长行所需的横向范围，而不是只按当前可见块定宽。过滤、折叠、重排及窄/宽屏字体变化会刷新缓存，普通视图往返不重新测量；展开源码仍正常参与布局。首次初始化/尺寸刷新仍可能昂贵，完整 DOM、参数、源码、选区、查找和打印均保留；这不是按需下载或窗口化，也不改变 single/sidecar 的输出选择阈值。实测与复现命令见[视图往返说明](performance-view-roundtrip.md)。

新生成的大型 sidecar Text（超过 4,096 条原始记录，包括表头）采用每块最多 4,096 条的网络资源，不再先下载一个完整 `text.html` 再开始准备。每块保留完整行/源码占位及原始顺序，逐块校验、显示加载进度并支持取消/重试；HTML 资源缓存独立限制为最多 4 块、合计 16 MiB 已校验 UTF-8 字节，超大单块可加载但不缓存。取消会丢弃未挂载节点，重入可复用仍在缓存的块，被淘汰的块需要重读。**当前仍准备全部记录后完整挂载，不是视口窗口化，完整 DOM/模型内存没有上限。** 小型/旧 sidecar 保留完整 `text.html` 路径；single 和 auto 未超字节阈值时不使用这些外部块。旧报告需重新生成。

sidecar 中至少 1 MiB 的资源由最多两个按需启动、可复用的 Worker 执行 SHA-256 校验，原始字节通过转移交还主线程后才解码。浏览器不支持时仍进行完整的主线程校验；Worker 运行失败会拒绝池内活动校验任务，不缓存未校验数据，重试改用主线程。池大小不代表待处理资源或总内存上限。Text 最多预取下一块，让下载/校验与当前块解析重叠，不提前加载整个报告。默认单文件、auto 阈值和完整分析范围不变；实测见[并行校验](performance-checksum-workers.md)及先前的 [Text 交付优化](performance-text-delivery.md)。旧报告需重新生成。

**raw 采集文件**：自动识别 trace-cmd 二进制容器：`funcgraph trace.dat --timeline --output trace.html`。原生依赖、固定子模块、buffer 选择及边界见 [raw 输入文档](raw-input.cn.md)；不支持独立 trace_pipe_raw 裸页。

报告加载：普通报告仍为离线单文件。大报告可运行 `funcgraph TRACE --timeline --report-mode sidecar --output REPORT_DIRECTORY`，再用 `fgview REPORT_DIRECTORY` 打开。默认 Timeline 不挂载 Text 行；Compare 和完整 Text 过滤索引按需读取。首次进入 Text 时，窗口模式读取完整索引，只加载当前窗口所需的行；完整模式则在文档外分批准备全部行，最终布局仍可能阻塞。保存的 Text 偏好和行号锚点优先于初始 Timeline。sidecar 源码正文按最多 64 条记录分块读取，支持校验、进度、重试和取消；源码缓存最多 8 块、合计 16 MiB 已校验 UTF-8 JSON，不是整个报告的内存上限。已解析悬停位置不请求源码正文，单文件源码仍内嵌。可选 `--report-mode auto --sidecar-threshold BYTES` 仅在完整 HTML 严格超过显式字节阈值时选择 sidecar。共享、更新和错误恢复见[查看器指南](viewer.cn.md)。

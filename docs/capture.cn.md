# 统一采集入口：fgcapture

[English](capture.md) · [安装](../README.cn.md#安装) · [命令行参考](cli.cn.md#fgcapture)

安装后的 `fgcapture` 支持内核文本、二进制、仅用户态和混合采集。目标机没装 FuncGraph 时，可以用
[独立脚本 `fgcapture.sh`](../README.cn.md#目标机没装-funcgraph用-fgcapturesh)录内核文本；它需要 Bash 和 `flock` 等 Linux 命令，不需要 Python。
脚本收到 `--user` 或 `--mixed` 时则会转交 Python 版采集器。
不再需要为常规混合采集手工拼接 uftrace 的时钟、调用点、参数、调度和生命周期选项。

手里已有记录？[直接打开，不用再采集](../README.cn.md#已有记录直接生成报告)。
暂时没记录？[重放仓库样例，不需要采集权限](examples.cn.md#离线复现)。

[录一段内核函数图](#案例三不重新编译应用只跟踪内核) · [录一段调度 `.dat`](raw-input.cn.md#采集新记录) · [试用用户态／混合采集](#最短流程) · [跟踪正在运行进程的内核调用](#跟踪正在运行的进程的线程) ·
[同时录制函数和事件](#函数调用与额外事件一起采集) · [采集失败后恢复](#采集报错后核对保存了什么)

## 先决定要采集什么

先想清楚报告要回答的问题。换查看器或预设可以显示已有数据，但不能补回没录到的事件、参数或调用。

| 想回答什么 | 怎么采集 | 短录时先核对什么 |
| --- | --- | --- |
| 任务何时被换出、唤醒、重新上 CPU？ | 用 `fgcapture --raw` [只录调度](raw-input.cn.md#采集新记录)，不用函数图。 | 在 Timeline 找到任务，用 `sched_switch` 核对换出和恢复；`sched_waking` 是唤醒请求，有匹配的 `sched_wakeup` 才能定位可运行边界。 |
| 等待前后内核在做什么？ | 用 [`fgcapture --kernel --sched`](#案例三不重新编译应用只跟踪内核) 录文本函数图和调度事件。需要 KernelShark 能直接打开的容器时，改用 `fgcapture --raw --function-graph`，先查[独立实例的函数图要求](raw-input.cn.md#采集新记录)。 | 核对同一段时间里既有函数调用，又有调度事件。只有调度事件的记录没有函数切片是正常的。 |
| 同一次运行中，哪个应用函数进了内核？ | 选[混合采集](#混合采集)。不需要内核调用时，改用[用户态采集](#用户态采集)。应用和要跟踪的库需插桩并保留调试信息。 | 找一个已知的应用函数；混合采集还要核对是否关联到了内核调用。默认的 syscall 函数根和深度不会覆盖所有内核调用。 |
| 某次调用的参数或返回值是什么？ | 选能录到该调用的模式，保留目标环境支持的参数／返回值采集选项，同时保存匹配的内核或应用调试文件，供后续解析类型和源码。 | 在已知调用上确认字段确实存在。开启内核选项或 uftrace 自动采集，不等于每个字段都录到了。 |

正式长录前，先短录一次实际操作。打开报告，确认预期的任务、调用和事件类型；再到 **Text** 核对相关区间的原始行和丢失记录提示。证据不足时先[检查实际录到了什么](guide.cn.md#核对采集证据)，不要直接延长采集。在 **Wait chain** 中，`not recorded` 表示未知，不是零。

## 选择安装包与采集模式

**只采集内核数据？** 已有 `fgcapture` 时，不必安装或检查 uftrace。选[内核文本例子](#案例三不重新编译应用只跟踪内核)，或按 [raw 采集说明](raw-input.cn.md#采集新记录)录制二进制 `.dat`。以下平台 wheel 安装步骤用于用户态／混合采集及导入 uftrace 目录。

从 GitHub Release 下载与**运行 uftrace 的机器**架构匹配的 wheel：录制时看采集机，
导入 uftrace 目录时看分析机。通过本地文件安装，本项目不发布到 PyPI。先按[安装说明](../README.cn.md#安装)创建并激活虚拟环境，再在 wheel 下载目录中运行下列命令。将 `<version>` 和 `<arch>` 替换为已下载文件的版本和架构
（`x86_64` 或 `aarch64`）：

```bash
uname -sm
python3 -m pip install './funcgraph-<version>-py3-none-linux_<arch>.whl'
fgcapture --help
fguftrace --version
```

| 安装包 / 场景 | 选择与依赖 |
| --- | --- |
| x86_64 Linux 采集机 | `linux_x86_64.whl`，内含带补丁的 uftrace 和五种 libmcount |
| ARM64 Linux 采集机 | `linux_aarch64.whl`，同样内含采集程序和库 |
| Python-only wheel / 源码包 | 不含编译后的 uftrace；用户 / 混合采集需另行构建或提供带补丁的版本 |
| 只读取已导出的 JSONL | 不需要 uftrace；只解析调用关系也不要求 vmlinux。见[导出与传输步骤](uftrace.cn.md#把记录交给没有-uftrace-的分析机)。 |

原生 wheel 不是完全静态程序；Ubuntu 上需要 `libtraceevent1`、`libelf1`、`libdw1`、
`liblzma5`、`libstdc++6` 和兼容 glibc。详细要求见
[安装与架构说明](uftrace.cn.md#安装和选择采集程序)。`[all]` 安装 Python 可选依赖，
不是采集所必需的，也不会安装系统共享库。如果 `pip install` 成功但 `fguftrace --version`
报缺少 `.so`，请检查报错指定的系统库；重装 `[all]` 不会解决。

| 想观察什么 | 命令入口 | 采集要求 | 输出 |
| --- | --- | --- | --- |
| 已有程序的内核调用，不重新编译程序 | `sudo "$(command -v fgcapture)" --kernel ... -- CMD` | Linux、root、Bash、tracefs；不需要 uftrace | 文本文件 |
| 全系统调度，或想在 KernelShark 中查看的内核调用 | [`fgcapture --raw`](raw-input.cn.md#采集新记录) | Linux、root、`trace-cmd`、tracefs 实例；录内核函数图还需要实例级函数图控制项 | 原始 trace-cmd `.dat` |
| 应用及已插桩库的用户函数 | `fgcapture --user ... -- CMD` | 带补丁的 uftrace、插桩及调试信息；无需 root / tracefs | uftrace 目录 |
| 同次运行的用户函数、内核调用及生命周期 | `sudo "$(command -v fgcapture)" --mixed ... -- CMD` | 用户模式要求，加 root 和空闲专用 tracefs | uftrace 目录及旁边的恢复证据 |

`fgcapture`、`fguftrace` 和 `funcgraph --uftrace DIR` 优先使用内置采集程序及配套库；
`--uftrace-bin PATH` 仅为手动覆盖。下面的用户态／混合示例从 FuncGraph 仓库根目录执行；只安装
wheel 时先取得本仓库的 `samples/demo_mixed.c`，wheel 不会向当前目录生成样例源码。

## 最短流程

这是用户态／混合采集的入门练习。先[安装采集工具](#选择安装包与采集模式)，再在仓库根目录编译示例。只想看应用自己的
函数，选[用户态采集](#用户态采集)；只有确实要观察同一次运行的内核调用时，才选
[混合采集](#混合采集)。两条路线不需要都跑。

### 编译并准备输入

```bash
case "$(uname -m)" in
    x86_64) instrumentation=-pg ;;
    aarch64|arm64) instrumentation=-fpatchable-function-entry=2 ;;
    *) printf 'This example covers x86_64 and ARM64 only\n' >&2; exit 1 ;;
esac
cc "$instrumentation" -g -O0 -fno-omit-frame-pointer -o demo_mixed samples/demo_mixed.c
printf 'FuncGraph demo\n' > demo-input.txt
```

`demo_mixed` 不会创建输出文件。两条路线都先用 `: > demo-output.txt` 创建或清空它，
避免重跑时留下旧数据。每次采集都用新的 `-o` 目录名；采集目录及旁边的 `.fgcapture`
目录都不能已存在。
如果之后要把源码和记录移到另一台机器，可[在编译时准备可搬迁的源码路径](uftrace.cn.md#采集前准备可搬迁的源码路径)。

### 用户态采集

先[编译并准备输入](#编译并准备输入)。普通用户即可运行，不访问 tracefs。按顺序执行，
看到报错先停下来检查：

```bash
: > demo-output.txt
fgcapture --user -o user.data -- ./demo_mixed demo-input.txt demo-output.txt
cmp demo-input.txt demo-output.txt
funcgraph --no-config --uftrace user.data --timeline --enable-fold --filter \
    --user-src "$PWD" --output user.html
```

`cmp` 无输出且退出码为 0，表示文件复制成功。用浏览器打开 `user.html`，在 **Timeline**
搜索 `dispatch_datagram`，确认调用也已录到。到这里即可，不需要执行混合采集。

### 混合采集

先[编译并准备输入](#编译并准备输入)。仅在有 root 权限、tracefs 空闲的专用测试机执行；
不在共享或生产主机上试跑。仅采集命令需要 `sudo`，文件核对与报告生成用普通用户：

```bash
: > demo-output.txt
sudo "$(command -v fgcapture)" --mixed -o mixed.data -- ./demo_mixed demo-input.txt demo-output.txt
cmp demo-input.txt demo-output.txt
funcgraph --no-config --uftrace mixed.data --timeline --enable-fold --filter \
    --user-src "$PWD" --output mixed.html
```

成功后打开 `mixed.html`；生成这个基础报告不需要 `vmlinux`。若采集失败，先看终端
报错，保留已有的 `mixed.data` 及 `mixed.data.fgcapture/`，再[核对 tracefs 恢复结果](#核对混合采集的恢复结果)。如果是 tracefs 正在使用，不要清除别人的设置；
见[状态保护与限制](#状态保护与限制)。

用户源码根要对应**导出记录中的路径**，不是固定指向源码文件的父目录。本例记录的是
`samples/demo_mixed.c`，所以在仓库根目录使用 `--user-src "$PWD"`；传 `samples`
会错误查找 `samples/samples/demo_mixed.c`。即使编译时传绝对路径，uftrace 也可能
将它保存为相对路径。已有 `sample_mixed.jsonl` 中的路径是 `demo_mixed.c`，重建它时
则继续用 `--user-src samples`。绝对记录路径必须位于允许的源码根内；复制目录不会
自动重写它们。最终以 JSONL 的 `source.file` / 调用点源码路径为准。

## 案例一：从用户态文件复制到 UDP 调用

最短流程中的程序同时包含文件复制和 UDP 回环，能展示多层用户调用：

```text
main → run_round → transfer_file → read_block / write_block
                 → exchange_loopback → send_frame → dispatch_datagram → sendto
                                     → receive_frame → recvfrom
```

如果已完成[用户态采集](#用户态采集)，可直接打开 `user.html`。要保存可搬运的文本导出：

```bash
fguftrace dump --fgraph --srcline -d user.data > user.jsonl
```

打开 `user.html`，在 Timeline 查找 `dispatch_datagram`：详情应能展示 `fd`、`buffer`、
`length`、`peer`、`peer_size` 五个参数，调用点为 `send_frame+0x…/0x…`，而不是把
被调函数入口当作调用点。参数名来自可用的用户 DWARF / 采集规格，不是内核 BTF。
选中两次 `receive_frame`，应看到不同调用行；第二次非阻塞接收预期返回 `-1`，
`errno` 为 `EAGAIN`，不代表整个示例失败。`void`、无参或无法解码的 ABI 不会凭空补值。
打开 Text 的源码行，或详情中的源码片段，检查用户态路径没有链接到内核仓库。

## 案例二：同次运行的 exec → 用户态 → 内核态 → exit

先完成编译和输入准备。在空闲的专用 VM 上选择较小的内核范围：

```bash
case "$(uname -m)" in
    x86_64) syscall_prefix=__x64_sys ;;
    aarch64|arm64) syscall_prefix=__arm64_sys ;;
    *) printf '本示例只覆盖 x86_64 / ARM64\n' >&2; exit 1 ;;
esac
: > demo-output.txt
sudo "$(command -v fgcapture)" --mixed --kernel-depth 4 \
    -g "${syscall_prefix}_sendto,${syscall_prefix}_recvfrom,do_execveat_common,do_exit" \
    -o mixed-example.data -- ./demo_mixed demo-input.txt demo-output.txt
cmp demo-input.txt demo-output.txt
```

这是有意限定的网络 / exec / exit 案例；文件复制仍会执行，但未选入的内核 I/O 函数
不会补画。函数名需存在于目标内核的 `available_filter_functions` 中；内核版本可能
改变名称。若不用 `-g`，封装默认选择本机架构 syscall 根和 8 层深度，而非全内核函数。

无需匹配内核镜像即可先查看结构：

```bash
funcgraph --no-config --uftrace mixed-example.data --timeline --enable-fold --filter \
    --user-src "$PWD" --output mixed-example.html
fguftrace dump --fgraph --srcline -d mixed-example.data > mixed-example.jsonl
```

Timeline 中依次核对：**Fit trace** 覆盖整个已记录时间范围；**Tools → Exec / exit**
列出实际生命周期事件；用户 / 内核分界线位于匹配的 syscall 顶边；**Call site**
使用符号加偏移；调度、唤醒和未配对调用按实际记录展示。不要求 `main` 与 CPU 上
任务开始时间相同，也不把缺失端点补齐。
如果没有采集环境，可先[用离线样例练习核对这些边界](examples.cn.md#区分生命周期事件与函数耗时)。

需要内核参数名 / 位宽、返回类型和可点击源码时，分别配置两种源码。以下为已验证
QEMU 镜像的值；其它环境必须替换为**采集时运行的内核**对应镜像、源码和提交：

```bash
KERNEL_SRC=/vol_1t/Qemu/linux
VMLINUX="$KERNEL_SRC/x86_64/vmlinux"
KERNEL_REV=7475ea8b58616b33c04afb976cf0fbaad9dd63fb
funcgraph --no-config --uftrace mixed-example.data --timeline --enable-fold --filter --fast \
    --user-src "$PWD" --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" \
    --source-rev "$KERNEL_REV" --source-browser github --source-browser-rev "$KERNEL_REV" \
    --func-links --highlight-code --output mixed-source.html
```

用户源码仍由 `--user-src` 提供，内核网页版本也不使用 `master` / `latest`。
`--fast` 使用 `[all]` 已安装的 pyelftools，避免大量调用点逐个经过 shell 解析的等待。
BTF 只在存在匹配类型及已记录参数时修正内核参数，不恢复未采集的字节。
更完整的真实结果及状态恢复核对见 [采集验收记录](capture-validation.md)；
真实业务依赖库案例见 [pigz + zlib](pigz.cn.md)。

## 案例三：不重新编译应用，只跟踪内核

激活已安装 FuncGraph 的虚拟环境，在普通用户可写的本地目录中用 Bash 运行。不需要仓库源码、uftrace 或 `vmlinux`。只在 Linux 专用测试机上、确认顶层 tracefs 无人使用后试录。采集及 `--` 后的 `dd` 以 root 运行，生成报告不需要 root。

```bash
(
  set -e
  capture=$(command -v fgcapture)
  work=$(mktemp -d "$PWD/funcgraph-kernel.XXXXXX")
  printf 'Capture directory: %s\n' "$work"
  printf 'FuncGraph demo\n' > "$work/input.txt"
  sudo "$capture" --kernel --sched -g vfs_read -o "$work/kernel.txt" \
      -- dd if="$work/input.txt" of=/dev/null bs=4096 count=1
  funcgraph --no-config --timeline --enable-fold --filter --report-mode single \
      --output "$work/kernel.html" "$work/kernel.txt"
  printf 'Report: %s\n' "$work/kernel.html"
)
```

1. 先看终端里 `fgcapture: command exited with 0`，并确认没有空记录或丢事件警告。生成了 HTML 不代表工作负载执行成功，也不代表采集完整。
2. 打开最后 `Report:` 行指向的 `kernel.html`，在 **Timeline → Find function** 搜索 `^vfs_read$`，点一条匹配检查任务是不是 `dd`。也可在 **Text** 查找对应的 `vfs_read(` 原始行。本例不会录到 `dd` 的用户态调用；调度事件也不一定都属于 `dd`。
3. 采集被拒绝、`vfs_read` 不可跟踪或没有匹配时，保留 `Capture directory:` 里的文件，按[采集失败排查](#采集报错后核对保存了什么)先查终端和原始记录。不能在这台机器上采集时，[离线重放仓库样例](examples.cn.md#离线复现)。

`kernel.txt` 是可在分析机重放的 ftrace 文本，不是 KernelShark 的 `.dat`，也不是传给 `--uftrace` 的目录。

要解析内核类型及源码，使用与采集匹配的内核镜像和源码树，见[源码与类型选项](guide.cn.md#核对源码和类型)。

## 跟踪正在运行的进程的线程

在采集机上，把目标进程的 PID 赋给 `PID`，再列出它的线程。如果程序运行在容器里，
请使用采集机上看到的 PID，而不是容器内的 PID：

```bash
ps -L -p "$PID" -o pid,tid,comm
```

对文本内核模式 `fgcapture --kernel`，`-p` 接收的是 **TID 列**的值：只传进程 PID
通常只会选中主线程。例如，目标工作线程的 TID 是 `23456` 时用 `-p 23456`；也可以运行下面的 Bash 命令，
用逗号分隔的当前线程列表做一次短采集。查找失败或列表为空时停止，不会意外扩大采集范围。

```bash
(
    set -o pipefail
    : "${PID:?Set PID to the process ID on the capture host}"
    if ! TIDS=$(
        ps -L -p "$PID" -o tid= | awk 'NF { printf "%s%s", sep, $1; sep="," }'
    ) || [ -z "$TIDS" ]; then
        printf 'Cannot list threads for PID %s\n' "$PID" >&2
        exit 1
    fi
    sudo "$(command -v fgcapture)" --kernel -p "$TIDS" -d 0.3 -o workers.txt
)
```

这是采集前的线程快照，不保证包含之后新建的线程。`-p` 只过滤函数调用，不自动过滤
调度事件或 `-e` 添加的事件；这里没传 `--sched`，不会启用默认调度事件组合。用以下命令转换：

```bash
funcgraph --no-config workers.txt --timeline --output workers.html
```

在 **Timeline → Tools → Tasks** 的 **Find** 中输入 TID，核对结果中的 PID 和调用数。
没找到线程时，先确认它在采集窗口内确实执行了可跟踪的内核函数，再检查有没有丢事件。

## 函数调用与额外事件一起采集

`-e / --event` 可重复指定 `SYSTEM:EVENT`；也支持整个事件系统和加引号的 `* / ?`
通配符。例如，同时抓取目标 vCPU 线程的全部可跟踪内核函数、调度和 KVM 事件：

```bash
sudo "$(command -v fgcapture)" --kernel --sched -p "${VCPU_TIDS:?Set VCPU_TIDS to the host vCPU TIDs}" \
    -e 'kvm:*' -d 0.3 -b 32768 -o host-kvm.txt &&
funcgraph --no-config host-kvm.txt --timeline --enable-fold --filter --output host-kvm.html
```

用[线程列表](#跟踪正在运行的进程的线程)找出目标 Host 的 vCPU 工作线程，将选中的 TID
用逗号连接后赋给 `VCPU_TIDS`。这里没有 `-g / -n`，不按函数名筛选；
并不意味着能记录不可跟踪、内联的函数或 QEMU 用户态。仍需检查内核深度限制及丢失计数。
`-p` 只限定函数跟踪，**不会自动过滤额外事件或调度事件**；全 Host 事件可能很多，先用短窗口。
同一 tracefs buffer 下的事件与函数共用采集时钟，报告头记录实际时钟。

也可以只增加特定事件：`-e kvm:kvm_entry -e kvm:kvm_exit`。重复或重叠选择会去重；
无效或没有匹配项的选择会在采集前报错，不静默遗漏。指定事件的旧过滤条件会暂时清除，
其 enable / filter 配置随采集成功、失败或中断恢复；`--keep` 仍表示保留配置。

混合模式同样支持 `-e`，例如 `--mixed -e kvm:kvm_entry`。它不会改变默认的 syscall
函数根或 8 层深度；需要更多内核调用时，显式设置 `-g '.*'` 和合适的 `--kernel-depth`。
`--no-sched` 只关闭默认调度组合，显式 `-e sched:sched_switch` 仍会采集。
纯用户模式不支持内核 `--event`。额外事件至少保留在 Text；Timeline 只对已支持的事件类型
做语义分析，不把任意事件伪造成函数调用。

Text 顶部的 **Events: shown / hidden** 按钮只切换事件行的显示，保留函数、丢失警告和
原始行号，不改变筛选条件、Timeline 或导出数据。设置会记住；从 Timeline 明确跳转到
某个被隐藏的事件时，会自动恢复事件显示，保证原始证据仍可到达。单文件、sidecar 和
实验性 Windowed Text 使用相同规则。
按钮支持 Enter 和空格键。完整 Text 切换事件时只更新事件行，不重新处理无关的
已展开源码或其待完成加载。

## 默认行为

- 纯内核：原有 `-d/-p/-g/-n/--calibrate/--keep` 等选项仍交给 `fgcapture.sh`。
  `funcgraph-args` 与 retval、retaddr 一样，只要内核提供该选项就默认开启；不探测
  参数格式化耗时、不自动关闭其他选项，也不强制限定函数或进程范围。
  不支持的选项提示后跳过；`--args` 保留为显式开启，`--no-args` 仅关闭参数。
  实际输出字段仍取决于内核，采集结束默认恢复原 tracefs 设置。
- 用户态：自动启用 `--auto-args`、DWARF 源码、用户调用点和 `mono` 时钟。
  ARM64 自动增加 `-P .`；程序及希望跟踪的库仍需正确插桩、保留调试信息。
- 混合：保持同一时钟，包含用户函数之外的内核启动 / 退出阶段，启用可用的内核 args、
  retval、retaddr，记录调度事件和 `sched_process_exec` / `sched_process_exit`。
  默认只跟踪对应架构 syscall 根下最多 **8 层**内核调用，16 MiB/CPU，避免无意间
  采集数百万内核调用。完整时间覆盖不等于记录所有内核函数，缺失或被深度限制的调用不补造。
  exec 观测点是映像安装，exit 是线程正在退出，不是最终回收。
- 原生 perf 调度流默认关闭，避免和混合模式的内核 tracepoint 重复。
  用户模式可用 `--sched` 开启 perf 来源；混合模式的 `--no-sched` 仅关闭三类调度事件，
  保留 exec/exit。不同于直接使用上游 `uftrace --no-sched` 的语义。

## 常用调整

| 参数 | 用户 / 混合模式作用 |
| --- | --- |
| `-o DIR` | 新采集目录；已有目录拒绝覆盖 |
| `--no-args` | 关闭自动用户参数 / 返回值采集；混合模式还关闭内核 args，不关闭内核 retval / retaddr |
| `-A SPEC` / `-R SPEC` | 额外的原生参数 / 返回值规格；用于自动 DWARF 无法覆盖的 ABI 等情况 |
| `-g FUNC[,FUNC]` | 替换默认内核 syscall 根；支持 uftrace 正则，例如 `-g '.*'` 显式跟踪所有函数 |
| `-n FUNC[,FUNC]` | 排除部分内核调用图 |
| `--kernel-depth N` | 增大或减小内核深度；默认 8，不是无限深度 |
| `-b KB` | 每 CPU 内核 buffer，默认 16384 KiB |
| `-e SYSTEM:EVENT` | 额外内核事件，可重复；支持事件系统及加引号的通配符，仅内核 / 混合模式 |
| `--uftrace-bin PATH` | 手动指定采集程序，不是必传项 |

例如只跟踪网络 syscall，保留深一些的内核调用：

```bash
sudo "$(command -v fgcapture)" --mixed -g '__x64_sys_sendto,__x64_sys_recvfrom' \
    --kernel-depth 30 -b 32768 -o network.data -- ./demo_mixed demo-input.txt demo-output.txt
```

## 状态保护与限制

混合模式要求 root、空闲 tracefs、无已启用事件、无 PID / 函数过滤；不接管其它会话。
采集前持有与纯内核脚本共用的锁，保存 tracer、时钟、选项、过滤、事件、深度、CPU mask
和逐 CPU buffer 大小。完成、失败、SIGINT / SIGTERM 均先停止自己启动的进程组，再尝试
恢复并逐项读回核对。恢复失败返回非零并保存差异，不能冒充成功。

相邻的 `mixed.data.fgcapture/` 保存 `command.json`、`tracefs-before.json`、
`tracefs-after.json`、`tracefs-restore.json`；失败产生的原始采集也保留。
**SIGKILL、断电、内核崩溃、绕过此锁的外部 tracer，以及已经消费的 trace buffer 不在恢复保证内。**
采集器不保证无丢事件；buffer 太小、范围 / 深度过大或中断均可能留下不完整记录。
生成报告后应检查丢失和不完整调用提示，不以 exporter 的 `complete:true` 冒充无丢失。

直接使用 `fguftrace record ...` 的专家接口仍保留，不自动套用这里的状态保护。
详见 [uftrace 导出与可视化契约](uftrace.cn.md)。

## 保存、共享与排查

### 录制并保留采集日志

这个版本的 [README 快速开始](../README.cn.md#快速开始)会同时保存记录和采集日志。在空闲的 Linux 测试机上激活虚拟环境，再用 Bash 运行。`--` 后的被测命令会以 root 运行。

```bash
(
  set -eo pipefail
  if ! recorder=$(command -v fgcapture) || ! command -v fgreport >/dev/null; then
    printf '%s\n' 'fgcapture or fgreport not found. Install FuncGraph and activate its virtual environment.' >&2
    exit 127
  fi
  work=$(mktemp -d "$PWD/funcgraph-capture.XXXXXX")
  printf 'Capture directory: %s\n' "$work"
  sudo "$recorder" -o "$work/kernel.txt" -- cat /etc/hostname 2>&1 | tee "$work/capture.log"
  FG_CONFIG=/dev/null fgreport -P --report-mode single -o "$work/kernel.html" "$work/kernel.txt" -- --no-config
  printf 'Report: %s\n' "$work/kernel.html"
)
```

即使生成了报告，也要检查 `capture.log`，确认被测命令是否非零退出或是否出现丢事件警告。如果只有转换失败，保留 `kernel.txt`，只重试转换即可。

目录名的 `.data` 只是约定；`capture` 和 `mixed.data` 都可以。区分输入格式时以采集
模式和命令为准，不要仅凭扩展名判断。

| 产物 | 保存或传递方式 |
| --- | --- |
| `--raw` 的二进制 `.dat` | 保留完整容器、校验和以及已知的目标缓冲区名。见[校验二进制记录并找到目标缓冲区](examples.cn.md#校验二进制记录并找到目标缓冲区)。 |
| `*.data/` | 完整保留目录，不只复制某个 `*.dat`；包括符号、映射、内核格式及 clock / 参数元数据 |
| `*.data.fgcapture/` | 与采集目录一起保留，用于核对实际命令、tracefs 读回及恢复差异 |
| `*.jsonl` | 可独立导入，不依赖 uftrace；生成源码片段时仍需对应源码 |
| 内核 BTF（可选） | 只需解释内核内置函数的已录参数或返回值时，可[单独随原始记录交接 BTF](examples.cn.md#只交接内核类型不传调试镜像)；不必传调试镜像 |
| 单文件 `*.html` | 可以离线打开和直接分享，已内嵌的片段不再依赖原源码树 |
| sidecar 报告目录 | 完整复制目录，用 `fgview DIR --open` 通过 HTTP 打开，不只分享 `index.html` |

报告过大时在生成命令中改用 `--report-mode sidecar --output report-dir`；只需要
Timeline 时可加 `--no-text-view --keep-source`。二者都不是只分析当前可见行，sidecar
也不是完整 Text DOM 内存上限，详见[查看器指南](viewer.cn.md)。

- 看不到用户函数：核对程序和依赖库是否重新插桩、保留 `-g`；系统 `libc` 并不会
  因为应用加了 `-pg` 就自动变为完整可跟踪库。需要额外库选择规则时用专家接口
  `fguftrace`，不要把原生 `-P/-F/-T` 参数直接塞给简化封装。
- 看不到参数名 / 调用点：先检查原 JSONL 是否已记录对应数据和规格。用户 DWARF 与
  内核 BTF 分别处理；升级可视化不能恢复旧采集中丢失的地址、参数或映射路径。
- 找不到 uftrace：确认安装的是匹配架构的原生 wheel，而非 `py3-none-any`；
  显式无效的 `--uftrace-bin` 或损坏内置程序会报错，不会静默换用其它版本。
- 原始采集包含地址、参数和真实路径；发布 HTML 或 JSONL 前自行检查是否适合公开，
  工具不会自动将它们脱敏。诊断插桩及跟踪会改变耗时，案例不是性能基准。

### 采集报错后核对保存了什么

保留终端日志和原输出路径。**分别核对被测程序退出状态、采集命令退出码、输出内容**；仅凭退出码或文件存在，不能判断这次运行录到了什么。

| 终端提示或现场情况 | 保留什么，下一步怎么做 |
| --- | --- |
| `--kernel`：`command exited with N`，随后出现 `… lines -> …` | `N` 是被测程序的退出状态。即使 `N` 非零，文本采集成功写出后仍可返回 `0`。保留文本和日志，用普通用户生成报告；不要把采集退出码当成程序成功。 |
| `--kernel`：`cannot write …` | 输出不是一份确认写完的记录。文本直接写入 `-o` 指定的路径，旧文件可能已被截断，新文件也可能只写了一部分。先检查路径、权限和磁盘空间，修复后换新路径重试。 |
| `--raw`：`workload exited with status …; trace saved` | `.dat` 已保存。被测程序失败，但仍可[核对保存的记录](#核对或重试二进制采集)。即使指定了 `--open-kernelshark`，退出码非零时也不会自动开窗。 |
| `--raw`：`interrupted; raw output was not published`、提取报错，或 `refusing to overwrite an existing capture` | 指定路径未写入新的 `.dat`。二进制采集不会覆盖已有输出。保留旧记录，先查第一条报错，需要重试时用新路径。 |
| `--open-kernelshark`：`KernelShark is not ready; capture did not start` | 启动检查没通过，尚未开始采集。可以[修复启动器](../integrations/kernelshark/README.md#bundled-kernelshark-is-unavailable)，或去掉 `--open-kernelshark` 只录制。如果报错是 `recording retained at`，则保留该文件，单独排查查看器。 |
| `--user` 或 `--mixed` 失败，或提示 `interrupted; partial recording retained` | [检查是否留下了可导入的记录](#uftrace-采集中断后怎么找回记录)。如果有原始记录和 `<输出目录>.fgcapture/` 诊断目录，都保留。混合采集还应在重试前[核对 tracefs 恢复结果](#核对混合采集的恢复结果)。 |

#### uftrace 采集中断后怎么找回记录

`partial recording retained` 不代表记录目录一定已经创建，也不代表它能读。把 `-o` 指定的目录（默认 `user.data` 或 `mixed.data`）和 `<输出目录>.fgcapture/` **分开核对**。如果只有后者，保留它和终端日志：`command.json` 记的是准备执行的命令，不是 trace，原输出路径没有记录可导入。

如果记录目录还在，可以先尝试打开，不改 tracefs，也不用重跑工作负载。用有读取权限的普通用户和 [FuncGraph 补丁版 uftrace](uftrace.cn.md#安装和选择采集程序)。在记录目录的上一级运行，或把 `mixed.data` 换成实际路径（不要传 `.fgcapture` 目录）：

```bash
(
  set -eu
  recording="mixed.data"
  if [ ! -d "$recording" ]; then
    printf 'Recording directory not found: %s\n' "$recording" >&2
    exit 1
  fi
  work=$(mktemp -d "${TMPDIR:-/tmp}/fg-uftrace-recovery.XXXXXX")
  funcgraph --no-config --timeline --text-view --uftrace "$recording" --output "$work/recovered.html"
  printf 'Recovered report: %s\n' "$work/recovered.html"
)
```

- **报告能打开：** 到 **Timeline** 和 **Text** 核对需要的任务和操作。报告能读不意味着录制完整；若采集时提示 `did not save kernel data`，即使能读到用户态调用，也不能当成完整的混合采集结果。
- **导入失败：** 保留原目录，按[导出错误排查](uftrace.cn.md#导入失败时)。如果同一个导出器能正常读取已知完好的记录，却读不了这份记录，保留诊断文件和报错，不要借用另一次采集的文件凑齐目录。

#### 核对或重试二进制采集

日志里有 `trace saved` 或 `recording retained at` 时，**先打开保存的 `.dat`**，不用重采。用普通用户在 KernelShark 打开，或者[生成不带任务、函数或时间筛选的诊断报告](raw-input.cn.md#核对选中的缓冲区解出了什么)。打开成功后，核对目标任务和时间范围里是否有实际事件。只录调度时，有 `sched_switch` 事件而没有函数片段是正常的。

没有保存记录时，先处理第一条错误，再在采集机用新目录分别保存记录和日志。下面的短时调度检查需要 `trace-cmd` 和 tracefs 权限，不用 GUI 或解码器。要重试原任务，把 `sleep 2` 换成原命令，并在 `--` 前保留所需的采集参数。只有采集（包括被测程序）在 `sudo` 下运行。

```bash
(
  set -e
  work=$(mktemp -d "${TMPDIR:-/tmp}/fg-raw-retry.XXXXXX")
  trace="$work/retry.dat"
  if sudo "$(command -v fgcapture)" --raw -o "$trace" -- sleep 2 >"$work/capture.log" 2>&1; then
    status=0
  else
    status=$?
  fi
  printf 'Capture exit status: %s\nLog: %s\n' "$status" "$work/capture.log"
  cat -- "$work/capture.log"
  if [ -f "$trace" ]; then
    printf 'Saved recording: %s\n' "$trace"
  else
    printf 'No recording published at: %s\n' "$trace"
  fi
  exit "$status"
)
```

这段命令保留采集退出码。即使非零，看到 `Saved recording:` 也可以检查该文件。若看到 `No recording published at:`，请保留 `capture.log`，不要拿旧记录替代，也不要把不存在的路径传给查看器。

#### 文本采集返回 0，但被测程序失败

在有权限使用 tracefs 的测试机上，用立即退出 `7` 的小程序验证。下面每次用新目录，不覆盖已有记录；命令不经过管道，因此保存的是采集命令的退出码：

```bash
(
  set -e
  work=$(mktemp -d "${TMPDIR:-/tmp}/fg-capture-status.XXXXXX")
  if sudo "$(command -v fgcapture)" --kernel --no-args -o "$work/kernel.txt" -- sh -c 'exit 7' \
      >"$work/capture.log" 2>&1; then
    status=0
  else
    status=$?
  fi
  printf 'Capture exit status: %s\nOutput directory: %s\n' "$status" "$work"
  cat -- "$work/capture.log"
)
```

当文本成功写出时，外层显示 `Capture exit status: 0`，但日志里的 `command exited with 7` 说明被测程序失败。这条示例不保证采到你需要的调用。若出现 `the trace is empty`，先检查工作负载和采集范围；若出现 `events were lost`，保留原件，再[分别检查日志和记录](#日志提示丢事件但报告没有标记)。这两种警告都可能伴随退出码 `0`。

### 日志提示丢事件但报告没有标记

对于 `fgcapture --kernel` 生成的**文本**记录，采集警告和报告的 **Notes** 依据不同。把下面的路径换成**同一次采集**的终端日志（含标准错误）和原始文本，在分析机上分别运行这两条只读命令，不需要 root 或 tracefs：

```bash
grep -nF -- 'fgcapture: WARNING: events were lost' 'capture.log'
grep -nE -- '^[[:space:]]*CPU:[0-9]+ \[LOST ([0-9]+|\?) EVENTS\]' 'trace.txt'
```

| 看到什么 | 下一步 |
| --- | --- |
| 日志显示 `LOST markers: 0, ring buffer overruns: …`，且溢出数大于零 | 把日志和原始记录一起保留。`fgcapture` 从每 CPU 的缓冲区统计读到了非零总数，但原始文本可能没有给报告显示的丢失行。总数不能定位到具体时间、任务或调用。不要因为 Notes 没告警，就用这份记录做精确次数或耗时对比。 |
| 原始文本有 `CPU:… [LOST … EVENTS]` | 根据 CPU 和相邻记录核对相关时段。**Notes** 数的是标记行，不是丢失的事件数；`?` 表示数量不明。标记不说明具体丢了哪一条，仍要核对所需的入口、返回或调度边界。 |
| 两条命令都没有匹配 | `grep` 退出码 `1` 表示未匹配，不同于文件不存在或读取报错。两份文件都能读、但没看到告警，仍不能证明采集完整。调用不完整时，[核对实际记录的边界](examples.cn.md#核对没有返回记录的调用)。 |

如果现有数据支撑不了所需测量，保留原件，重录一小段但仍覆盖**完整操作**。可用 `-g` 缩小函数范围，或减少 `-e` 添加的额外事件；`-p` 只限制函数跟踪，**不会**减少调度事件或额外事件。需要更多缓冲空间时调大 `-b KB`（每 CPU），再核对新日志和目标调用或事件。二进制 `.dat` 请按[容器的丢失检查](raw-input.cn.md#区分文件损坏和采集丢事件)操作，不要直接用 `grep` 查二进制文件。

### tracefs 拒绝采集时怎么查

在**实际执行采集的机器**上检查，不是在打开报告的机器上。以下命令只读取 tracefs 控制文件，不会开启或停止跟踪。如果报错中给出了其他路径，请用该路径；较老环境的文件可能在 `/sys/kernel/debug/tracing` 下。

```bash
tracefs=/sys/kernel/tracing
for setting in current_tracer available_tracers tracing_on; do
    printf '%s: ' "$setting"
    sudo cat -- "$tracefs/$setting"
done
```

| 报错或检查结果 | 下一步 |
| --- | --- |
| `tracefs not found`、`tracefs is unavailable`，或读不到上述文件 | 核对采集环境是否能看到并写入 tracefs。Linux 上若装有 `findmnt`，可用 `findmnt -t tracefs -o TARGET,OPTIONS` 查看可见的 tracefs 挂载点及选项。能读取不代表能写入。受限容器里即使有 `sudo` 也不一定能访问 tracefs；请到有权限的 Linux 宿主机上采集。 |
| `function_graph tracer not available`，或 `available_tracers` 没有 `function_graph` | 当前内核环境没有在这里提供函数图跟踪。要录调用树，请用提供该 tracer 的内核。如果只需要调度事件，且支持实例和所需调度事件，可尝试[不带 `--function-graph` 的 raw 采集](raw-input.cn.md#采集新记录)。 |
| `tracing is active` 或 `another fgcapture session owns tracefs` | `tracing_on: 1` 只说明缓冲区允许写入，不说明是谁开启的；`current_tracer: nop` 也不代表没有启用事件。请让会话所有者结束采集，或换空闲的测试机。不要改写 `tracing_on` 或删除锁文件来绕过检查。 |
| `tracing_on: 0`，但混合采集仍被拒绝 | [检查事件、过滤器和时钟](#混合采集关闭跟踪后仍被拒绝)。 |
| `--raw` 报 `function graph requires per-instance …` | 上述命令读的是主缓冲区，不是实例。主缓冲区列出 `function_graph` 还不够：raw 模式需要自己的实例具备 `set_graph_function` 和 `max_graph_depth`。请参照[其他采集方式](raw-input.cn.md#采集新记录)；封装不会回退到主缓冲区。 |

#### 混合采集关闭跟踪后仍被拒绝

即使 `tracing_on` 是 `0`，主缓冲区也可能保留了其他会话的配置。在采集机上用同一个 `tracefs` 路径执行这组只读检查：

```bash
tracefs=/sys/kernel/tracing
for setting in set_event events/enable set_ftrace_pid set_event_pid \
    set_graph_function set_graph_notrace set_ftrace_filter set_ftrace_notrace trace_clock; do
    printf '\n[%s]\n' "$setting"
    sudo cat -- "$tracefs/$setting" || continue
done
```

| `fgcapture --mixed` 的报错 | 怎么读结果 |
| --- | --- |
| `tracing/events are active` 或 `trace events are enabled` | `set_event` 列出已启用的事件；总开关 `events/enable` 必须为 `0`。若显示 `X`，表示有些事件仍开启。 |
| `mixed capture requires idle tracefs with empty PID/function filters` | 看 `set_*_pid` 中是否有 PID、`set_graph_*` 和 `set_ftrace_filter` / `set_ftrace_notrace` 中是否有函数或规则。混合采集的检查把空输出、`no pid` 和 `#` 开头的提示行视为空设置，不要把这些提示当成残留过滤器。 |
| `tracefs mono clock is unavailable` | `trace_clock` 的方括号标出当前时钟。混合采集要求可选列表里有 `mono`，不要求它当前已经被选中。若需要共享时钟，请换到提供 `mono` 的采集环境，不要用另一时钟的数据冒充已对齐的记录。 |

如果某个文件不存在或无法读取，命令会报错并继续检查其他文件；读不到不等于状态为空。这些读数只是当时的状态，不会锁住 tracefs。不要清空他人的过滤器或删除锁文件。

### 核对混合采集的恢复结果

采集进程退出后，从保存记录的目录运行以下命令。若 `-o` 指定了其他目录名，将 `mixed.data` 换成实际名称。命令只读取已保存的 JSON，不访问 tracefs；只要文件可读，分析机上也能运行。

```bash
python3 -m json.tool "mixed.data.fgcapture/tracefs-restore.json"
```

| 看到什么 | 下一步 |
| --- | --- |
| `errors: []`、`differences: {}` | 已保存的设置通过恢复读回检查。若采集仍失败，回看终端里录制或校验阶段的报错，不要把设置恢复成功当作采集成功。 |
| `errors` 不为空，或 `differences` 有条目 | `errors` 是写值或读回时遇到的错误；`differences` 按设置列出 `[采集前的值, 恢复后读回的值]`。例如 `"max_graph_depth": ["7", "3"]` 表示实际读回 `3`，并未恢复到 `7`；第二项是 `null` 则没有读回值，不是空设置。保留证据和终端日志，请采集机的会话所有者或管理员检查，不要立即重跑或把 tracer 改成 `nop`。 |
| 文件不存在或无法读取 | 恢复状态未确认。采集可能在配置前就被拒绝，也可能中断后未能写完日志；先看终端的第一条相关报错。 |

`tracefs-before.json` 是通过空闲检查后保存的采集前快照；`tracefs-after.json` 是**尝试恢复后**的读回，不是录制时启用的配置。若 `command.json` 存在，可以用它查看封装准备执行的采集命令，但它不能证明该命令已完成。这些文件不证明 trace buffer 已恢复、事件完整，也不代表此刻的主机状态。

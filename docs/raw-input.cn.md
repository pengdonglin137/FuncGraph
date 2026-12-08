# 二进制 raw 输入

[English](raw-input.md) · [识别其他记录格式](#识别来源不明的记录) · [打开已有 HTML 报告](viewer.cn.md#使用)

FuncGraph 现支持 **trace-cmd 的 `trace.dat` 容器**，按文件魔数而非扩展名识别。容器包含解码所需的事件格式、字节序、字长、时钟和符号元数据。**不支持独立的 `trace_pipe_raw` 裸页流**：改名为 `.dat` 不会补齐这些信息。`trace-cmd report -R` 的逐事件字段文本、perf.data 和 Perfetto protobuf 也不是 function_graph 文本输入。

[打开或转换 `.dat`](#使用方法) · [选择记录缓冲区](#选择记录缓冲区) · [排查转换失败](#转换失败时)

## 使用方法

已有 `trace.dat`？先选查看方式。以下操作都不需要 root，也不会修改 tracefs。

- **直接打开原始记录：** 解压 [KernelShark 桌面包](../README.cn.md#试用-kernelshark-桌面包)后，在包目录内运行 `./start "/path/to/trace.dat" --no-preset`。如果已经构建了仓库版，在仓库内运行 `./fgreport kernelshark "/path/to/trace.dat" --no-preset`。已安装的命令启动失败时，见[桌面启动排查](../integrations/kernelshark/README.md#bundled-kernelshark-is-unavailable)。
- **只想生成 HTML，不想安装 wheel：** 在兼容的 Linux x86_64 主机上，[使用桌面包里的转换命令](../integrations/kernelshark/preview-guide.md#不用启动桌面也能生成-html)，不需要图形会话。旧版请按对应包内的说明操作。
- **用已安装的命令行工具生成 HTML：** 在分析机上安装 FuncGraph。[先核对 wheel 是否自带 raw 解码器](#可选依赖)，只有未内置时才需要安装原生解码依赖。不需要安装 `trace-cmd` 命令。进入记录所在目录，运行：

```bash
funcgraph --no-config --timeline --filter --input-format raw --output trace.html "trace.dat"
```

如果已有 `trace.html`，先选一个新的输出名。[确认转换器写出了新文件](viewer.cn.md#确认转换写出了报告)，再用浏览器打开并选择 **Timeline**。单独出现 `Timeline: 0 slices` 不等于解码失败：[没有函数切片时，仍可检查已录到的调度数据](guide.cn.md#时间轴没有函数切片时怎么看)。

这条命令不读取本地 INI 文件，并要求输入是 trace-cmd 容器。确认能打开后，可以改用 [`fgreport` 加载常用预设](cli.cn.md#fgreport)。

如果命令报错，先按[错误原文排查](#转换失败时)，不用急着重新采集。原来已有 `trace.html` 时，转换失败不会覆盖它；不要把旧报告当成这次的结果。

Ubuntu 22.04 上如果旧版桌面包的转换器报 `GLIBC_… not found`，不用安装 Qt 或替换系统库：[改用通用 wheel 和本机解码库](#在-ubuntu-2204-上不启动桌面转-html)。

已经在 KernelShark 选中调用？用 [HTML report… 在浏览器打开同一次调用](../integrations/kernelshark/preview-guide.md#练习三在-html-打开同一次调用)，不必再按名称搜索。

### 要求输入必须是二进制容器

收到的文件应当是原始 trace-cmd 容器，但文件名不可靠时，可加 `--input-format raw`。这会让转换器在读到文本等非容器输入时直接报错，而不是按其他格式尝试解析。用实际文件名替换下面的 `recording.dat`，并选一个尚不存在的输出文件：

```bash
fgreport -P -o recording-raw.html recording.dat -- --no-config --input-format raw
```

如果看到 `raw input must be a trace-cmd trace.dat container`，先[识别文件格式](#识别来源不明的记录)：

- 收到的是 `trace-cmd report -R` 导出的逐事件文本，就向采集方索取原始容器。改名或去掉检查都不能补回容器里的元数据。
- 收到的是合法的 ftrace `function_graph` 文本或 FuncGraph uftrace JSONL，就用[文本](../README.cn.md#已有记录直接生成报告)或 [JSONL](uftrace.cn.md#打开已有记录)的导入命令，不要加 `--input-format raw`。
- 文件确实经过压缩却缺少正确后缀，就[核对解压后的文件头](#检查压缩记录的文件头)，而不是用这个选项强制解压。

此选项只要求主输入是容器，不约束 `--compare` 的基线。若报 `no function_graph or scheduling events or KVM events in selected buffer`，格式检查已通过，应[选择正确的缓冲区](#选择记录缓冲区)。即使转换成功，也要[核对其中是否有需要的事件](#核对选中的缓冲区解出了什么)。

### 识别来源不明的记录

用 `file -- "recording.dat"` 检查实际文件是否经过压缩。如果是，[检查解压后的文件头](#检查压缩记录的文件头)。gzip 压缩的 trace-cmd 记录即使没有 `.gz` 后缀，也可以[不改原件直接转换](#后缀不对时保留原件并转换)。

- **trace-cmd 容器：** 如果 `file` 只显示 `data`，可读前 10 个字节，不用把二进制内容直接打印到终端：

  ```bash
  od -An -tx1 -N 10 -- "recording.dat"
  ```

  `17 08 44 74 72 61 63 69 6e 67` 是 trace-cmd 文件头，但不能据此判断记录是否完整或包含所需事件。
- **ftrace 文本：** 如果保留了原始文件头，查找 `# tracer: function_graph`。[`trace-cmd report -R` 的逐事件字段](#要求输入必须是二进制容器)不是这种格式。参见[文本转换](../README.cn.md#已有记录直接生成报告)。
- **FuncGraph uftrace JSONL：** 第一条记录应包含 `"type":"metadata"` 和 `funcgraph.uftrace.v1` schema。如果手里是 `task.txt` 和各任务 `.dat` 文件，请[导入整个 uftrace 目录](uftrace.cn.md#打开已有记录)，不要单独选某个 `.dat`。

### 选择记录缓冲区

如果收到的 `.dat` 没有注明目标缓冲区，先看[二进制记录交接清单](examples.cn.md#校验二进制记录并找到目标缓冲区)。

FuncGraph 通常读取主缓冲区。如果主缓冲区没有任何记录，且唯一的命名实例符合 `fgcapture --raw` 的命名规则，则自动选择该实例。主缓冲区只要有记录，即使没有你要找的事件，也不会自动切到另一个缓冲区。不会自动合并缓冲区。

- **转换报错：** 遇到 `no function_graph or scheduling events or KVM events in selected buffer`，在同一段输出中找 `available --raw-instance …`。如果是 `raw instance not found`，请重新核对拼写；这个错误不列可用名称。
- **转换成功，却找不到预期事件：** 成功只说明选中的缓冲区有可解码的数据。若装了 `trace-cmd`，可用下面的命令查看文件里的缓冲区名称。找 `Option BUFFER` 下非空的 `[name]`；空名称是主缓冲区。这个命令只读元数据，不能确认某种事件是否真的录在该缓冲区。

```bash
trace-cmd dump --options -i trace.dat
```

将 `workload` 换成实际名称，另存一份报告，保留默认缓冲区的结果作对照：

```bash
funcgraph --no-config --timeline --filter --input-format raw --output workload.html "trace.dat" --raw-instance workload
```

在 `workload.html` 的 **Text → Event type** 核对目标事件是否出现在这份报告里。若事件仍缺失，先[核对选中的缓冲区解出了什么](#核对选中的缓冲区解出了什么)，不要把缓冲区名或事件格式表当成已录到事件的证据。

**已经在用 KernelShark？** 不用另装 `trace-cmd`。加载多个流时，在 **Events** 里把 **All streams** 切到命名流（`Stream N · 文件名 / 缓冲区名`），确认目标事件是否在这里。生成 HTML 时，打开 **Tools → Analyze with FuncGraph**，在 **Trace buffer** 中再选一次这个名称。报告对话框列出非空缓冲区，一次分析一个，不继承 Events 的筛选。这里选的缓冲区（包括 **Main buffer**）优先于预设里的 `raw-instance`。

**保留预设，只重置缓冲区选择。** 向转换器传空值 `--raw-instance=`，即可恢复自动选择，不影响预设的其他选项。它不强制读取主缓冲区：主缓冲区为空时，仍可能按上面的规则选择命名实例。

```bash
fgreport -o auto-buffer.html trace.dat -- --raw-instance=
```

### 核对选中的缓冲区解出了什么

转换成功但报告看起来不完整时，用同一份 `.dat` 另生成一份诊断报告。选一个没用过的输出路径，保留原报告。以下命令直接运行转换器，忽略本机 INI 配置，保留 Text 供核对，也不按任务、函数或时间裁剪。

```bash
funcgraph --no-config --input-format raw --timeline --filter --text-view \
    --output raw-check.html trace.dat
```

如果同一容器里还有命名缓冲区，用它的确切名称另生成一份。这里以 `workload` 为例：

```bash
funcgraph --no-config --input-format raw --timeline --filter --text-view \
    --raw-instance workload --output raw-workload-check.html trace.dat
```

如果两条命令都成功，分别打开报告，先看 **Text**，再判断 **Timeline**。例如，同一个容器可以在默认报告里有函数调用却没有 `sched_switch`，而命名缓冲区的报告显示 `Timeline: 0 slices`、Text 却有 `sched_switch`，Timeline 也有 **Off-CPU** 等待。这说明两个缓冲区的记录不同，并非第二次解码失败。不要把两份结果当成一次合并的调用与等待分析。

| 诊断报告里的现象 | 怎么理解 |
| --- | --- |
| 有 `sched_switch` 行或等待区间，但没有函数调用 | 选中的缓冲区可能只记录了调度，没录函数入口和返回。仍可分析等待；调整时间轴或补调试符号都不能补出未录制的调用栈。 |
| 有唤醒行，但没有该任务的等待区间 | 唤醒是一条事件，不是一个区间。核对选中的缓冲区和时段里是否有同一任务的切出、切入记录；没看到区间不等于等待时间为零。 |
| Text 没看到预期的事件类型 | 打开 **Events: shown**，有 **Event type** 时用它核对。若诊断报告中仍没有该类型，[到原始记录里找事件行](#核对原始记录里的事件)。 |

### 核对原始记录里的事件

事件格式描述了怎么读取事件，不能证明这次实际录到了该类型的事件。如果装了 `trace-cmd` 命令，对未压缩的 `.dat` 做以下只读检查。把 `sched:sched_blocked_reason` 换成要查的类型：清单里用 `系统:事件`，筛选时用 `系统/事件`。想用桌面包里的样例试一遍，把 `trace.dat` 换成 `Demo/trace.dat`。

```bash
trace-cmd report -i trace.dat -E
trace-cmd report -i trace.dat -t -F 'sched/sched_blocked_reason'
```

- **第一条列出了类型，第二条没有匹配行：** 只有格式不能证明录到了事件。要看到带 CPU 和时间戳的事件行；命令成功退出或只有 `cpus=` 头都不算。确认文件和事件名没选错，再[核对采集范围和丢事件记录](guide.cn.md#核对采集证据)。
- **提示 `Failed to create event filter`：** 筛选没有运行，不是「没有匹配行」。先用 `-E` 检查事件格式是否存在、名称是否拼对；如果在筛选里用了字段，再用 `--events` 核对字段名。
- **第二条有事件行，但 HTML 里没有：** 如果输出标了缓冲区名，[选择同一个缓冲区](#选择记录缓冲区)。先检查 Text 和筛选，不必重录。也可以用 KernelShark 打开 `.dat`，在 Events 选 **All time**，清除 Events 筛选和原生筛选后再选择事件类型。
- **FuncGraph 报 `no function_graph or scheduling events or KVM events in selected buffer`：** 所选缓冲区不一定是空的。例如，`sched_blocked_reason` 可以补充报告里的等待原因，但单靠它不能确定一次调用或一段等待，FuncGraph 不会为仅含此事件的缓冲区生成 raw 报告。直接用 `trace-cmd report` 或 KernelShark 查看原有事件即可，不必重录。

#### 按 PID 核对函数入口、返回和调度切换

在解压后的桌面包目录运行这个命令，无需启动桌面。`-N` 禁用插件，`-R` 显示原始字段，避免把入口和返回显示成一行；`-t` 保留完整的时间戳。核对自己的记录时，替换路径和 PID。

```bash
trace-cmd report -i Demo/incomplete-task.dat -N -R -t -F 'ftrace/.*graph_.*: common_pid == 7'
```

- PID `7` 只有 `funcgraph_entry`，没有 `funcgraph_exit`。把 `7` 换成 `42`，同一份记录里就有两条入口和两条返回。`fgraph_retaddr_entry` 也是入口；可用 `Demo/Inline/inline-demo.dat` 和 PID `42` 验证。
- 两类事件都存在，并不保证它们能配成一次调用。在同一缓冲区、同一任务里核对函数地址、调用深度和时间；有 `calltime`、`rettime` 时也可对照。

如果没有函数切片，但要核对任务何时离开和返回 CPU，查 `sched_switch` 的 `prev_pid` 和 `next_pid`，不要只查记录行开头的 PID：

```bash
trace-cmd report -i Demo/wake-flow.dat -N -R -t -F 'sched/sched_switch: prev_pid == 42 || next_pid == 42'
```

样例中，PID `42` 在 CPU 0 的 `1.000200000 s` 切出，在 CPU 1 的 `1.000250000 s` 切入。这两条是调度记录，不是函数入口或返回。`trace-cmd report` 不使用 FuncGraph 的 `--raw-instance`；文件有多个缓冲区时，可在 KernelShark 的 **Events** 里选定流再查，不要跨缓冲区配对。

### 对比两份 trace-cmd 记录

下面两条命令都以 `before.dat` 为基线（**Base**），`after.dat` 为当前记录（**Current**）。用 `--compare` 传基线；把两个文件都当作位置参数会合并成一条时间轴，而不是对比两次采集。直接运行 `funcgraph --no-config`，避免本机预设或损坏的 INI 影响检查。

要比较两个主缓冲区，先不加缓冲区参数。如果两份文件都来自 `fgcapture --raw`，且各自的主缓冲区为空、只有一个可自动识别的命名实例，也用这条命令。两边独立选择，自动生成的实例名不必相同。

```bash
funcgraph --no-config --timeline --enable-fold --filter --input-format raw \
    --compare before.dat --output compare.html after.dat
```

要比较指定的命名缓冲区，**两份**文件都必须有这个名称。把 `workload` 换成在两边核对过的准确名称：

```bash
funcgraph --no-config --timeline --enable-fold --filter --input-format raw \
    --raw-instance workload --compare before.dat --output compare-workload.html after.dat
```

如果错误同时有 `cannot read comparison input` 和 `raw instance not found`，缺少该名称的是 `before.dat`。一个 `--raw-instance` 同时作用于两份容器，不能为基线单独传一个名称。如果两边自定义名称不同，且自动选择拿不到目标数据，请[分别打开各自的缓冲区](#选择记录缓冲区)核对。下一次需要用指定名称做 Compare 时，两次采集用同一个名称。

打开 **Compare**，先在 **Calls** 核对两边都有预期函数的调用，再看耗时差异。如果两份文件都叫 `trace.dat`，可以[不改原文件名就区分两侧](examples.cn.md#区分两份同名记录)。纯调度记录可以在 Timeline 显示 **Off-CPU**，但没有函数调用可供 Compare。如何对齐工作负载、解读结果，见[先确认两次采集是否可比](guide.cn.md#先确认两次采集是否可比)。

#### 两边都必须是原始容器时

`--input-format raw` 只检查主输入（这里是当前记录），`--compare` 仍会自动识别基线。例如，名为 `before.dat` 的 ftrace 文本也可能被接受。若交接约定两边都必须是 trace-cmd 容器，先把每份记录单独当作主输入转换，再生成 Compare：

```bash
(
  set -e
  base=before.dat
  current=after.dat
  work=$(mktemp -d "$PWD/raw-compare.XXXXXX")
  raw_opts=(--no-config --timeline --enable-fold --filter --input-format raw)
  printf 'Checking Base: %s\n' "$base"
  funcgraph "${raw_opts[@]}" --output "$work/base.html" -- "$base"
  printf 'Checking Current: %s\n' "$current"
  funcgraph "${raw_opts[@]}" --output "$work/current.html" -- "$current"
  funcgraph "${raw_opts[@]}" --compare="$base" --output "$work/compare.html" -- "$current"
  printf 'Compare report: %s\n' "$work/compare.html"
)
```

在 Bash 中运行，仅替换 `base` 和 `current` 的文件路径。需要指定缓冲区时，把 `--raw-instance workload` 加进 `raw_opts`，三次转换都会用同一选择。任一检查失败就不会生成 Compare；看最后的 `Checking` 行确认是哪一侧。成功后用同目录中的 `base.html` 和 `current.html` 分别核对目标任务、调用和事件；格式检查通过不代表两次采集可比。

## 采集新记录

如果 `.dat` 文件尚未生成，采集器就拒绝开始，先[只读检查 tracefs](capture.cn.md#tracefs-拒绝采集时怎么查)。解码依赖用于打开已有记录，不能解决采集权限问题。

采集端先安装 `trace-cmd`，再采集一段全系统调度记录。可在采集期间操作待测应用。只有这一步需要 root：

```bash
sudo "$(command -v fgcapture)" --raw -d 2 -o sched.dat
```

`--raw` 默认录调度，不录函数调用。如果采集机没有桌面或报告依赖，[把原始 `sched.dat` 拷到分析机并校验](examples.cn.md#自己采集后保留什么)。装好[原生解码依赖](#可选依赖)后，以普通用户生成 HTML：

```bash
fgreport -P -o sched.html sched.dat -- --no-config
```

打开 `sched.html`，必要时在 Timeline 打开 **Off-CPU**，点一段等待并查看 **Wait chain**。也可以[在 KernelShark 中直接打开](#使用方法)原始 `sched.dat`，不必转换。

`fgcapture --raw` 使用独立 tracefs 实例，停止跟踪后通过 `trace-cmd extract` 导出标准容器，不配置主缓冲区。历史长度受每 CPU 环形缓冲区限制；遇到事件丢失时，缩短采集时间、减少事件或增大 `-b KB`。参见[完整参数](cli.cn.md#二进制内核采集)和可选的 [KernelShark 菜单](../integrations/kernelshark/README.md)。

在已[构建 KernelShark](../integrations/kernelshark/README.md) 的本地桌面，可运行 `./fgcapture --raw --open-kernelshark -d 2 -o sched.dat`，采集完成后直接打开。不要在命令前加 `sudo`：只有采集会提权，包括 `--` 后的被跟踪命令。如果采集端没有图形会话，先在采集端保存文件，再传回桌面打开。

被测程序返回非零或没有开窗时，先[检查保存的记录，或换新路径重试](capture.cn.md#核对或重试二进制采集)。被测程序失败时，也可能留下可用的 `.dat`，只是没有自动开窗。

只有内核在独立实例中提供函数根过滤和深度控制时，才能加 `--function-graph -g vfs_read`。不支持时会报错，不会自动改用主缓冲区。若内核只能在主缓冲区配置函数根，可在没有其他跟踪会话的专用测试机上以 root 直接运行：

```bash
trace-cmd record -p function_graph -C mono -g vfs_read \
  -e sched:sched_switch -e sched:sched_waking -o trace.dat -- cat /etc/hostname
```

这条直接调用 `trace-cmd record` 的命令会修改主缓冲区配置，不要在已有跟踪会话上运行。

## 其他报告选项

[配置 raw 解码器](#可选依赖)后，也可以直接运行 `funcgraph`：

```bash
funcgraph trace.dat --timeline --enable-fold --output trace.html
funcgraph trace.dat --timeline --pid 1234 --export analysis.json --output trace.html
funcgraph trace.dat.gz --timeline --output trace.html
cat trace.dat | funcgraph - --timeline --output trace.html
```

raw 输入也支持目录报告：

```bash
funcgraph trace.dat --timeline --report-mode sidecar --output trace-report
fgview trace-report
```

目录报告请通过 `fgview` 提供的地址访问，不要用 `file://` 直接打开 `index.html`。若要按大小选择，使用 `--report-mode auto --sidecar-threshold BYTES`；阈值比较完整生成的 HTML 大小，不是 raw 文件大小或二进制中的换行数量。sidecar 延后浏览器端的 Text 和源码正文加载，但不把 raw 解码变成流式或有界内存处理。详见[查看器指南](viewer.cn.md)。

默认 `--input-format auto` 自动识别；`raw` 强制要求 trace-cmd 容器，`text` 遇到二进制容器则明确报错。[对比基线](#对比两份-trace-cmd-记录)的文件格式独立自动识别，可以混合对比 raw 和文本。

已有 `trace.dat.gz` 时直接传文件路径；从管道传 `-` 时先在上游解压。把[压缩输入示例](guide.cn.md#压缩文件与管道)中的 `trace.txt.gz` 换成 `trace.dat.gz`，仍需 raw 解码器。如需[指定命名缓冲区](#选择记录缓冲区)，在任一示例末尾加上 `--raw-instance NAME`。两种方式都会把解压后的容器写入私有临时文件，以满足 libtracecmd 的随机访问要求。

多个输入按纳秒时间戳合并，不会对齐时钟。大型 raw 报告请显式预过滤或使用 `--no-text-view`；`fgreport` 不会按二进制文件中的换行字节数估计报告大小。

### 合并记录前核对时钟

对未压缩的 `.dat`，可用 `trace-cmd` 查看文件里保存的时钟，不必生成报告。待合并的文件要逐个检查：

```bash
trace-cmd dump --clock -i trace.dat
```

如果装了 FuncGraph 解码器、但没有 `trace-cmd` 命令，用**单个文件**生成报告，在 **Text** 的 raw 头里查 `clock=`。选一个新输出名；想检查某个命名缓冲区而不是默认缓冲区时，加 `--raw-instance NAME`。

```bash
funcgraph --no-config --input-format raw --timeline --text-view \
    --report-mode single --output clock-check.html trace.dat
```

| 看到的结果 | 能得出什么结论 |
| --- | --- |
| 单份采集使用 `mono` | 可以用这份采集的记录时间戳做跨 CPU 对照。这些值不是日历时间。 |
| `local`、`local (legacy default)`，或没有保存时钟 | 报告可能正常打开，但不要只凭时间戳数值推断跨 CPU 的先后顺序或相减计算。比如，[KVM 会在时钟未验证的跨 CPU 迁移处保留缺口](kvm.cn.md#准确性边界)。 |
| `unsupported raw trace clock`，例如 `x86-tsc` | FuncGraph 无法按自己的纳秒模型解码这份输入，不代表文件损坏。如果可以用 `trace-cmd` 重录，[采集时指定 `-C mono`](#采集新记录)；这不会改变已录好的文件。 |

**两个文件的时钟名相同，不等于它们的时间原点相同。** 同一次采集拆出的文件可以共用原时钟；不同次采集或不同机器的数据，放到同一条时间轴前需要另有证据证明已对齐。把两份文件都当作位置参数传入，只会交织已有时间戳，不会校准它们。要比较前后两次的指标，[用 Compare](#对比两份-trace-cmd-记录)，不要合并记录。

### 按 PID 裁剪时保留等待证据

已有调度记录 `sched.dat` 时，先生成完整报告。在 **Timeline → Tools → Tasks** 中用 **Find** 找到目标线程，记下 PID 列的值。再生成一份按线程裁剪的报告；下面用 `42` 举例，原始记录和完整报告都保留：

```bash
funcgraph --no-config sched.dat --timeline --report-mode single --output sched-full.html
funcgraph --no-config sched.dat --timeline --report-mode single --pid 42 --output sched-task.html
```

`--pid 42` 保留涉及该线程的切换记录，以及事件正文中以 `pid=42` 为目标的 `sched_waking` 和 `sched_wakeup`。**Text** 的 `pid:="42"` 则匹配左侧记录 PID，可能把由其他线程记录的唤醒行隐藏；核对这些行时先清除该筛选。裁剪版仍可能含有其他线程的名字和 PID，不能当作脱敏报告。

在两份报告中打开同一段 **Off-CPU** 等待，核对 **Wait chain** 的切出 CPU、恢复 CPU 和可运行后等待。用原始时间戳定位同一次等待，不要比较可能已重编号的 Text 行号。先不要加 `--cpu` 或 `--time-range`：例如任务在 CPU 0 切出、在 CPU 1 恢复时，`--cpu 0` 会裁掉恢复证据。只想让 Timeline 一开始看 CPU 0，用 `--initial-timeline-cpu 0`，它不会裁掉记录。裁剪版显示 **resume not recorded** 时，先回到完整报告核对，不要直接认定采集没有录到。

没有自己的记录时，可从[解压后的桌面包](../integrations/kernelshark/README.md#local-demo--本机体验版)试用：把 `sched.dat` 换成 `Demo/wake-flow.dat`，把 `funcgraph` 换成 `python3 ./funcgraph.py`，仍选 `42`。两份报告都应看到该线程在 CPU 0 切出、在 CPU 1 恢复，总等待 **50 µs**，其中可运行后等待 **25 µs**。`sched_waking` 行的记录 PID 为 `43`，正文才是 `pid=42`。

### 检查压缩记录的文件头

`file` 如果显示 `gzip compressed data`，它识别的是外层压缩格式，不能说明里面是二进制记录还是文本。把示例路径换成实际文件名，即使它没有 `.gz`。命令只读取解压后的前 10 个字节，不生成副本，也不需要 raw 解码器：

```bash
python3 - "recording.dat.gz" <<'PY'
import gzip
import sys

with gzip.open(sys.argv[1], "rb") as recording:
    print(recording.read(10).hex(" "))
PY
```

输出 `17 08 44 74 72 61 63 69 6e 67` 表示内层有 trace-cmd 文件头，不代表整份文件完好或包含所需事件。检查 `.xz` 或 `.lzma` 时，将示例中的 `gzip` 两处都换成 `lzma`；检查 `.bz2` 时换成 `bz2`。

转 HTML 时，FuncGraph 根据文件名后缀解压；`--input-format raw` 只检查解压后的输入是不是 trace-cmd 容器，不会强制解压。用 KernelShark 打开时，请[先解压一份副本](../integrations/kernelshark/preview-guide.md#打开-gzip-压缩的记录)。

### 后缀不对时保留原件并转换

如果 `file` 识别到 gzip，且上一步核对了 trace-cmd 文件头，但收到的文件只叫 `recording.dat`，可用一个临时的 `.gz` 链接转换。不用改原件的名称，不会影响按原文件名校验。准备好 [raw 解码器](#可选依赖)，在记录所在目录用 Bash 运行；替换文件名，并选择一个未使用的 HTML 输出路径：

```bash
(
  set -eu
  input="$PWD/recording.dat"
  scratch=$(mktemp -d)
  trap 'rm -rf -- "$scratch"' EXIT
  ln -s -- "$input" "$scratch/recording.dat.gz"
  fgreport -P -o recording-checked.html "$scratch/recording.dat.gz" -- --no-config --input-format raw
)
```

只在命令成功后打开 `recording-checked.html`。退出时会清理临时链接。转换仍需临时存放解压后的容器，确保临时目录有足够空间；若报解压错误，请先核对下载文件，不要把文件头正确当成完整性校验通过。

### 临时盘空间不足时怎么转换

转换 `.dat.gz` 报 `No space left on device` 时，分开检查临时目录所在的盘和 HTML 输出盘，两者可能不是同一个盘。FuncGraph 直接读取未压缩的 `.dat`；对压缩的二进制记录，则先把**完整解压后的容器**写入临时文件再解码。不要按压缩包大小估算这份副本所需的空间。

在记录所在目录，把 `/path/to/large-volume` 换成另一个盘上**已存在且可写的目录**，确保能放下解压后的记录。替换输入文件名并选一个尚未使用的输出名，然后用 Bash 运行：

```bash
(
  set -eu
  scratch="/path/to/large-volume"
  df -h -- "$scratch" .
  work=$(mktemp -d -- "$scratch/funcgraph-tmp.XXXXXX")
  trap 'rm -rf -- "$work"' EXIT
  TMPDIR="$work" funcgraph --no-config --input-format raw --timeline \
      --output recording-retry.html "recording.dat.gz"
)
```

`TMPDIR` 只对此次运行生效。命令正常退出或报错退出时会清理临时目录，原始记录不变。HTML 仍写到 `--output` 指定的位置；输出盘满了，也要改输出路径。用[桌面包转换](../integrations/kernelshark/preview-guide.md#不用启动桌面也能生成-html)时，把 `funcgraph` 换成 `python3 "/path/to/FuncGraph-Desktop-Preview/funcgraph.py"`。

优先直接传压缩文件路径，不要改用 `gzip -dc` 管道接 `-`：二进制标准输入会先另存一份，可能多占一份完整容器的空间。选择 sidecar 报告也不会减少解压输入所需的空间。如果 FuncGraph 需要在本机编译 raw 解码器，临时盘还得允许运行其中的程序。

## Android 纯调度采集

设备没有 `function_graph`，但有 `sched:sched_blocked_reason` 时，仍可用
`trace-cmd` 录制等待原因。以下命令需要设备端有 `trace-cmd`，并在没有其它
tracing 会话的专用测试设备上以 root 执行；在短采集窗口内运行要分析的负载：

```bash
trace-cmd record -p nop -C mono -o /data/local/tmp/fg-sched.dat \
  -e sched:sched_switch -e sched:sched_waking -e sched:sched_wakeup \
  -e sched:sched_blocked_reason -- sleep 2
```

用 `adb pull /data/local/tmp/fg-sched.dat` 把文件拉到分析主机；安装下文的 raw
解码依赖后，运行 `funcgraph fg-sched.dat --timeline --output fg-sched.html`。
在 Timeline 点 off-CPU 段查看 **Wait chain**。保留 `sched_switch`，否则只有阻塞
原因事件，无法重建等待区间。报告仅显示已录制的调度和等待，不包含内核函数调用栈。

## Host KVM 事件

也支持只有 Host KVM 事件的容器：现有 Timeline 展示 vCPU 边界区间和原始证据，
不会伪造函数调用，详见 [Host KVM](kvm.cn.md)。`--raw-instance` 可选择含调用、
调度或 KVM 事件的 buffer；不支持的 buffer 仍明确报错。

## 可选依赖

纯文本和 FuncGraph JSONL 不需要 raw 解码器。**只有要把 trace-cmd 容器转成 HTML 时**，才需要确定解码器来自哪里：

| 使用方式 | 解码器及依赖 |
| --- | --- |
| 包内有静态解码器的 Linux x86_64 wheel 或可移植桌面包 | 转 HTML 不需要本机编译器、trace 共享库或图形会话。仅凭 wheel 后缀或桌面包文件名不能判断。 |
| 包内是动态解码器（例如 v0.9.14 桌面包） | 不需要图形会话，但解码器仍需要兼容的系统运行库。可[检查手头的桌面包](../integrations/kernelshark/preview-guide.md#区分桌面程序和静态解码器)。 |
| 未内置解码器的 wheel、从 sdist 安装，或尚未构建解码器的源码目录 | 第一次读取容器时在分析机上编译解码器。准备下面列出的开发依赖；系统库版本不合适时，可[构建固定版本的私有库](#使用固定版本-submodule)。 |

已安装 wheel 时，先激活运行 `fgreport` 的 Python 环境，再查文件清单。不要仅凭 `linux_x86_64.whl` 后缀或 `fgreport kernelshark` 能开窗来判断：

```bash
command -v fgreport
python3 -m pip show -f funcgraph | grep -F 'fglib/_native/kernelshark/bin/funcgraph-raw-decode'
```

确认 `fgreport` 来自该环境。若 `pip show` 找不到包，先检查是否激活了正确的环境。有匹配行只说明安装清单里有解码器；要验证它能运行，请实际转换。若清单能正常读取但没有匹配行，且仍想用这个已安装的命令，在分析机准备：

- 本机 C 编译器（`CC`，默认 `cc`）、`pkg-config`。
- libtracecmd **>= 1.5.0**、libtraceevent、libtracefs 的开发头文件及共享库。
- 系统动态链接器能找到对应共享库；若库装在私有目录，可通过 `LD_LIBRARY_PATH` 指定路径。

在准备运行 `fgreport` 的**同一个终端**检查三个库是否能找到，并确认 libtracecmd 达到最低版本：

```bash
pkg-config --print-errors --exists 'libtracecmd >= 1.5.0' libtraceevent libtracefs &&
    pkg-config --modversion libtracecmd libtraceevent libtracefs
```

检查通过只说明 `pkg-config` 找到了符合要求的元数据，不代表编译器和运行时库已可用。

### 用示例验证解码器

要验证完整流程，用已知能读的 `.dat` 生成一份新报告；在有该文件的目录运行以下命令，把 `trace.dat` 换成实际文件名：

```bash
fgreport -P --report-mode single -o decoder-check.html trace.dat -- --no-config --input-format raw --text-view
```

例如独立桌面包里的 `Demo/trace.dat` 能用于这个检查。转换成功后，Timeline 应有 `read_value`，Text 中应有它的调用行。若示例能转换、自己的记录不能，用[错误原文](#转换失败时)排查格式、时钟或缓冲区，不必先重装解码器。

没有预编译解码器时，进程首次读取 raw 会在私有临时目录编译它；Compare 复用同一进程内的解码器，进程退出后清理。不会自动下载依赖或保留编译产物。即使通过 `CROSS_COMPILE` 分析 ARM trace，解码器也要用**分析主机的编译器**。

缺依赖、缺编译器、不支持的格式、损坏数据或解码进程失败，会在发布 HTML 前明确报错；不会把部分解码输出当作成功，也不会覆盖已有 HTML。子进程隔离不是安全沙箱，应使用可信采集文件和维护中的库。打开容器时禁用 trace-cmd/libtraceevent 插件加载。

### 在 Ubuntu 22.04 上不启动桌面转 HTML

v0.9.14 桌面包的动态解码器需要比 Ubuntu 22.04 更新的 glibc。即使不开窗，该包的 `funcgraph.py` 也会先用同包的解码器；设置 `PKG_CONFIG_PATH` 不会让它改为本机编译。若能在兼容机器上生成报告，只需把 HTML 拷回来；若必须在 22.04 上转换：

1. 在虚拟环境中[安装通用 `py3-none-any.whl`](../README.cn.md#安装)，不要使用解压目录里的 `funcgraph.py`。通用 wheel 不含桌面或预编译解码器。
2. 在分析机上[构建固定版本的私有 trace 库](#使用固定版本-submodule)，按说明设置 `PKG_CONFIG_PATH` 和 `LD_LIBRARY_PATH`。只安装 `trace-cmd` 命令不能替代这一步。只有补装系统开发包时才需要管理员权限。
3. 保持虚拟环境激活，在同一终端[用示例验证解码器](#用示例验证解码器)。确认 `decoder-check.html` 的 Timeline 和 Text 都有 `read_value`，再换成自己的 `.dat` 和新的输出文件名。

### 转换失败时

先看错误里的具体原因，不只看开头的 `cannot read trace input`：

| 错误中看到 | 下一步 |
| --- | --- |
| `raw input must be a trace-cmd trace.dat container` | 输入不符合 `--input-format raw` 的要求。[核对收到的是容器、文本，还是后缀不符的压缩文件](#要求输入必须是二进制容器)，不必先重装解码库。 |
| `raw input requires pkg-config and the development libraries` | 运行上面的版本检查。安装 `pkg-config` 和缺少的开发包；若系统提供的 libtracecmd 太旧，可[构建固定版本的私有库](#使用固定版本-submodule)。仅安装 `trace-cmd` 命令不能解决。 |
| `raw input requires a native C compiler` 或 `cannot build raw decoder` | 检查 `CC` 是否指向分析机可用的本机编译器（默认 `cc`）。如果已经调用到编译器，按后面的具体错误检查头文件和链接库。 |
| `error while loading shared libraries` | 解码器运行时找不到库。若用私有库，在运行 `fgreport` 的终端同时设置下方的 `PKG_CONFIG_PATH` 与 `LD_LIBRARY_PATH`，不要只设置前者。 |
| `GLIBC_… not found`（运行包内解码器） | 这是二进制和分析机不兼容，不是记录损坏。换到兼容机器生成 HTML，或[用通用 wheel 和本机解码库](#在-ubuntu-2204-上不启动桌面转-html)。不要替换系统 glibc。 |
| `Compressed file ended` 或 `invalid or unsupported trace-cmd container` | 分别核对[外层压缩和内层容器](#区分文件损坏和采集丢事件)。能读出文件头不等于记录完整。 |
| 转换压缩记录时报 `No space left on device` | [分开检查临时盘和输出盘](#临时盘空间不足时怎么转换)，用 `TMPDIR` 移走解压工作文件。 |
| `Error writing output file` | 写出报告时出错。[检查输出路径和报告模式](viewer.cn.md#输出路径被拒绝时)，再用同一份记录重试。 |
| `unsupported raw trace clock` | [核对文件保存的时钟](#合并记录前核对时钟)。改变下一次采集的时钟不会修复已有文件。 |
| `no function_graph or scheduling events or KVM events in selected buffer` | 解码器已运行，但所选缓冲区没有足以生成 FuncGraph 报告的记录。[检查其他缓冲区](#选择记录缓冲区)，或[直接查看原始事件行](#核对原始记录里的事件)，不必重装依赖。 |
| `Bundled KernelShark is unavailable` | 这是 `fgreport kernelshark` 的桌面启动错误，不是 HTML 转换错误。见[桌面启动排查](../integrations/kernelshark/README.md#bundled-kernelshark-is-unavailable)。 |

如果独立桌面包能打开记录，但 `fgreport kernelshark` 仍提示找不到桌面程序，说明已安装的命令没有用上解压包。为不含桌面程序的 wheel 注册桌面包，可以解决 GUI 启动问题，但不会给 wheel 安装 raw 解码器。要转换记录，可用[桌面包自带的转换器](../integrations/kernelshark/preview-guide.md#不用启动桌面也能生成-html)，或在桌面程序里选 [HTML report…](../integrations/kernelshark/preview-guide.md#练习三在-html-打开同一次调用)。

#### 区分文件损坏和采集丢事件

收到 `.dat.gz` 后，如果能读出 trace-cmd 文件头但生成报告失败，先校验发送方提供的校验和（如果有），再用以下命令做两层检查。把 `recording.dat.gz` 换成实际的 gzip 文件名，选一个未使用的 HTML 输出路径。命令不修改原记录，直接运行转换器以排除本机配置的影响：

```bash
gzip -t -- recording.dat.gz &&
    funcgraph --no-config --input-format raw --timeline --text-view \
        --output recording-diagnostic.html recording.dat.gz
```

- **`gzip -t` 失败：** 不会执行转换。请复制或下载原压缩文件后再试；只读压缩流开头无法验证文件结尾。该检查会读取整个压缩流，适合排障，不必在每次转换前都做。
- **gzip 校验通过，解码器报 `invalid or unsupported trace-cmd container`：** 压缩流完好，但不能证明内层记录可读。压缩前就已截断的 `.dat` 也能通过 `gzip -t`。核对采集端的原件能否读取；如果原件能打开且副本校验和一致，再检查分析机的解码库是否支持这个容器。未压缩的 `.dat` 跳过 `gzip -t`，直接替换转换命令的输入路径即可。
- **转换成功，Text 显示 `CPU:N [LOST … EVENTS]`：** 这是记录中保存的采集丢失提示，不是 gzip 或文件传输失败。`?` 表示数量不明。复制同一文件不能找回未录下的事件；如果影响调查时段，缩短采集、减少事件或[调整缓冲区后重录](#采集新记录)。不要把 `LOST` 标记认作某一次调用缺返回的直接证据，见[缺返回的对照示例](examples.cn.md#核对没有返回记录的调用)。

### 使用固定版本 submodule

仓库固定到官方上游、未修改的提交：

| 子模块 | 版本 | 提交 |
|---|---|---|
| `third_party/libtraceevent` | 1.9.0 | `13701b5532e0c3295bf5670361692b0d0044228d` |
| `third_party/libtracefs` | 1.8.3 | `6fad6a14ba0d4c4b437d9e4eed7098d4bb07b4fc` |
| `third_party/trace-cmd` | trace-cmd 3.4 / libtracecmd 1.5.5 | `3ce20923b3efa60d417da7acc8a327615fbd1419` |

构建私有库时会在 trace-cmd 源码副本上应用[读取失败清理补丁](../patches/trace-cmd/0001-initialize-file-cpu-cleanup-state.patch)，不会修改子模块。

各库的许可见各自的 `LICENSES`、`COPYING` 或 `COPYING.LIB`。含静态解码器的包把这些库链接进解码器，不需要另外安装同名共享库。下面的步骤用于**没有内置解码器、需要自行准备依赖**的情况。构建私有库需要 Git checkout；sdist 不含子模块源码。只读文本不必初始化子模块。

这三个库与 uftrace 的完整 commit SHA 统一记录在
[`third_party/versions.json`](../third_party/versions.json)，并与子模块 gitlink 严格一致。
构建脚本在编译前拒绝 HEAD 不符或已跟踪源码被修改的依赖，不会跟随上游自动更新；
不要使用 `git submodule update --remote`。校验命令和有意升级的步骤见
[依赖版本锁说明](../third_party/README.md)。

Ubuntu 上先准备构建依赖：

```bash
sudo apt-get install build-essential pkg-config flex bison linux-libc-dev libzstd-dev zlib1g-dev
```

在 Ubuntu 22.04 上，默认 UAPI 头文件如果缺少 `struct btf_enum64`，再安装 HWE 头文件。本文对应的构建脚本会检查并使用其中的 BTF 头文件；不需要更换正在运行的内核。

```bash
sudo apt-get install linux-headers-generic-hwe-22.04
```

在 FuncGraph Git 仓库根目录构建并安装私有库：

```bash
git submodule update --init --recursive
python3 third_party/check_pins.py
bash third_party/build.sh "$HOME/.local/funcgraph-raw"
```

构建完后，在**实际生成报告的终端**执行下面的命令；新开终端时要重新设置。第一项让编译阶段找到 `.pc` 文件，第二项让解码器运行时找到相应共享库：

```bash
export PKG_CONFIG_PATH="$HOME/.local/funcgraph-raw/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LD_LIBRARY_PATH="$HOME/.local/funcgraph-raw/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
for library in libtracecmd libtraceevent libtracefs; do
    pkg-config --variable=libdir "$library"
done
```

应得到三行同样的 `$HOME/.local/funcgraph-raw/lib`（以实际主目录展开）。如果是系统目录或没有输出，先确认走的是这次安装的 `.pc` 文件，再运行 `decoder-check.html` 的生成命令。仅运行构建脚本不会给当前终端设置这两个变量。

构建脚本默认向指定绝对路径安装头文件和库，不使用 sudo，并禁用上游安装中的系统 ldconfig 修改。libtraceevent 1.9 要求包含 `struct btf_enum64` 的较新、**已导出** Linux UAPI 头文件；旧系统可更新 linux-libc-dev，或构建时设置 `EXTRA_CFLAGS=-I/已导出头文件/include`。不能直接把未经清理的内核 `include/uapi` 当作完整用户态头文件。库构建时的 zstd/zlib 支持决定可读的内部压缩容器类型。

采集端的 `fgcapture --raw` 需要 `trace-cmd` 可执行文件。分析端可选装此命令来核对元数据和事件；转 HTML 使用的是解码库。可以安装系统包，也可以在构建命令的安装路径后追加 `--with-trace-cmd`，把锁定版本安装到 `PREFIX/bin/trace-cmd`。用 `fgcapture --raw --trace-cmd-bin PATH` 显式选择此版本，并确保以 root 运行时，动态加载器仍可找到匹配的库。

桥接器通过 libtraceevent 按字段读取，不用 ctypes 猜测结构体 ABI。时钟检查使用 libtracecmd 导出的 `tracecmd_get_trace_clock`：固定版本的已安装公共头文件未声明该接口，因此桥接器保留其函数声明。升级子模块时必须重新核对该接口并运行原生测试。

## 保留的信息与边界

- `funcgraph_entry`、`fgraph_retaddr_entry`、`funcgraph_exit` 归一化为现有入口/出口文本，接入 Text、Timeline、预过滤、Compare 和导出。源码链接仍需要匹配的 `--vmlinux`/模块文件。保留符号和模块归属；没有符号时显示 `unresolved_0x地址`，不丢弃调用。
- 时间戳保留**纳秒**精度，原六位微秒文本不变。调用 duration 使用已记录的 `rettime - calltime`；采集若排除了睡眠时间，它不一定等于墙钟跨度。按元数据处理 32/64 位字长和大小端。
- 参数为 `arg0=0x...` 等原始寄存器值，不冒充 BTF 格式化的 C 参数，也不解引用字符串；支持尾随数组和 data-location 数组。返回值为未类型化的十六进制位模式；缺少字段时不会伪造 args/retval 能力。判断错误码、指针、符号性或 void 返回仍需要匹配的 BTF/vmlinux。
- `retaddr` 是记录的**返回 PC**，caller offset 使用该 PC；符号长度来自下一条 kallsyms 地址边界，不是重新测量的代码长度。不臆造架构相关的调用指令偏移修正。
- 调度切换/唤醒保留任务、CPU、状态及时间戳。额外的 switch-in 上下文行使恢复边界等于真实切换时间，而不是下一条函数事件。丢事件保留计数，未知数量仍为 `?`/JSON null；graph overrun 以明确注释显示。
- 当前支持 local/global/mono/mono_raw/boot/tai/uptime/perf 纳秒时钟；没有保存时钟的旧容器按 reader 的 local 约定处理。counter/cycle 时钟（含 x86-tsc）暂不支持，建议采集时用 `-C mono`。local 时钟原有的跨 CPU 同步限制仍存在。
- latency 列直接解码 common 字段，保留普通/lazy/preempt 调度请求的八种组合、IRQ/BH 状态、嵌套 IRQ/NMI 上下文及十六进制 preempt/migration 深度，不依赖已固定版本的 libtraceevent 的 latency 格式化。根据容器保存的 uname 区分上游 6.13 前后 `0x02` 位的不同含义；该位已设置但没有可识别的采集内核版本时明确报错，不猜测。映射、测试和厂商回移等适用边界见 [flags 解码说明](latency-flags.md)。
- 其它事件保留为可读注释，不代表都有专门分析能力。这是**完整文件解码/归一化**，不是实时读取 trace_pipe_raw、常量内存处理或 Text 虚拟化；单文件和 sidecar 输出使用同一份解码模型。Text 行号指生成的事件行，不是二进制文件偏移。

CLI 使用的 `inputs.read_lines()` 直接保留原生解码器生成的归一化行，不再把整份列表拼成完整字符串后重新拆行。只打开一个 trace-cmd 容器且只用 `--pid` 筛选时，读取过程中就会丢弃无关任务的行；KernelShark 的 **Open with selected wait phase** 也支持这条路径，仍会定位同一段等待，包括由其他任务发出的唤醒。解码器继续检查完整缓冲区，即使错误来自未选中的任务也会报错。文本、多输入和组合筛选仍走常规批处理。这仍是离线分析，不是实时读取或恒定内存处理。公开的 `inputs.read_text()` API 在调用者明确需要字符串时，仍返回以换行符结尾的文本。

## 验证

构建脚本对三个上游库的编译与安装同时指定 `libdir_relative=lib` 和绝对 `libdir`。64 位主机若只指定后者，libtraceevent/libtracefs 的 pkg-config 文件仍可能指向 `lib64`，与实际安装的 `lib` 不一致，导致干净环境无法链接后续库。安装时还通过 Make 的 `-W` 模板依赖强制重新生成元数据，重试已有 checkout 也能修复旧路径，不必删除生成文件或全部重新编译。不要通过安装系统库、添加 `lib64` 符号链接或放宽 CI 检查掩盖问题。CI 在解码测试前核对每个包的 `pkg-config --variable=libdir`，必须等于私有前缀下的 `lib` 目录。

`PYTHONPATH=tests FG_RAW_REQUIRED=1 python3 -m unittest test_raw -v` 强制要求原生依赖存在，不允许跳过。离线合成容器覆盖大小端/字长、亚微秒 duration、参数、返回值、retaddr、模块归属、调度、丢事件、非法时钟/字段和截断；CLI 覆盖比较/导出。安装态 smoke 测试支持 `--with-raw`。CI 在 Ubuntu 24.04 构建固定版本库，测试 wheel/sdist 后才允许后续打包/Release。

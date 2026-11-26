# 二进制 raw 输入

FuncGraph 现支持 **trace-cmd 的 `trace.dat` 容器**，按文件魔数而非扩展名识别。容器包含解码所需的事件格式、字节序、字长、时钟和符号元数据。**不支持独立的 `trace_pipe_raw` 裸页流**：改名为 `.dat` 不会补齐这些信息。`trace-cmd report -R` 的逐事件字段文本、perf.data 和 Perfetto protobuf 也不是 function_graph 文本输入。

English：[raw-input.md](raw-input.md)。

## 使用方法

采集端先安装 `trace-cmd`（已验证 3.4），再采集一段全系统调度记录。可在采集期间操作待测应用：

```bash
sudo "$(command -v fgcapture)" --raw -d 2 -o sched.dat
fgreport --open sched.dat
```

`fgcapture --raw` 使用独立 tracefs 实例，停止跟踪后通过 `trace-cmd extract` 导出标准容器，不配置主缓冲区。历史长度受每 CPU 环形缓冲区限制；遇到事件丢失时，缩短采集时间、减少事件或增大 `-b KB`。参见[完整参数](cli.cn.md#二进制内核采集)和可选的 [KernelShark 菜单](../integrations/kernelshark/README.md)。

在已[构建 KernelShark](../integrations/kernelshark/README.md) 的本地桌面，可运行 `./fgcapture --raw --open-kernelshark -d 2 -o sched.dat`，采集完成后直接打开。不要在命令前加 `sudo`：只有采集会提权，包括 `--` 后的被跟踪命令。如果采集端没有图形会话，先在采集端保存文件，再传回桌面打开。

只有内核在独立实例中提供函数根过滤和深度控制时，才能加 `--function-graph -g vfs_read`。不支持时会报错，不会自动改用主缓冲区。若内核只能在主缓冲区配置函数根，可在没有其他跟踪会话的专用测试机上以 root 直接运行：

```bash
trace-cmd record -p function_graph -C mono -g vfs_read \
  -e sched:sched_switch -e sched:sched_waking -o trace.dat -- cat /etc/hostname
```

这条直接调用 `trace-cmd record` 的命令会修改主缓冲区配置，不要在已有跟踪会话上运行。分析现有文件不需要 root，也不修改 tracefs。

分析端安装下述可选依赖后：

```bash
funcgraph trace.dat --timeline --enable-fold --output trace.html
funcgraph trace.dat --timeline --pid 1234 --export analysis.json --output trace.html
funcgraph trace.dat --timeline --compare baseline.dat --output compare.html
funcgraph trace.dat.gz --timeline --output trace.html
cat trace.dat | funcgraph - --timeline --output trace.html
```

raw 输入也支持目录报告：

```bash
funcgraph trace.dat --timeline --report-mode sidecar --output trace-report
fgview trace-report
```

目录报告请通过 `fgview` 提供的地址访问，不要用 `file://` 直接打开 `index.html`。若要按大小选择，使用 `--report-mode auto --sidecar-threshold BYTES`；阈值比较完整生成的 HTML 大小，不是 raw 文件大小或二进制中的换行数量。sidecar 延后浏览器端的 Text 和源码正文加载，但不把 raw 解码变成流式或有界内存处理。详见[查看器指南](viewer.cn.md)。

默认 `--input-format auto` 自动识别；`raw` 强制要求 trace-cmd 容器，`text` 遇到二进制容器则明确报错。`--compare` 的文件独立自动识别，可以混合对比 raw 和文本。

通常读取主缓冲区；如果主缓冲区为空，且唯一的命名实例符合 `fgcapture --raw` 的命名规则，则自动读取它。`--raw-instance NAME` 可以显式选择实例，也用于 raw 格式的比较基线。不会自动合并实例；如果选中的缓冲区没有调用、调度或 KVM 事件，错误会列出可选实例。

支持 `.gz/.xz/.lzma/.bz2` 和二进制标准输入。压缩容器与 stdin 会先写入私有临时文件，以满足 libtracecmd 的随机访问要求；多输入按纳秒时间戳合并。`fgreport trace.dat -- --raw-instance NAME` 可透传参数；它不会把二进制中的换行字节当作文本行数。大型 raw 报告请显式预过滤或使用 `--no-text-view`。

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

普通文本输入不需要新增依赖。raw 分析端需要：

- 本机 C 编译器（`CC`，默认 `cc`）、`pkg-config`。
- libtracecmd **>= 1.5.0**、libtraceevent、libtracefs 的开发头文件及共享库。
- 系统动态链接器或 `LD_LIBRARY_PATH` 能找到对应共享库。

```bash
pkg-config --modversion libtracecmd libtraceevent libtracefs
```

每个进程首次读取 raw 时，在私有临时目录编译随包提供的 `fglib/native/raw.c` 小桥接器；Compare 复用同一进程内的程序，退出时清理。不会自动联网下载依赖，也不写持久可执行缓存。wheel/sdist 包含 C 源码，不携带绑定架构的二进制或上游库。即使通过 `CROSS_COMPILE` 分析 ARM trace，桥接器仍应使用**分析主机的编译器**。

缺依赖、缺编译器、不支持的格式、损坏数据或解码进程失败，会在发布 HTML 前明确报错；不会把部分解码输出当作成功，也不会覆盖已有 HTML。子进程隔离不是安全沙箱，应使用可信采集文件和维护中的库。打开容器时禁用 trace-cmd/libtraceevent 插件加载。

### 使用固定版本 submodule

仓库固定到官方上游、未修改的提交：

| 子模块 | 版本 | 提交 |
|---|---|---|
| `third_party/libtraceevent` | 1.9.0 | `13701b5532e0c3295bf5670361692b0d0044228d` |
| `third_party/libtracefs` | 1.8.3 | `6fad6a14ba0d4c4b437d9e4eed7098d4bb07b4fc` |
| `third_party/trace-cmd` | trace-cmd 3.4 / libtracecmd 1.5.5 | `3ce20923b3efa60d417da7acc8a327615fbd1419` |

构建私有库时会在 trace-cmd 源码副本上应用[读取失败清理补丁](../patches/trace-cmd/0001-initialize-file-cpu-cleanup-state.patch)，不会修改子模块。

各库保留自身 `LICENSES`、`COPYING` 或 `COPYING.LIB` 中的许可。Python 发布包不内置这些库。文本用户不必初始化子模块；通过 sdist 安装后若想构建这些依赖，需要另取 Git checkout，sdist 不包含子模块源码。

这三个库与 uftrace 的完整 commit SHA 统一记录在
[`third_party/versions.json`](../third_party/versions.json)，并与子模块 gitlink 严格一致。
构建脚本在编译前拒绝 HEAD 不符或已跟踪源码被修改的依赖，不会跟随上游自动更新；
不要使用 `git submodule update --remote`。校验命令和有意升级的步骤见
[依赖版本锁说明](../third_party/README.md)。

Ubuntu 24.04 上的依赖与构建示例：

```bash
sudo apt-get install build-essential pkg-config flex bison linux-libc-dev libzstd-dev zlib1g-dev
git submodule update --init --recursive
python3 third_party/check_pins.py
bash third_party/build.sh "$HOME/.local/funcgraph-raw"
export PKG_CONFIG_PATH="$HOME/.local/funcgraph-raw/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LD_LIBRARY_PATH="$HOME/.local/funcgraph-raw/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
```

构建脚本默认向指定绝对路径安装头文件和库，不使用 sudo，并禁用上游安装中的系统 ldconfig 修改。libtraceevent 1.9 要求包含 `struct btf_enum64` 的较新、**已导出** Linux UAPI 头文件；旧系统可更新 linux-libc-dev，或构建时设置 `EXTRA_CFLAGS=-I/已导出头文件/include`。不能直接把未经清理的内核 `include/uapi` 当作完整用户态头文件。库构建时的 zstd/zlib 支持决定可读的内部压缩容器类型。

只有采集端需要 `trace-cmd` 可执行文件。可以安装系统包，也可以在构建命令的安装路径后追加 `--with-trace-cmd`，把锁定版本安装到 `PREFIX/bin/trace-cmd`。用 `fgcapture --raw --trace-cmd-bin PATH` 显式选择此版本，并确保以 root 运行时，动态加载器仍可找到匹配的库。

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

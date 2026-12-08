# 按场景使用 FuncGraph

先从已有报告或记录入手。不用安装就能在浏览器里跟着示例操作；也可以先用本仓库的样例离线生成报告，再录制自己的程序或操作。
English: [examples.md](examples.md)。完整字段说明见[使用指南](guide.cn.md)。

## 选择一个起点

[在浏览器读报告](#在浏览器里读报告) · [打开或生成报告](#打开或生成报告) · [对比与导出](#对比与导出) · [分享与恢复](#分享与恢复) · [录自己的程序](#采集自己的工作负载)

### 在浏览器里读报告

以下示例均可直接打开现成报告，不用安装，也不用重新采集。

| 问题 | 从这里开始 |
| --- | --- |
| 第一次打开报告，先看什么？ | [沿一次 UDP 发送从用户态追到内核](#沿一次-udp-发送从用户态追到内核) |
| 不知道先看哪个调用？ | [在一段时间内找慢调用](#在一段时间内找慢调用) · [为什么调用次数为零仍有耗时](#为什么调用次数为零仍有耗时) |
| 单次调用的时间花在哪里？ | [从总耗时找到证据](#从总耗时找到证据) · [按原始时间戳定位](#按原始时间戳定位) |
| 扣除跟踪开销后，哪些数字变了？ | [对照实测耗时和修正估算](#对照实测耗时和修正估算) |
| 只导出慢档调用时，p99 也会变吗？ | [分清耗时分布和导出范围](#分清耗时分布和导出范围) |
| 怎么找到函数或查看它的调用树？ | [搜索和筛选](#选择搜索筛选还是裁剪) · [找回被筛选隐藏的入口行](#找回被筛选隐藏的入口行)；只有裁剪步骤需要命令行 |
| 怎么同时看函数调用和调度事件？ | [在同一个筛选中保留调用和事件](#在同一个筛选中保留调用和事件) |
| 内联帧会替代真实调用吗？ | [读懂共享的内联上下文](#读懂共享的内联上下文) |
| 任务在阻塞，还是已经可运行？ | [读懂一次 off-CPU 等待](#读懂一次-off-cpu-等待) · [在 Text 核对等待边界](#在-text-核对等待边界) · [没有记录到等待结束时](#没有记录到等待结束时) |
| 时间轴上找不到任务怎么办？ | [找到没有记录到函数调用的任务](#找到没有记录到函数调用的任务) |
| CPU 条带的宽度是任务实际运行时间吗？ | [核对 CPU 轨道的证据](#核对-cpu-轨道的证据) |
| 关抢占时间长，就一定耽误了调度吗？ | [区分临界区和调度请求窗口](#区分临界区和调度请求窗口) |
| 过滤函数后，为什么调度窗口不见了？ | [核对筛选前后的窗口](#核对筛选前后的窗口) |
| 这次调用返回错误，整个操作也失败了吗？ | [沿错误链核对返回值](#沿错误链核对返回值) |

### 生成、对比或分享报告

需要运行命令时，先[安装命令行工具](../README.cn.md#安装)，使用本仓库的样例文件。

#### 打开或生成报告

| 目标 | 从这里开始 |
| --- | --- |
| 不重新采集，先生成报告 | [重放已有文本和 JSONL](#离线复现)，不用 root、uftrace、QEMU 或内核镜像 |
| 从 exec 到 exit 的时长就是 `main` 的耗时吗？ | [用离线样例区分生命周期事件与函数耗时](#区分生命周期事件与函数耗时) |
| 打开已有的 trace-cmd `trace.dat` | [选用 KernelShark 或生成 HTML](raw-input.cn.md#使用方法) |
| `.dat.gz` 有文件头却无法转换 | [区分压缩流损坏、容器不可读和采集丢事件](raw-input.cn.md#区分文件损坏和采集丢事件) |
| 桌面包打不开 | [检查启动文件，再用随包示例区分桌面和记录问题](../integrations/kernelshark/preview-guide.md#启动失败时先看哪里) |
| 在 HTML 查找从 KernelShark 复制的事件 | [用原始时间戳定位，再核对 Text 记录](../integrations/kernelshark/preview-guide.md#在-html-中核对复制的桌面事件) |
| 分析机没有 uftrace，怎么打开采集目录？ | [先导出，再传输 JSONL](uftrace.cn.md#把记录交给没有-uftrace-的分析机) |
| 用户态行号正确，显示的代码却不对 | [离线对照同一路径的两个源码版本](uftrace.cn.md#核对用户态源码版本) |
| 右边是点线的切片，耗时能用吗？ | [核对没有返回记录的调用](#核对没有返回记录的调用) |
| Host KVM 报告显示 0 个调用，但有 Guest / Host 窗口 | [用离线样例核对窗口边界](kvm.cn.md#不开虚拟机先读懂一个窗口)；不需要 VM 或采集权限 |
| 同一次采集按 CPU 保存成多份文本 | [合成一份时间轴](#合并同次采集的分文件) |
| 想让报告一打开就显示问题时段，但保留其他数据 | [为报告设置初始视野](#让报告打开时停在指定区间) |
| 时间裁剪没生效，Timeline 显示 `compressed time` | [核对记录有没有时间戳](#没有时间戳时为什么裁不动) |
| 同一内核反复生成源码报告 | [保存内核预设](#复用内核预设)，使用与采集时内核匹配的镜像和源码 |
| 内核调用有偏移，却没有文件行号 | [对照同一调用的两份报告](#有调用点偏移却没有源码位置)，再[核对内核镜像和行号表](guide.cn.md#核对内核镜像与行号表) |
| 模块帧没有源码 | [核对实际选中的模块文件，再排查调用点](guide.cn.md#排查模块源码缺失) |

#### 对比与导出

| 目标 | 从这里开始 |
| --- | --- |
| 看两次记录的调用次数与耗时差异 | [读 Compare](#读-compare-的次数和耗时) · [核对 new/gone](#核对-new-和-gone-的含义) |
| 两份记录都叫 `trace.dat`，或要对比命名缓冲区 | [区分基准与当前记录](#区分两份同名记录) · [选择要对比的缓冲区](raw-input.cn.md#对比两份-trace-cmd-记录) |
| 两侧调用次数相同，但有调用可能没有录完 | [核对返回记录，再比较耗时](#比较耗时前核对返回记录) |
| Compare 没有差值，能说明调用耗时分布没变吗？ | [对照两侧的中位数](#差值为零时仍可能有分布变化) |
| 函数总耗时没变，但某条调用路径可能变慢 | [按调用路径比较同一个函数](#按调用路径比较同一个函数) |
| 只比较同一任务、调用树或操作阶段 | [只比较某个调用树](#只比较某个调用树) · [PID 不同时对齐任务](#pid-不同时怎么对齐任务) · [对齐同一操作阶段](#对比同一操作阶段而不是相同偏移) |
| 同一个函数名可能来自不同的内核模块 | [分别核对两边记录的模块](#核对同名符号是否来自同一模块) |
| 开关跟踪开销后，差值方向反了 | [对照实测值与修正值](#为什么扣除跟踪开销后差值会反转) |
| 导出函数统计、逐次错误或某一次调用的子调用 | [选对导出方式](#选对导出方式) · [导出一次调用的直接子调用](#导出一次调用的直接子调用) |
| 函数的累计耗时超过了整段记录，或者想把 `self` 当作 CPU 时间 | [区分累计耗时、墙钟跨度和 CPU 时间](#区分累计耗时墙钟跨度和-cpu-时间) |
| 交接调用栈，不把内联帧当成实测调用 | [导出带内联上下文的调用栈](#导出带内联上下文的调用栈) |
| 两份函数统计 CSV 相同，能说明耗时相同吗？ | [先用 JSON 检查计时证据，再回到原始行](#在比较-csv-之前核对耗时来源) |
| 在 CI 中检查函数的 p99 | [先检查计时证据，再比较阈值](guide.cn.md#在-ci-中检查函数的-p99) |
| 拿到范围汇总 CSV，想回到原来的时段 | [按导出边界定位](#回到导出的时间范围) |

#### 分享与恢复

| 目标 | 从这里开始 |
| --- | --- |
| 只核对内核参数或返回值，不看源码 | [单独交接采集时的 BTF](#只交接内核类型不传调试镜像) |
| 只把相关调用发给别人 | [生成裁剪后的报告](#选择搜索筛选还是裁剪) · [核对要发送的内容](viewer.cn.md#只发送想分享的数据) |
| 只共享时段汇总、调用次数或 p99，不发 HTML | [选择统计 CSV](viewer.cn.md#选择统计-csv) |
| 打开或发送大型目录报告 | [使用本地查看器](#大报告与本地查看器) · [打包整个 sidecar 目录](#分享并重新打开-sidecar) |
| 重新生成或替换目录后，还是看到旧报告 | [判断是刷新网页还是重启查看器](viewer.cn.md#更新目录报告后怎么打开) |
| 收到的报告能打开，但 Text 或源码片段看不到 | [区分未导出与加载失败](viewer.cn.md#收到报告后核对所需证据) |
| sidecar 留在无桌面的采集机上 | [通过 SSH 转发在本机浏览器查看](viewer.cn.md#用本机浏览器查看远端-sidecar) |
| 只让同事核对一条原始记录 | 对方有报告就[发 Text 行号](#分享一条-text-原始行)，没有就[复制纯文本](#只复制原始行不发送报告) |
| 让同事回到同一个调用和筛选范围 | [分享匹配的报告和 Saved views JSON](#交接分析现场) |
| 保存时提示 `Saved views changed in another tab` | [备份当前列表，刷新后重试](viewer.cn.md#另一标签页改过-saved-views) |
| Saved views 不匹配，手上只有裁剪版 | [按任务与原始时间戳重新定位](#只有裁剪报告时重新定位同一次调用) |
| 收到的报告显示 `Text omitted` | [在 Timeline 核对调用，并判断缺少哪些证据](#没有-text-时怎么核对调用) |

### 采集自己的工作负载

| 目标 | 使用案例 | 需要什么 |
| --- | --- | --- |
| 不重新编译程序，只跟踪内核 | [纯内核案例](capture.cn.md#案例三不重新编译应用只跟踪内核) | root、空闲 tracefs |
| 查看用户态调用、参数、返回值和调用点 | [文件复制与 UDP](capture.cn.md#案例一从用户态文件复制到-udp-调用) | 插桩及调试信息、带补丁的 uftrace |
| 同次运行观察 exec → 用户态 → 内核态 → exit | [混合采集案例](capture.cn.md#案例二同次运行的-exec--用户态--内核态--exit) | 用户态采集要求，加 root 和专用 tracefs |
| 跟踪真实工具及其依赖库 | [pigz + zlib](pigz.cn.md) | Git、GCC、Make、binutils；脚本固定两个上游提交 |

如果采集被拒绝，先[只读检查 tracefs](capture.cn.md#tracefs-拒绝采集时怎么查)。

### 几个命令各负责什么

- `fgcapture`：推荐的采集入口；默认纯内核，`--user` / `--mixed` 选择模式。
- `fguftrace`：直接调用带补丁的 uftrace，用于原生导出和高级采集；不自动提供
  `fgcapture --mixed` 的 tracefs 状态保护。
- `funcgraph`：输入文本、raw 容器、JSONL 或 `--uftrace DIR`，生成报告。
- `fgreport`：给 `funcgraph` 加常用选项与内核预设；不负责采集。
- `fgview`：通过本地只读 HTTP 服务查看报告目录；不重新采集或转换记录。

用户 / 混合采集优先使用安装包内置的 uftrace，不必每次传路径。只有 Linux
x86_64 / aarch64 原生 wheel 带采集程序和 libmcount；Python-only wheel / 源码包
不带。架构、运行库和手动覆盖方法见[安装说明](uftrace.cn.md#安装和选择采集程序)。

## 沿一次 UDP 发送从用户态追到内核

打开[在线混合报告](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html)或[离线 HTML](../sample_mixed.html)。不用安装工具。要回答的是：应用请求发了多少字节，报告有没有把这次调用和对应的内核入口连起来？

1. 在 **Timeline → Find function** 输入 `^dispatch_datagram$` 并按 Enter。`user args` 包含 `length=512`，`user return` 也是 `512`。前者是传入的长度，后者是这次函数的返回值。`caller site` 指向 `send_frame` 里的调用点；`recorded address` 则是 `dispatch_datagram` 的入口地址。
2. 改搜 `^__x64_sys_sendto$` 并按 Enter。在 **Call stack** 里找用户态 `sendto` 及其下方的内核帧，注意 `U` 到 `K` 的分界。在窄窗口可点 **Actions → Show call stack**。内核一侧可能还显示 `inline` 行；不要把它另算作一次实测系统调用。
3. 点 **trace lines → line 991**。**Text** 高亮的 `__x64_sys_sendto` 入口带下划线 `K`，对应 PID `9416`。切回 **Timeline**，在同一调用的详情里点 **line 1350**，可在 **Text** 看到退出行（`return 512`）。要看原始值 `0x200`，在调用详情里展开 **return (BTF) → Original return bits**。

这个例子能核对应用传入的长度、实测调用边界和返回值，**不能单凭返回 `512` 证明对端已收到数据**。分析自己的报告时，只有匹配成功的内核入口才有此标记；没有分界也可能是没有采到对应调用，或两侧未能匹配。想继续看耗时，可[用纯内核报告练习拆解一次发送的总耗时](#从总耗时找到证据)。

## 在一段时间内找慢调用

打开[纯内核示例](https://pengdonglin137.github.io/FuncGraph/sample.html)。先划定时间范围，不用猜函数名：

1. 打开 **Timeline → Tools → Select range**，保持 **All tracks**，在标尺下方的轨道绘图区约 10% 和 90% 的位置各点一下，打开范围汇总。分析自己的记录时，选实际卡顿发生的区间；若已知受影响的任务，可改选 **Start track**，在该任务轨道上点下起点。
2. 点 **max** 列，把最长的单次调用排在前面。样例中 `__x64_sys_sendto` 约 **73.43 µs**。想找所选范围内自身耗时估算累计最多的函数，就按 **self** 排序。样例中，`ip_rcv_finish` 的 **self** 排在 `__x64_sys_sendto` 前面；两种排序回答的是不同问题。
3. 再按 **max** 排序，点击 `__x64_sys_sendto` 所在行，然后在 **Find function** 按 Enter 打开匹配的那次调用。自己的报告可能有多个匹配项：点表格行只按函数名搜索，不会把搜索限制在所选时段；先核对任务和时间，再看 **Where the time went**，并[回到原始记录核对](#从总耗时找到证据)。

范围汇总用于缩小排查范围，不能单独用来归因。打开完整调用，再核对时间具体花在哪里。

### 为什么调用次数为零仍有耗时

在同一份样例里，保持 **Overhead** 关闭（使用实测耗时），只选 `__x64_sys_sendto` 的中间一段：

1. 打开 **Timeline → Tools → Go to…**。保持 **Offset from report origin**，在 **Start / center** 输入 `830 us`，在 **End (optional)** 输入 `870 us`，点 **Go**。此时只放大图表，还没有选区。
2. 打开 **Tools → Select range**，保持 **All tracks**，在标尺下方的轨道绘图区约四分之一和四分之三处各点一下。选区约为相对报告起点的 `840–860 µs`。
3. 按 **max** 排序，查看 `__x64_sys_sendto` 那一行：**calls** 为 `0`，**self** 约 `239 ns`，**inclusive** 约 `20 µs`，**max** 为 `73.43 µs`。点 **Export CSV** 可核对实际边界（`range_start_ns`、`range_end_ns`），其值取决于点击位置。

这次调用在选区开始前就已进入，没有新的调用起点可计数。重叠部分贡献了估算耗时，**max** 仍代表整次调用。`239 ns` 是把整次调用的自身耗时（`877 ns`）按重叠比例分摊，并不是在这段时间内实测到的自身耗时。详见[范围汇总的统计口径](guide.cn.md#71-范围汇总shift--拖动)。

### 只显示一个 CPU 后为何仍导出其他调用

**Timeline 的 CPU 和深度菜单只控制显示；范围汇总使用选区、所选轨道和已应用的 `Filter calls`。** 在新的目录生成这份合成报告，不需要重新采集：

```bash
cat > range-scope.txt <<'EOF'
# tracer: function_graph
  100.000000 |   0) worker-42 |  ..... |   1.000 us    |  start_marker();
  100.000150 |   0) worker-42 |  ..... |               |  root_cpu0() {
  100.000250 |   0) worker-42 |  ..... |   5.000 us    |    nested_cpu0();
  100.000400 |   0) worker-42 |  ..... |  250.000 us   |  } /* root_cpu0 */
  100.000600 |   1) helper-43 |  ..... |  25.000 us    |  peer_cpu1();
  100.001000 |   0) worker-42 |  ..... |   1.000 us    |  end_marker();
EOF
fgreport -P -o range-scope.html range-scope.txt -- --no-config --initial-timeline-range fit
```

1. 打开报告，在 **Tools → Select range** 保持 **All tracks**，在轨道绘图区约 10% 和 90% 处各点一次。范围汇总的 **Export CSV** 应包含 `root_cpu0`、`nested_cpu0` 和 `peer_cpu1`，而不含两端的标记调用。
2. 不改选区，将 **Tools → Show calls and waits on** 设为 **CPU 0**，再将 **Call depth** 设为 **Through depth 0**。虽然图中隐藏了 `peer_cpu1` 和 `nested_cpu0`，范围 CSV 仍有三行，`scope` 仍为 `all tracks`，`filter` 为空。
3. 在 **Tools → Filter calls** 应用 `cpu:="0"`，再次导出。范围 CSV 只剩两次 CPU 0 调用，`filter` 记录该表达式。`nested_cpu0` 虽因深度隐藏，仍符合已应用的筛选。若只想对当前选区汇总 `root_cpu0`，改为 `func:^root_cpu0$`。

`scope` 决定的是轨道范围，`filter` 决定的是纳入汇总的调用；共享调用筛选不会改变该轨道范围内的 off-CPU 总量。

### 回到导出的时间范围

用上一步导出的 CSV 练习。每行都带有选区的 `range_start_ns`、`range_end_ns`、`scope`、`filter` 和 `duration_basis`。交接数字时保留这些列：本例的 `scope` 是 `all tracks`，`duration_basis` 是 `measured`。即使基于实测耗时，对只与选区部分重叠的调用，`self_estimate_ns` 和 `inclusive_estimate_ns` 也仍是估算。

- **只想回到那段时间：** 打开同一份报告。在 **Tools → Go to…** 里选择 **Offset from report origin**，不要选 **Recorded timestamp**，再把 CSV 的两个边界填入起点和终点。鼠标选区可能导出小数纳秒，定位时取整即可；本例也可以输入 `840 us` 和 `860 us` 回到大致位置。如果 `time_mode=count`，用 `_units` 列，保留至多三位小数，单位填 `u` 而不是 `ns`；`compressed` 模式下的坐标也不能还原真实经过时间。
- **要精确恢复选区：** **Go to…** 只移动视窗，不会重建范围汇总，也不会应用 CSV 里的轨道、筛选和耗时口径。原选区还在时，用 **Tools → Saved views… → Save current view** 保存，再[把视图和匹配的报告一并交接](#交接分析现场)，不必把 CSV 边界取整后重新框选。

## 从总耗时找到证据

打开[纯内核示例](https://pengdonglin137.github.io/FuncGraph/sample.html)。要回答的问题是：这次 `sendto` 的 73 微秒，是否主要花在系统调用自己的代码里？

1. 在 **Timeline** 的 **Find function** 输入 `^__x64_sys_sendto$`，按 Enter。`1 / 1 calls` 表示样例中找到了这一次调用。
2. 在详情看 **Where the time went**。默认实测模式下，总耗时约 **73.43 µs**，其中自身代码 **877 ns**，被跟踪的子调用 **40.49 µs**，中断／软中断 **32.07 µs**。因此，不能把 73.43 µs 归给 `__x64_sys_sendto` 自身；约 44% 已归到中断／软中断。
3. 要核对原始证据，点 **trace lines** 的 `line 276` 或 `line 644`，回到 **Text** 查看同一次调用的入口或返回。返回值是 `512`，这次调用耗时较长并不代表失败。

分析自己的记录时，先核对报告顶部有没有缺数据的提示。耗时拆分包含已记录的信息，不等于完整的 CPU 采样；**tracing overhead** 是自身和子调用中的估算值，不是可再加到总耗时上的一项。需要解释阻塞与唤醒时，再检查是否采到了[调度事件](guide.cn.md#核对采集证据)。

### 对照实测耗时和修正估算

回到同一份示例的 **Timeline**，用 **Find function** 选中 `^__x64_sys_sendto$`。不用重新采集，这份报告已有开销标定值。

1. 在 **Tools → Display** 确认按钮显示 **Overhead: measured**。这次调用详情里的 **duration** 是 **73.43 µs**，**self** 是 **877 ns**。
2. 点此按钮切到 **Overhead: subtracted**。详情变成 **36.89 µs** 和 **734 ns**，但切片没有缩短，**Where the time went** 仍显示 **73.43 µs measured**。该分解中的约 **21.24 µs** 只估算自身与被跟踪子调用类别中的开销，不含归到中断／软中断的工作；不要把它当作应从总耗时再减一次的数。
3. 保持 **subtracted**，点 **trace lines → line 644**。**Text** 仍显示原始返回时间 `218.283057`、耗时 `73.434 us` 和返回值 `512`。要引用实测证据，用原始行；要引用修正值，注明是扣除跟踪开销后的估算，不是无跟踪运行的实测结果。

自己的报告没有 **Overhead**？先查是否有[采集标定值或显式开销参数](guide.cn.md#67-实测耗时与扣除开销)，不要沿用样例的标定值。

### 分清耗时分布和导出范围

打开[纯内核示例](https://pengdonglin137.github.io/FuncGraph/sample.html)。在 **Timeline** 清除共享筛选，并在 **Tools → Display** 确认是 **Overhead: measured**。用 **Find function** 搜 `^__x64_sys_recvfrom$`，按 Enter 选中其中一次，然后在详情选 **Actions → Duration distribution**。

1. 面板显示 **2 calls**，列表按耗时从高到低显示 **9.129 µs** 和 **3.005 µs**，p99 为 **9.129 µs**。
2. 打开 **Duration bucket**，选择耗时较长的那一档。列表只剩慢的那次，但标题仍是 **2 calls**，p99 不变：耗时档位只缩小列表和导出范围，不重新计算分位数。
3. 点 **Export calls CSV**。应只有一条数据，`duration_ns=9129`、`trace_line=645`、`duration_basis=measured`。菜单将上界舍入显示为 `< 9.129 us`，而 CSV 中未舍入的 `bucket_upper_ns` 略大于 `9129`。核对是否落在档内，用 CSV 的左闭右开边界，不要用菜单标签反算。
4. 选回 **All durations** 再导出，得到两次调用（`trace_line` 为 `645` 和 `705`）。如果想改变分位数的统计范围，可选调用点或修改共享筛选；只切换耗时档位不会改变范围。

这里的两次调用只用于核对面板行为，不能用来判断生产负载的长尾。其他控件见[耗时分布](guide.cn.md#72-耗时分布h)。

### 按原始时间戳定位

在同一份示例中，**Text** 第 644 行的返回时间是 `218.283057`。要在时间轴上查看这次调用附近的区间：

1. 打开 **Timeline → Tools → Go to…**。先在 **Coordinate basis** 选 **Recorded timestamp**，再在 **Start / center** 输入 `218.282980`，在 **End (optional)** 输入 `218.283058`，点 **Go**。此模式下不写单位就按记录时钟的秒数解析，不是日历时间。
2. 切换到 **Offset from report origin** 时，同一区间是 `815 us` 到 `893 us`。不要把原始时间戳直接填到偏移模式：那里省略单位按纳秒解析。两种写法都只移动视窗，不改变选中的调用；要选调用，请点切片或用 **Find function**。

对话框没有 **Recorded timestamp** 时，先[检查坐标模式](guide.cn.md#610-精确定位go-to)。如果已经找到函数的 Text 行，可在该行上按 `Alt+Enter` 跳转，不必换算时间戳。

### 让报告打开时停在指定区间

如果要发给同事一份打开就能看到问题区间的报告，但仍需要区间外的上下文，用 `--initial-timeline-range`，不要用 `--time-range`。从仓库根目录运行：

```bash
fgreport -P -o sendto-focused.html samples/sample_io.txt -- --no-config --initial-timeline-range 218.283005:218.283025
```

打开 `sendto-focused.html`：报告直接进入 **Timeline**，视野是 `sendto` 中间的 20 µs，但仍保留完整报告的 485 次调用和 **Text**。点 **Fit trace** 回到全览，再用 **Find function** 搜索 `^__x64_sys_recvfrom$`，还能找到两次区间外的调用。初始视野不是范围汇总选区，也不会缩小要分享的数据。

两个边界都用**记录时钟的绝对时间戳**；小数不带单位时按秒读。不要直接填范围 CSV 的 `range_start_ns` 和 `range_end_ns`，它们是相对报告起点的坐标。时间轴没有共同的绝对时钟时，可用 `fit` 打开默认概览，而不是填写绝对区间。

### 从选区生成小报告

**浏览器的范围汇总会计入重叠部分的耗时；`--time-range` 按调用树的起点保留整棵树。** 以上面的 `sendto` 为例，它在 `218.282983` 进入、`218.283057` 返回。如果只取中段 `218.283005` 到 `218.283025`，浏览器汇总仍有重叠耗时，但这样裁剪会把整次调用去掉。

从仓库根目录运行这两条命令，保留同一个结束边界，只把开始边界移到入口之前：

```bash
fgreport -P -o sendto-middle.html samples/sample_io.txt -- --no-config --time-range 218.283005:218.283025
fgreport -P -o sendto-with-entry.html samples/sample_io.txt -- --no-config --time-range 218.282980:218.283025
```

第一份没有 `sendto` 或其他调用，且未生成 Timeline；第二份保留 `sendto` 及其子调用。在第二份报告的 **Text** 里仍能看到 `218.283057` 的返回，即使它晚于裁剪的结束边界。分析自己的记录时，到原报告的 **trace lines** 核对要保留的根调用入口，在**同一份原始记录**上用记录时钟的时间戳裁剪。若只想查看当前报告中的一段时间，用 **Go to…**，不必裁剪。

#### 没有时间戳时为什么裁不动

**耗时不是时间戳。** 下面的记录有 `5 µs` 和 `3 µs` 两个调用耗时，却没有入口发生的时间。在新的工作目录运行，不需要采集权限：

```bash
cat > untimed.txt <<'EOF'
# tracer: function_graph
  0) worker-42 |   5.000 us    |  first_job();
  0) worker-42 |   3.000 us    |  second_job();
EOF
fgreport -P -o untimed-trim.html untimed.txt -- --no-config --time-range +1ms:+2ms
fgreport -P -o untimed-absolute.html untimed.txt -- --no-config --initial-timeline-range 100:101
fgreport -P -o untimed-fit.html untimed.txt -- --no-config --initial-timeline-range fit
fgreport -P -o untimed-tree.html untimed.txt -- --no-config --graph '^second_job$'
```

- **`untimed-trim.html`：** 终端显示 `kept 3 of 3 lines`，其中一行是文件头。在 Timeline 的 **Find function** 中搜索 `^first_job$` 和 `^second_job$`，各有一次匹配。没有入口时间戳的根调用不因 `--time-range` 被排除，其他筛选条件仍然有效。
- **`untimed-absolute.html` 与 `untimed-fit.html`：** 前者提示 `initial Timeline range requires a shared absolute trace clock`，退回默认概览；两份都直接打开 Timeline。`compressed time (no timestamps)` 表示横轴把同一任务的调用按耗时首尾相接，并不表示两次调用之间没有停顿。
- **`untimed-tree.html`：** 只需缩小到目标调用树时，可按函数裁剪，不依赖时间戳。Timeline 和 Text 只保留 `second_job` 的调用。

要按真实时间定位或裁剪，需拿到含入口时间戳的原始记录；如能重新采集，请[核对 `funcgraph-abstime`](guide.cn.md#33-每个选项影响报告的哪部分)。不能用压缩时间轴的位置换算丢失的时间戳。

## 有调用点偏移却没有源码位置

在仓库根目录从 `samples/sample_io.txt` 生成一份不带内核镜像的报告。不用重新采集，也无需 root：

```bash
fgreport -P -o kernel-address-only.html samples/sample_io.txt -- --no-config
```

1. 在 `kernel-address-only.html` 的 **Timeline → Find function** 输入 `^filemap_get_pages$`，按 Enter。详情的 **caller site** 是 `filemap_read+0xd9/0x370`，没有 `文件:行号`，**Call stack** 显示 `Source unavailable`。
2. 点详情的 **trace lines → line 40** 打开 **Text**。入口行末尾的 `/* <-filemap_read+0xd9/0x370 */` 证明这次调用记录了返回地址。不要把参数里的十六进制指针当成调用点。
3. 打开仓库里的[带源码版本](../sample.html)，定位同一次调用。任务仍是 `demo_io-613`，入口仍是第 40 行，**caller site** 多了 `mm/filemap.c:2853`。在详情中向下滚动到 **Call site source**，若折叠则展开。源码块显示的 `+0xd8` 是查行号时用的返回地址前一字节，不是另一条记录，也不一定是调用指令的起始地址。

分析自己的记录时，先查原始入口行。**有 `调用者+偏移/大小`，却没有 `文件:行号`**：先[核对匹配的调试镜像和行号表](guide.cn.md#核对内核镜像与行号表)，不必先重采。**这次调用没有可用的返回地址**：只提供源码树不能恢复调用行；若需要调用点证据，重新录制时[核对 `funcgraph-retaddr`](guide.cn.md#33-每个选项影响报告的哪部分)。**已有行号却只缺正文**：转去[排查源码文件或报告资源](viewer.cn.md#有行号却看不到源码)。

## 读懂共享的内联上下文

打开[纯内核态示例](https://pengdonglin137.github.io/FuncGraph/sample.html)或[离线 HTML](../sample.html)。只看到一个 `new_sync_read` 内联帧，是否意味着里面的读操作被合并了？

1. 在 **Timeline** 打开 **Inline**，在 **Find function** 输入 `^filemap_read$` 并按 Enter。
2. 查看 **Call stack**（若折叠则展开）。`new_sync_read` 只出现一次，但 `ext4_file_read_iter`、`generic_file_read_iter` 和 `filemap_read` 三条实测调用都还在。
3. 保持选中 `filemap_read`，关闭 **Inline**。图上的内联切片消失，但 **Call stack** 里仍能看到 `new_sync_read` 和原来的三条实测调用。再次开启 **Inline** 即可恢复切片。这个开关只改变图上的显示，不改变记录或源码上下文。
4. 在详情中核对 **Shared return-site source**。多条记录共用同一个返回地址，因此复用同一份内联源码上下文。要分清共享源码与尾跳转证据，再看[下面的两份报告对照](#用-text-区分共享返回地址和尾跳转)。

在 **Find function** 试搜 `^new_sync_read$`：即使调用栈里有这个名字，样例也会显示 `0 calls`。Find 只搜索实测调用，不搜索内联帧。重新搜索 `^filemap_read$` 即可回到这个共享调用栈。

内联切片覆盖的是其中实测调用的跨度，不是内联代码的完整执行区间。切片窄到放不下名字时，放大或悬停查看，不要数可见标签来判断调用次数。自己的报告若没有 **Inline** 按钮，先[核对源码和内联证据](guide.cn.md#核对源码和类型)。

### 用 Text 区分共享返回地址和尾跳转

在下面两份报告都用 **Find function** 找到 `^filemap_read$`。先看详情，再点所选调用的行号跳到 **Text**，往上看紧邻的两条入口：

| 报告 | 点哪一行 | 能看到什么 |
| --- | --- | --- |
| [纯内核态示例](https://pengdonglin137.github.io/FuncGraph/sample.html) | **line 39**，核对第 37–39 行 | 三个不同的入口都记录了 `vfs_read+0x208/0x330`。详情还有 **tail jump (static)**：在提供的二进制里找到了 `generic_file_read_iter` 跳向 `filemap_read` 的指令，并非本次运行录到了这条跳转。 |
| [混合示例](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html) | **line 83**，核对第 81–83 行 | 也是三个入口、同一个返回位置和一份共享内联上下文，但没有静态跳转标记。没有标记不等于没有尾调用。 |

核对自己的报告时，**数原始入口来区分调用，用共享返回地址来解释源码为什么只显示一次**。即使两者都吻合，也不能把共享地址当成运行时尾跳转证据。想另外检查二进制时，再看[可选的尾调用静态分析](guide.cn.md#可选尾调用的静态证据)。

在 KernelShark 中，可以[用 **Original events → Entry event** 做同样的核对](../integrations/kernelshark/preview-guide.md#看起来有重复调用时怎么核对)。

### 导出带内联上下文的调用栈

按上面的步骤打开 **Inline** 并选中 `filemap_read`，然后点 **Call stack** 旁的 **Export stack CSV**。导出的调用栈中，这连续四行对应两种不同的证据：

| `function` | `kind` | 纯内核态示例的 `trace_line` | 混合示例的 `trace_line` |
| --- | --- | --- | --- |
| `new_sync_read` | `inline` | 空 | 空 |
| `ext4_file_read_iter` | `traced` | `37` | `81` |
| `generic_file_read_iter` | `traced` | `38` | `82` |
| `filemap_read` | `traced` | `39` | `83` |

关闭 **Inline**，保持选中同一次调用并再次导出，内联行和三条实测记录仍然相同。**Export stack CSV** 导出的是调用上下文，不是当前图上可见的切片。

内联行的 `source_file` 和 `source_line` 指向 `fs/read_write.c:493`。它的 `recorded_slice_index`、`duration_ns` 和 `self_ns` 都为空：没有独立记录的入口，耗时未测量，不是零。三个实测行的 `call_site` 都是 `vfs_read+0x208/0x330`，但 `trace_line` 各不相同。在**导出所用的同一份报告**里打开 **Text**，即可按这些行号核对入口。`source_line` 是源码行号，`trace_line` 是记录行号。

要核对**哪条调用提供了共享源码上下文**，对照这三个实测行的两列：

- 三行的 `source_context_owner_slice_index` 都等于 `ext4_file_read_iter` 那一行的 `recorded_slice_index`。在**同一份 CSV** 内对照即可，不要把这些索引当成记录行号。
- `source_context_basis` 在 `ext4_file_read_iter` 行是 `recorded_return_site`，另外两行是 `shared_recorded_return_site`。这说明源码上下文被复用，不表示实测调用被合并。

对 `filemap_read` 而言，只有纯内核示例的 `relationship` 为 `tail_jump_evidence`，`relationship_basis` 为 `supplied_binary_static`。这和共享来源是两类证据：前者说明提供的二进制含有跳转，不能证明这次记录走过了该指令。

交接 CSV 时注明来自哪份报告、选中了哪次调用。发送前检查 `args`、`pid`、`source_url` 等列是否适合分享。接收方[不用恢复原来的时间轴视图，也能核对入口和返回](#用-csv-行号核对-text)。

## 读懂一次 off-CPU 等待

打开[混合示例](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html)。要回答的问题是：这个 worker 等了约 240 ms，是不是已经可运行，却一直没分到 CPU？

1. 在 **Timeline** 点 **Fit trace**，再打开 **Tools → Tasks**。找到 `kworker/7:0`（PID `9405`），点 **Show**。报告会定位到该任务轨道，并缩放到该任务的记录范围。
2. 点击 `kworker/7:0` 轨道名下方长条形等待段的中间。**Wait chain** 标题区域显示 **Switch-out → wakeup**，整段约 **239.9 ms**。若没看到这条，先确认 **Tools** 里的 **Off-CPU** 已开启。
3. 看首行的 **wake latency** 和 **run again on**（窄窗可点 **All columns**）：**14.69 µs**、**CPU 7**。唤醒者一栏是 `demo_mixed` 的 **softirq** 上下文，不能据此认定它的应用代码直接唤醒了 worker。约 239.9 ms 几乎都发生在任务可运行之前；只有 14.69 µs 是可运行但还没得到 CPU 的时间。

想核对数值，可以用 **Export chain CSV**。在 `link_kind=selected` 行，`wait_end_ns − ready_time_ns` 为 `347566289 − 347551604 = 14685 ns`。不要用 `wake_time_ns` 代替 `ready_time_ns`：该列在此例记录的是较早的 `sched_waking` 请求，不是 `sched_wakeup` 标记的可运行边界。自己的导出里遇到空白或零值时，参见[等待链](guide.cn.md#75-等待链点击-off-cpu-段)。

**对照一条换出时就可运行的等待。** 打开 **Tools → Tasks**，找到 `demo_mixed`（PID `9416`），点 **Show**。再打开 **Tools → Go to…**，以报告起点为基准，起止分别填 `107.60 ms` 和 `107.68 ms`。点该轨道的 **Preempted** 段（先悬停核对标签）。这段是 **24.82 µs**，状态为 `R+`，在 **CPU 7** 恢复，但没有唤醒延迟：任务换出时已经可运行，并没有睡着等另一次唤醒。

### 在 Text 核对等待边界

如果报告由支持回放的版本生成，可在 **Wait chain → Replay wait** 依次选中四个停靠点，再点 **Open line … in Text**。选 **Runnable → Zoom to phase** 可以把末尾约 **14.69 µs** 的就绪等待单独放大。

在同一份混合样例中先切到 **Text**。如果事件被隐藏，把 **Events: hidden** 切到 **Events: shown**；如果有已应用的 **Filter**，先清除。把地址末尾的 `#…` 替换为 `#L22`（没有就追加），即可找到长等待末尾的三条连续事件。换出记录在第 11 行，可用 `#L11` 跳回去。

| Text 行号 | 记录时间（秒） | 核对什么 |
| --- | --- | --- |
| 11 | `88350.920207175` | `sched_switch`：`prev_pid=9405`、`prev_state=I`，worker 从 CPU 换出。 |
| 22 | `88351.160092216` | `sched_waking`：`pid=9405`，发出唤醒请求。 |
| 23 | `88351.160109750` | `sched_wakeup`：`pid=9405`，记录到 worker 已可运行。 |
| 24 | `88351.160124435` | `sched_switch`：`next_pid=9405`，worker 在 CPU 7 恢复运行。 |

第 24 行减第 23 行是 **14.685 µs**，与 **Wait chain** 一致；第 24 行减第 22 行却是 **32.219 µs**，不能当作可运行后等待。Text 显示采集时的时间戳，上述 CSV 用的是相对报告起点的纳秒；比较时用同一种坐标相减。

查自己的记录时，可先用 **Event type** 缩小到这些调度事件，再核对正文里的 `pid`、`prev_pid` 和 `next_pid`。左侧 PID 列不一定是这些事件涉及的目标任务：样例第 22–24 行左侧都是 `9416`。此时按左侧 PID 筛选 `9405` 会保留换出记录，却隐藏另外三条证据。

#### 按事件名查找唤醒记录

仍用这份混合样例。在 **Text** 确认 **Events: shown**，展开 **Filter**（若未展开），输入 `event:="sched:sched_wakeup"`，点 **Apply**。结果保留 7 条唤醒事件，包括第 23 行：左侧 PID 是 `9416`，事件正文才写着目标 `pid=9405`。这个条件不匹配第 22 行的 `sched_waking`。

试着加上 `AND pid:="9405"` 再点 **Apply**：结果变成零行，因为 `pid:` 匹配左侧记录 PID，不匹配事件正文。核对完点 **Clear**，即可继续读第 22–24 行。大报告可以在 **Windowed Text** 中用同一过滤方式，不必切换到 **Full Text**；浏览器查找漏掉尚未挂载的行，不能证明事件没录到。

如果输入是 trace-cmd `.dat`，而且确实需要一份较小的报告，可以[按 PID 裁剪并保留调度证据](raw-input.cn.md#按-pid-裁剪时保留等待证据)。这与 Text 的 `pid:` 筛选不同。

### 没有记录到等待结束时

在同一份混合示例里，打开 **Timeline → Tools → Tasks**，找到 `ksoftirqd/7`（PID `54`），点 **Show**。关闭 Tasks 面板，给图表留出空间。在该轨道右侧较长的等待段悬停，确认提示 **resume not recorded** 后点击。**Wait chain** 显示 **≥ 416.9 ms**，不是一次实测完成的 416.9 ms 等待。

点 **Export chain CSV** 核对：`wait_start_ns=287937036` 是记录到的换出时刻，`waited_ns=416903701` 是从换出到报告边界的跨度，`end_status=trace_end_lower_bound` 解释了为什么 `wait_end_ns`、`resume_cpu` 和 `wake_latency_ns` 都为空。报告里有 `sched_switch`，但没有与**这次等待**对应的换入事件。在 **Text → Event type** 看到事件数，不能证明这次恢复已经录到。

分析自己的 trace 时，先核对采集范围、检查是否有丢失记录的警告，再判断能否把这段跨度当成实际等待的下限。不要把报告边界当成恢复时刻，也不要把空白延迟当成零。详见[核对采集证据](guide.cn.md#核对采集证据)。

## 找到没有记录到函数调用的任务

打开[纯内核在线示例](https://pengdonglin137.github.io/FuncGraph/sample.html)或[离线 HTML](../sample.html)。即使没有函数切片，报告里也可能有这个任务的调度记录。

1. 在 **Timeline → Tools → Tasks** 点 **Reset**，清除任务列表的筛选条件。窄屏上先打开 **Filters**。在 **Find** 输入 `bash`，会同时找到 `bash 552` 和 `demo_io 613`：Tasks 也匹配记录中的旧名称，可用 PID 区分两行。
2. 勾选 **Matching calls only**，`bash 552` 会消失。取消勾选，改搜 `552`：这一行的 **calls** 是 `0`，但 **runs** 是 `1`。点 **Show** 显示该任务并把它的轨道范围放进视野。此时不会选中函数；零调用仅表示报告没记录到该任务的调用，不等于任务没有执行函数。
3. 切到 **Text**，必要时打开 **Events: shown**，再在报告地址末尾加 `#L738`。在 CPU 1 的 `218.283234` 处，`sched_switch` 正文中有 `next_pid=552`。左侧 PID 是 `0`，因为这条记录从 idle 切出。要找恢复运行的任务，看事件正文，而不是左侧 PID。

分析自己的 trace 时，用同一次采集里的线程 ID。如果 **Reset** 后 Tasks 仍没有对应行，先查原始事件，再核对生成报告时是否用了 `--pid`、CPU 或时间限制。对 `.dat`，可[在原始缓冲区里直接查事件](raw-input.cn.md#核对原始记录里的事件)。在浏览器清除筛选不能找回生成时裁掉的记录。

## 核对 CPU 轨道的证据

CPU 轨道显示该 CPU 上的调度记录或观测，函数切片则以函数入口和返回为边界。先用[在线混合报告](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html)或[离线 HTML](../sample_mixed.html)核对一次换入：

1. 在 **Timeline → Tools → Go to…** 选择以报告起点为基准，起止分别填 `430.70 ms` 和 `431.30 ms`。在顶部 **CPUs** 的 **CPU 4** 行中间悬停，提示显示 **demo_mixed 9416**、**recorded on CPU 4**，起点约 `430.6 ms`。
2. 点击该段会打开只含这个任务的 **Tasks**，时间范围不变；这个时刻没有重叠的已记录调用，所以不会选中 `main`。不要把 CPU 段起点当成函数入口。
3. 切到 **Text**，在同一份报告的地址末尾定位 `#L31`。`88351.243153487` 的 `sched_switch` 记录在 CPU 4，正文中的 `next_pid=9416` 才是换入的任务。提示里的 **recorded on CPU** 不保证每条带的两端都有配对的切换记录；要确认边界，以实际事件为准。

**对照只有 CPU 标记的记录。** 在仓库根目录用已有测试记录生成报告，不用重录或准备内核镜像：

```bash
fgreport -P -o cpu-observed.html tests/data/vm72_full.txt -- --no-config
```

打开 `cpu-observed.html`，同样用 **Go to…** 查看 `50 us` 到 `150 us`，在 CPU 4 行中间悬停。这次提示是 **bash 736**、**observation span on CPU 4**，从 **first observed** 到 **last observed** 约 `198.2 µs`。它只表示带 CPU 编号的记录跨了这么久，不能证明任务连续运行了这么久，也不能用它确定任务的启动或退出时间。

### 核对跨 CPU 的调用

在新的工作目录运行这个合成示例。`handle_job` 在 CPU 0 进入，子调用 `resume_job` 和匹配的返回都在 CPU 1；中间没有调度事件。`after_job` 是随后在 CPU 1 进入的另一个根调用：

```bash
cat > migrated-call.txt <<'EOF'
# tracer: function_graph
  100.000000 |   0) worker-42 |  ..... |               |  handle_job() {
  100.000250 |   1) worker-42 |  ..... |   2.000 us    |    resume_job();
  100.000500 |   1) worker-42 |  ..... |  500.000 us   |  } /* handle_job */
  100.000550 |   1) worker-42 |  ..... |   1.000 us    |  after_job();
EOF
fgreport -P --report-mode single -o migrated-call.html migrated-call.txt -- --no-config
```

1. 在 **Timeline → Tools** 把 **Color** 设为 **CPU**，在 **Find function** 搜 `^handle_job$` 并按 Enter。详情显示 `worker 42 on CPU 0`：这是入口记录的 CPU，不是整段 `500 µs` 的运行位置。
2. 在详情的 **trace lines** 分别核对第 2 行入口和第 4 行返回。两行都是 PID `42`，CPU 列分别是 `0` 和 `1`。可以确认端点的 CPU 不同，不能知道何时换入 CPU 1、期间有没有别的迁移或各 CPU 执行了多久。
3. 返回 Timeline，把 **Tools → Show calls and waits on** 设为 **CPU 1**。`resume_job` 和 `after_job` 还能找到，`handle_job` 不再匹配，因为该显示选项按每个调用的入口 CPU、每次等待的换出 CPU 选择，不按返回或恢复 CPU 选择。切回 **All CPUs** 就能再次找到 `handle_job`，无需重新生成报告。

**对照生成时裁剪和初始显示。** 在同一目录，用同一份输入再生成两份报告：

```bash
fgreport -P --report-mode single -o cpu-entry-0.html migrated-call.txt -- --no-config --cpu 0
fgreport -P --report-mode single -o cpu-display-0.html migrated-call.txt -- --no-config --initial-timeline-cpu 0
```

- `cpu-entry-0.html` 按根调用的入口 CPU 裁剪。Timeline 仍有 `handle_job` 和 CPU 1 上的 `resume_job`；Text 仍有 CPU 1 上的第 4 行返回。`after_job` 不在报告里，选 **All CPUs** 也不会恢复。
- `cpu-display-0.html` 仅以 **CPU 0** 打开 Timeline。`resume_job` 和 `after_job` 起初都不显示，但 Text 仍有这两条记录；切回 **All CPUs** 就能在 Timeline 找到它们。分析数据没有被裁掉。

需要确定何时换出和恢复时，去 **Text** 按任务 ID 匹配 `sched_switch` 中的 `prev_pid` 和 `next_pid`，分别读两条事件的 CPU 列。也可在已配对的等待条带上悬停，查看 `CPU … → CPU …`。只有函数记录时，不要用调用配色或条带宽度补算各 CPU 的执行时间。

## 区分生命周期事件与函数耗时

从仓库根目录读取[合成 JSONL 样例](../samples/sample_lifecycle.jsonl)。不需要 uftrace、root 或内核镜像：

```bash
fgreport -P -o lifecycle.html samples/sample_lifecycle.jsonl -- --no-config
```

1. 打开 `lifecycle.html`，在 **Timeline** 点 **Fit trace**，再打开 **Tools → Exec / exit**。按 **Task** 中的 TID 核对：`4200` 在 `+0 ns` 有 exec，在 `+1.500 ms` 有 exit。中间 `+900.0 us` 的 exit 属于 `4201`，不能和 `4200` 的 exec 配对。
2. 点最后一行 **Text** 列的 **line 7**，核对 `sched_process_exit` 正文里的 `pid=4200`。也可在面板点 **Export CSV**，对 `pid=4200` 的两行计算 `trace_time_ns` 之差：`1500000 − 0 = 1500000 ns`（**1.5 ms**）。不要用不同线程的行，也不要把 `timestamp_ns` 和 `trace_time_ns` 混减。
3. 返回 **Timeline**，在 **Find function** 搜索 `^main$` 并按 Enter。`main` 从 `+200.0 us` 开始，实测耗时 **600.0 µs**，不是 **1.5 ms**。

`exec` 表示新映像已装入，`exit` 表示该线程正在退出；这个差值既不包含 `exec` 之前的时间，也不表示最终回收时间或 CPU 用时。分析自己的记录时，先确认两行属于同一次运行；缺任一端点就不推算。只有用户态与内核态时钟已对齐时，才把 `main` 的位置与这两个内核事件放在同一时间轴上解读；若 CSV 显示 `clock_aligned=false`，不要跨时钟相减。

## 核对没有返回记录的调用

**切片右边的点线表示没有录到返回，不能把它的位置当成实测返回时刻。** 在空目录里运行下面的合成示例。只需要 `fgreport` 和浏览器，不用重新采集，也不用内核镜像。

```bash
cat > missing-return.txt <<'EOF'
# tracer: function_graph
  1.000020 |  0) worker-42 |  20.000 us |  finished();
  1.000040 |  0) worker-42 |               |  no_return_record() {
  1.000100 |  0) worker-42 |  10.000 us |    inner_step();
CPU:0 [LOST 7 EVENTS]
EOF
fgreport -P -o missing-return.html missing-return.txt -- --no-config
sed '/^CPU:/d' missing-return.txt > without-loss-note.txt
fgreport -P -o without-loss-note.html without-loss-note.txt -- --no-config
```

1. 在 `missing-return.html` 的 **Timeline → Find function** 搜索 `^no_return_record$` 并按 Enter。详情显示 **no exit**；**trace lines** 只指向入口，不指向返回。再搜索 `^finished$` 作对照：它的一条 **Text** 记录就是完整调用，实测耗时为 `20.000 us`。
2. 打开时间轴工具栏里的 **Notes**。`1 "LOST EVENTS" record(s)` 数的是丢事件**标记**，不是丢失的事件条数。**Text** 里的 `CPU:0 [LOST 7 EVENTS]` 给出 CPU 和报告的丢失数量，但不会指出丢了哪些记录，也不能证明这次返回正好丢了。
3. 在 `without-loss-note.html` 再搜 `^no_return_record$`。虽然 **Notes** 不再提示 `LOST EVENTS`，详情还是显示 **no exit**。没有丢事件提示，不代表每次调用都在采集窗口内完成。

**分析自己的记录时：** 不要把这种切片的宽度当成完整耗时，也不要据此确认回归。先核对入口和返回行、采集时的丢事件提示，以及调用是否跨过采集的起止边界。需要实测耗时时，重录一小段覆盖完整操作的记录；若仍有丢失，可缩小采集范围或用 `-b KB` 增大每 CPU 缓冲区。见[采集选项](guide.cn.md#31-用-fgcapture-采集推荐)。

## 区分临界区和调度请求窗口

打开[纯内核示例](https://pengdonglin137.github.io/FuncGraph/sample.html)。这里有关抢占 **34 µs** 的区间，也有 **3 µs** 的调度请求窗口。先核对它们各自发生在哪个任务、哪个时段，不要直接认定前者拖住了后者。

1. 在 **Timeline → Tools → Analyze → Critical sections** 选 **preempt off (11)**，按 **duration** 降序。最长一行是 `demo_io`（PID `613`），**34.00 µs**，开始与结束列都是 `__local_bh_enable_ip`。点最左边的耗时链接，在时间轴上定位该区间。`ip_rcv_finish` 排在 **top self (est.)** 首位，只表示估算的自身耗时最多，不表示它执行了关抢占操作。
2. 在临界区面板点 **Export CSV**。该行的 `start_line=464`、`end_line=629` 对应 **Text** 中的原始行。先切到 **Text**，再把报告地址末尾的 `#` 及其后内容改成 `#L464` 或 `#L629`（没有 `#` 就直接追加）。第 464 行是 `do_softirq` 入口，第 629 行是 `__local_bh_enable_ip` 返回。两行标记的是工具观察到的边界，不是实际关闭和开启抢占的指令位置。
3. 回到 **Timeline → Tools → Analyze → Scheduling latency**。按 **start** 升序，第一行是 **CPU 6 的 idle**，从报告起点后 **10 µs** 处开始，长度 **3 µs**，**ended by** 显示 `flag cleared`。该行 **top self (est.)** 为 `—`：没有可归到函数的自身耗时，不是窗口长度为零。它也不是 `demo_io` 在 **856 µs** 处的临界区。要核对结束处是否发生了任务切换，去 **Text** 看第 19 行的 `sched_wakeup`（带 `N`）和第 20 行的 `sched_switch`；`flag cleared` 并不表示未发生切换。

**怎么用在自己的记录上：** 先按任务、CPU 和时间查两类窗口是否有重叠，再核对原始 flags 与调度事件；即使重叠也不能单独证明因果。调度请求窗口从观察到 `need-resched` 开始，不等同于[任务唤醒后等 CPU 的时间](#读懂一次-off-cpu-等待)。详情见[临界区](guide.cn.md#73-临界区sections)和[调度延迟](guide.cn.md#76-调度延迟sched-latency)。

### 核对筛选前后的窗口

继续用同一份报告。你在 **Scheduling latency** 能看到两个调度请求窗口，但在 **Tools → Filter calls** 应用 `func:^ip_rcv_finish$` 后，面板显示 **0 need-resched windows**，**Export CSV** 也不可用。报告仍保留原来的窗口；只是在各自任务的时间轴上，没有与这两段窗口重叠的匹配调用。

1. 保持筛选，打开 **Tools → Analyze → Critical sections → preempt off (1)**，再点 **Export CSV**。剩下的区间仍是 `start_ns=856000`、`end_ns=890000`、`window_duration_ns=34000`。`top_1_function` 仍是 `ip_rcv_finish`，但原来排第二的 `process_backlog` 不再归入本次统计。筛选改变的是**保留哪些窗口、哪些调用参与自身耗时估算**，不是把窗口裁短。
2. 在 **Tools → Filter calls** 点 **Clear**，回到 **Scheduling latency**。两个窗口恢复，CPU 6 上的 idle 窗口仍是 **3 µs**，即使它的 **top self (est.)** 没有条目。只想定位一个函数又保留完整调度窗口时，用 **Find function**，不要应用共享筛选。

## 沿错误链核对返回值

打开[混合示例](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html)。要回答的问题是：第二次接收返回了 `-1`，整个操作也失败了吗？

1. 在 **Timeline → Tools → Analyze → Errors** 打开汇总。点 **Analyze** 下的 **Errors**，不是 **Overlay** 里同名的开关。唯一一组是 `recvfrom → udp_recvmsg → -11 EAGAIN`，`count` 和 `to user` 都是 `1`。点该行可定位到已跟踪的源头 `udp_recvmsg`；`to user` 只表示返回码传到了系统调用边界，不代表应用没有处理。
2. 在 **Find function** 输入 `^__x64_sys_recvfrom$`，按 Enter 依次查看两次调用。第一次返回 `512`；第二次返回 `-11 EAGAIN`，**Error chain** 显示 5 个内核帧。点第二次调用的 **trace lines → line 1475**，在 **Text** 核对 `__x64_sys_recvfrom` 的原始 `return -11`。
3. 回到 **Timeline**，搜索 `^receive_frame$`，按两次 Enter 到第二次调用（`2 / 2 calls`）。详情里是 `flags=64`、`user return -1`，调用点在 `demo_mixed.c:49`。向下滚动到 **User call site source**：调用者用了 `MSG_DONTWAIT`，并将 `-1` 且 `errno == EAGAIN` 的组合当作成功。点 **Parent**，确认调用者 `exchange_loopback` 的实测返回值为 `0`。

本例记录了内核的 `-11` 和用户函数的 `-1`，但没有直接记录用户态的 `errno`。结合调用点源码和调用者的返回值，才知道这里走了预期分支。排查自己的记录时，先核对是否有返回值及完整调用范围；**Errors** 里的 `unknown` 不等于“已处理”。详见[错误汇总的字段说明](guide.cn.md#74-错误汇总errors)。

## 选择搜索、筛选还是裁剪

打开[纯内核示例](https://pengdonglin137.github.io/FuncGraph/sample.html)。目标是先找到两次 `recvfrom`，再专看它们的调用树，同时知道怎样找回其它调用。

1. **只定位：** 在 **Timeline → Find function** 输入 `^__x64_sys_recvfrom$`，按 Enter。`1 / 2 calls` 表示选中了第一处匹配，页头仍是 `485 recorded calls`。搜索不会缩小 Text 或统计的范围。
2. **只看匹配的函数或调用树：** 在 **Tools → Filter calls** 输入 `func:^__x64_sys_recvfrom$`，点 **Apply**。显示 `2 of 485 calls`；切到 **Text** 可以看到两次调用的入口和返回，但看不到它们的 `udp_recvmsg` 子调用。回到 Timeline，把筛选改为 `graph:^__x64_sys_recvfrom$` 并应用，显示 `58 of 485 calls`，Text 中也能看到匹配树内的子调用。Timeline 会淡化未匹配的调用，调用栈仍可显示上下文。
3. **找回被隐藏的调用：** 筛选生效时，在 **Find function** 搜索 `^__x64_sys_sendto$`，会看到 `0 calls`。在 **Tools → Filter calls** 点 **Clear**，不改搜索词即可看到唯一一次匹配。`0 calls` 也可能只是当前筛选没有匹配，不一定是没录到。
4. **核对实际记录的名字：** 清除筛选后，搜索 `^inet_addr_hash$` 也会显示 `0 calls`，但改搜 `inet_addr_hash` 就能找到一次调用。在调用详情点 **Actions → Show recorded symbol**：标签省略了后缀，完整记录名是 `inet_addr_hash.isra.0`。只匹配这个名字时，用 `^inet_addr_hash\.isra\.0$`。

**确实需要一个较小的 HTML 时**，从仓库根目录运行以下命令，保留原始记录：

```bash
fgreport -P -o recv-only.html samples/sample_io.txt -- --no-config --graph '^__x64_sys_recvfrom$'
```

`recv-only.html` 的页头为 `58 recorded calls`，不是 `58 of 485 calls`。在这个新报告里清除筛选也找不回 `sendto`；它没有写入报告。生成前裁剪支持 ftrace 文本和可解码的 trace-cmd 容器；uftrace 目录和 JSONL 请使用浏览器筛选。只想调整打开时的视野，不想裁剪数据，见[初始视野示例](#让报告打开时停在指定区间)。

### 在同一个筛选中保留调用和事件

打开[混合示例](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html)，切到 **Text**，确认 **Events: shown**。展开 **Filter**，依次输入下面的条件，每次点 **Apply**：

| 条件 | 预期结果 |
| --- | --- |
| `func:^__x64_sys_recvfrom$ AND event:="sched:sched_switch"` | 0 行。这个条件要求同一行既是函数记录，又是调度事件。 |
| `func:^__x64_sys_recvfrom$ OR event:="sched:sched_switch"` | 18 行：两次调用各有入口和返回，加上 14 条切换事件。 |
| `(func:^__x64_sys_recvfrom$ OR event:="sched:sched_switch") AND cpu:="7"` | 8 行，都是 CPU 7 记录的切换事件。两次调用的入口和返回都记录在 CPU 4。括号让 CPU 条件同时约束两类记录。 |

重新应用第二条，切到 **Timeline**，在 **Find function** 输入 `^__x64_sys_recvfrom$` 并按 Enter。状态是 **1 / 2 calls**，不是 18 次调用：Text 统计行，Timeline 搜索调用。这些切换事件是供核对的上下文，不表示每条都与 `recvfrom` 有关；检查具体任务时，要看事件正文的 [`prev_pid` 和 `next_pid`](#在-text-核对等待边界)，不能只看左侧 PID。

### 找回被筛选隐藏的入口行

打开[纯内核示例](https://pengdonglin137.github.io/FuncGraph/sample.html)。这次只查返回错误的 `recvfrom`，再核对同一次调用的入口和返回。

1. 在 **Timeline → Tools → Filter calls** 应用 `ret:all AND func:^__x64_sys_recvfrom$`。显示 `1 of 485 calls`。在 **Find function** 输入 `^__x64_sys_recvfrom$`，按 Enter 选中唯一匹配。
2. 在详情的 **trace lines** 点 **line 731**，可在 **Text** 核对 `ret=-11`。点 **Return to Timeline**，再点 **line 705**：提示 `Line 705 is hidden by the current filter`。筛选匹配了这次调用的错误返回，并不等于入口行也匹配。
3. 点 **Return to Timeline**，在 **Tools → Filter calls** 点 **Clear**。搜索变成 `2 / 2 calls`，当前仍选中第二次调用。不用重新搜索或按 Enter，再点 **line 705** 就能读到原始入口行。

看到 `hidden by the current filter` 时，先清除或修改共享筛选，不必重新生成报告。如果清除后仍找不到[所需数据](guide.cn.md#判断数据在哪一步缺失)，再核对报告生成选项和原始记录。

## 用样例验证安装

激活虚拟环境后，用 Bash 运行下面的命令。不必检出仓库：当前目录已有 [sample_io.txt 原始文本](https://raw.githubusercontent.com/pengdonglin137/FuncGraph/master/samples/sample_io.txt) 时直接用其副本，否则用 `curl` 下载。每次在新目录保存样例和报告，不覆盖旧文件：

```bash
(
  set -e
  work=$(mktemp -d "$PWD/funcgraph-sample.XXXXXX")
  if [ -f sample_io.txt ]; then
    cp -- sample_io.txt "$work/sample_io.txt"
  else
    curl -fL -o "$work/sample_io.txt" https://raw.githubusercontent.com/pengdonglin137/FuncGraph/master/samples/sample_io.txt
  fi
  cd -- "$work"
  if ! grep -Fxq '# tracer: function_graph' sample_io.txt; then
    printf '%s\n' 'Expected the raw function_graph sample, not a web page.' >&2
    exit 1
  fi
  funcgraph --no-config --timeline --filter --report-mode single --output sample-report.html sample_io.txt
  printf 'Report: %s\n' "$work/sample-report.html"
)
```

只在命令成功后用浏览器打开最后 `Report:` 行指定的文件。在 **Timeline → Find function** 输入 `^__x64_sys_sendto$` 并按回车，应有一次匹配。不需要内核镜像或采集权限，命令也不读取本机配置。如果提示不是样例文本，请从原始文本链接重新下载，避免用 GitHub 文件预览网页代替。

## 离线复现

用发布页上的 FuncGraph 源码包（`funcgraph-VERSION.tar.gz`）或仓库副本。两者都包含示例
记录和两份现成的报告。只想离线查看时，用浏览器直接打开 `sample.html` 或
`sample_mixed.html`，不需要 Python、采集工具或服务器。

要重新生成报告，先安装命令行工具，再从源码包解压目录或仓库根目录执行以下命令。
只安装 wheel 不会把 `samples/` 放进当前目录。

```bash
mkdir -p build/examples
funcgraph --no-config samples/sample_io.txt --timeline --enable-fold --filter \
    --output build/examples/kernel.html
funcgraph --no-config samples/sample_mixed.jsonl --timeline --enable-fold --filter \
    --user-src samples --output build/examples/mixed.html
```

直接在浏览器打开两个 HTML。`--no-config` 避免个人默认配置引用其它内核。这两条命令
不会重建公开 HTML 中的内核源码和 BTF 类型信息；缺少匹配镜像时不猜测源码位置。
混合 JSONL 已保存参数和调用点元数据，因此无需本机 uftrace 即可读取。

| 报告 | 建议操作 | 核对内容 |
| --- | --- | --- |
| `kernel.html` | 搜索 `__x64_sys_recvfrom`，查看返回值 | 空队列的非阻塞接收返回 `-EAGAIN`，不是整次运行失败 |
| `mixed.html` | 选中 `dispatch_datagram` | 五个参数有名字和值，Call site 是 `send_frame+偏移/大小` |
| `mixed.html` | 分别选中两次 `receive_frame` | 调用行分别为 `demo_mixed.c:47` 和 `:49`，而不是函数入口 |
| `mixed.html` | 进入 `__x64_sys_sendto` | 匹配的用户 / 内核边界有分界标识，调用栈区分两种地址空间 |

这里的 `--user-src samples` **只适用于已有公开 JSONL**，其路径是 `demo_mixed.c`。
按[编译与采集案例](capture.cn.md#最短流程)新抓的记录通常保存 `samples/demo_mixed.c`，
应在仓库根目录传 `--user-src "$PWD"`。以记录中的路径为准；源码根不会重写路径。

### 单独保存一个任务的报告

在 `kernel.html` 的 **Text → Filter → cpu** 选择 CPU 6，可以找到 `demo_io`（PID 613）。另存一份报告，只保留这个任务的 `read` 调用树。第一条命令预览转换，第二条才写入文件：

```bash
fgreport -P -n -o build/examples/task.html samples/sample_io.txt -- --no-config --pid 613 --graph '^__x64_sys_read$'
fgreport -P -o build/examples/task.html samples/sample_io.txt -- --no-config --pid 613 --graph '^__x64_sys_read$'
```

### 用 fgreport 缩短命令与添加对比

```bash
fgreport -P samples/sample_mixed.jsonl -o build/examples/mixed-wrapper.html -- \
    --no-config --user-src "$PWD/samples"
fgreport -P -c samples/sample_io.txt samples/sample_io_slow.txt \
    -o build/examples/compare.html -- --no-config
```

`-P` 跳过内核预设选择；`--` 后是传给 `funcgraph` 的参数。把 `--user-src` 放在这里，
`--no-config` 也只禁止转换器加载 INI 设置。`fgreport` 自己仍会读取 INI；如果解析失败，
[直接运行转换器](guide.cn.md#配置文件无法解析时)。Compare 的基准是
`sample_io.txt`，当前记录是 `sample_io_slow.txt`；两份记录的内核与采集开销不同，
这里只演示交互，不应据此认定某次提交造成性能回退。

### 读 Compare 的次数和耗时

1. 用浏览器打开[现成的对比样例](https://pengdonglin137.github.io/FuncGraph/sample_compare.html)，或打开上一节生成的 `build/examples/compare.html`。点 **Compare**，在函数名筛选框输入 `^__x64_sys_read$` 并按 Enter；窄窗口先展开 **Filters**。
2. 保持 **subtract tracing overhead** 未勾选。两侧 **Calls** 都是 `1`，**Self time** 从 `529 ns` 上升到 `1.00 µs`（`+471 ns`），但 **Inclusive** 从 `6.02 µs` 降到 `5.84 µs`（`−182 ns`）。如果只显示一组耗时，可用指标菜单切换。
3. 改为筛选 `^__mark_inode_dirty$`。**Calls** 从 `1` 增到 `2`，**Inclusive** 从 `21.8 µs` 增到 `23.3 µs`。但 **Mean incl** 从 `21.8 µs` 降到 `11.6 µs`：累计耗时多了，观察到的单次平均耗时却没有变高。

这两份历史样例用来练习读表，不能用来归因。分析自己的数据时，先[确认两次采集是否可比](guide.cn.md#先确认两次采集是否可比)，再下结论。

### 区分两份同名记录

Compare 表头只显示文件名，不带目录，所以 `before/trace.dat` 和 `after/trace.dat`
都会显示为 `trace.dat`。在包含 `before/` 和 `after/` 的目录运行下面的命令，用临时软链接
区分基准和当前记录，不用重命名或复制原文件：

```bash
(
  set -eu
  trace=trace.dat
  labels=$(mktemp -d)
  trap 'rm -rf -- "$labels"' EXIT
  ln -s -- "$PWD/before/$trace" "$labels/base-$trace"
  ln -s -- "$PWD/after/$trace" "$labels/current-$trace"
  funcgraph --no-config --timeline --enable-fold --filter \
      --compare "$labels/base-$trace" --output compare-named.html "$labels/current-$trace"
)
```

打开 `compare-named.html` 的 **Compare** 页，表头应为 `base-trace.dat → current-trace.dat`，
`Δ` 是当前值减去基准值。命令退出时会清理软链接，生成的 HTML 不再依赖它们。
如果两个文件都叫 `trace.dat.gz`，将变量改为 `trace=trace.dat.gz`，让链接保留压缩后缀。
不同的名字只是区分两侧，不代表两次采集可比。两份 uftrace 目录仍应按
[先导出基线再对比的流程](uftrace.cn.md#对比两份-uftrace-采集目录)操作。

### 差值为零时仍可能有分布变化

**Compare 的 `changed only` 不比较分位数。** 在新的工作目录运行这个合成示例：两边都记录了五次 `work`，总耗时和最长一次都相同，但单次耗时分布不同。不用重新采集：

```bash
(
  set -eu
  make_trace() {
    printf '# tracer: function_graph\n'
    printf '  0) worker-42 |  %s us  |  work();\n' "$@"
  }
  make_trace 1.000 1.000 4.000 4.000 10.000 > base.txt
  make_trace 1.000 2.000 2.000 5.000 10.000 > current.txt
  fgreport -P -c base.txt -o compare-median.html current.txt -- --no-config --export current.csv
  fgreport -P -o base.html base.txt -- --no-config --export base.csv
)
```

1. 打开 `compare-median.html` 的 **Compare**。默认勾选 **changed only**，没有匹配行。取消勾选后能看到 `work`：**Calls** 都是 5，**Inclusive** 都是 20 µs，**Max** 都是 10 µs。此时点 **Export CSV**，`work` 的各项差值都是 0；这个 CSV 没有 p50、p90 或 p99。
2. 分别查看 `base.csv` 和 `current.csv` 中 `name=work` 的 `p50`，单位是 ns：**4000 → 2000**。第一次命令虽然生成了对比报告，`--export current.csv` 仍只导出 Current 的统计，因此需要单独导出 Base。

如果要验证典型调用或长尾，先选对应的分位数，再分别导出两侧。两边的采集范围和耗时来源也要可比；这个小样例只演示统计口径，不用来判断真实负载是否改善。

### 没有时间信息时只比较调用次数

下面的基准记录有一次 `work`，当前记录有两次，但都没有时间戳和耗时字段。无需实际采集：

```bash
(
  set -e
  mkdir -p build/compare-call-order
  cd build/compare-call-order
  printf '# tracer: function_graph\n 0)   worker-42   |  work();\n' > base.txt
  { cat base.txt; printf ' 0)   worker-42   |  work();\n'; } > current.txt
  funcgraph --no-config --timeline --compare base.txt \
      --output call-order-compare.html current.txt
)
```

打开 `build/compare-call-order/call-order-compare.html`，在 **Compare** 找到 `work`。**Calls** 是 **1 → 2**。两侧都是调用顺序模式，因此不显示 **time modes differ**，而是提示 **Call-order data: compare calls, not durations**。**Inclusive** 虽然显示 `1 µs → 2 µs`，却只是占位值。点 **Export CSV** 后，使用 `base_calls`、`current_calls` 和 `delta_calls`；不要拿 `delta_incl_ns=1000` 当作变慢的证据。

### 比较耗时前核对返回记录

先运行[缺少返回记录的样例](#核对没有返回记录的调用)。在同一目录，用 `without-loss-note.txt` 作 **Current**，再为同一个函数构造一份有返回记录的 **Base**：

```bash
cat > complete-return.txt <<'EOF'
# tracer: function_graph
  1.000020 |  0) worker-42 |  20.000 us |  finished();
  1.000040 |  0) worker-42 |               |  no_return_record() {
  1.000055 |  0) worker-42 |  10.000 us |    inner_step();
  1.000070 |  0) worker-42 |  30.000 us |  } /* no_return_record */
EOF
funcgraph --no-config --timeline --compare complete-return.txt \
    --output compare-missing-exit.html without-loss-note.txt
```

1. 在 `compare-missing-exit.html` 打开 **Compare**，筛选 `^no_return_record$`。**Calls** 是 `1 → 1`，**Inclusive** 却是 `30 µs → 70 µs`（`+40 µs`）。两份输入都有时间戳，所以没有 **time modes differ** 提示。
2. 切到 **Timeline**，搜索 `^no_return_record$`。当前调用显示 **no exit**。`70 µs` 是 FuncGraph 用来展示这次不完整调用的时间跨度，不是实测耗时。Compare 会把这段计入汇总，导出 CSV 也不会让它变成实测值。

分析自己的记录时，要分别核对两份输入：对比报告的 Timeline 显示的是 **Current**，不是 **Base**。如果目标函数在任意一侧缺少返回记录，先取得覆盖完整操作的记录，再用差值判断是否回归。

### 为什么扣除跟踪开销后差值会反转

在同一份 **Compare** 报告里筛选 `^__x64_sys_write$`。未勾选与勾选 **subtract tracing overhead** 时，各点一次 **Export CSV**；对应文件名以 `-raw.csv` 和 `-adjusted.csv` 结尾。两侧都只有一次调用，但 **Inclusive** 的差值方向相反：

| 口径 | 基准 `base_incl_ns` | 当前 `current_incl_ns` | `delta_incl_ns` |
| --- | ---: | ---: | ---: |
| 实测 | 39103 | 44999 | +5896 |
| 扣除估算的跟踪开销 | 18148 | 17258 | −890 |

表格和 CSV 变了，顶部 **traced time** 仍显示整份报告的实测汇总，不会随开关或函数名筛选变化。修正值不是在关闭跟踪后重新测出的值；两次采集的开销估算和调用树都可能不同。差值方向取决于修正时，不要只引用其中一列来下回归结论；把口径写清楚，先用相同采集设置复测。任一侧没有可用的开销估算时，不会出现修正开关。

### 只比较某个调用树

如果只想统计 **`sendto` 里的** `__rcu_read_lock`，在完整的 `build/examples/compare.html` 中先用 `^__rcu_read_lock$` 筛选 **Compare**，该行会显示 **25 → 28 次**。Compare 的筛选只选择函数行，不限制该行统计了哪些调用。在 **Timeline → Tools → Filter calls** 应用 `graph:^__x64_sys_sendto$` 再回到 Compare，仍是 **25 → 28**。缩放 Timeline 或使用 Timeline/Text 的共享筛选，不会改变 Compare 的统计。

要只统计 `sendto` 调用树中的调用，请用同样两份记录另生成一个报告，把 `--graph` 放在 `--` 后，让**两份输入**在转换时都按这一条件裁剪：

```bash
fgreport -P -c samples/sample_io.txt samples/sample_io_slow.txt \
    -o build/examples/compare-sendto.html -- --no-config --graph '^__x64_sys_sendto$'
```

在新报告应用同一个 Compare 筛选，**Calls** 就变成 **18 → 19**，**Export CSV** 中的次数也一样。清除浏览器筛选只能找回 `sendto` 调用树里的其他行，不能找回树外的调用。若还需要整份记录的统计，请保留完整报告。

### 按调用路径比较同一个函数

这对模拟记录里，`shared_step` 在请求路径变慢，在预热路径变快。两次调用的直接父函数都是 `dispatch_step`，看整体汇总或直接父函数名都分不出这两条路径。从仓库根目录运行，无需实际采集：

```bash
(
  set -eu
  mkdir -p build/examples/compare-callers
  cd build/examples/compare-callers
  make_trace() {
    cat <<EOF
# tracer: function_graph
  1.000000 |  0) worker-42 |               |  serve_request() {
  1.000001 |  0) worker-42 |               |    dispatch_step() {
  1.000002 |  0) worker-42 |  $1 us |      shared_step();
  1.000011 |  0) worker-42 |  10.000 us |    } /* dispatch_step */
  1.000012 |  0) worker-42 |  12.000 us |  } /* serve_request */
  1.000020 |  0) worker-42 |               |  warm_cache() {
  1.000021 |  0) worker-42 |               |    dispatch_step() {
  1.000022 |  0) worker-42 |  $2 us |      shared_step();
  1.000031 |  0) worker-42 |  10.000 us |    } /* dispatch_step */
  1.000032 |  0) worker-42 |  12.000 us |  } /* warm_cache */
EOF
  }
  make_trace 2.000 6.000 > base.txt
  make_trace 6.000 2.000 > current.txt
  fgreport -P -o base-stack.html base.txt -- --no-config
  fgreport -P -c base.txt -o all-callers.html current.txt -- --no-config
  fgreport -P -c base.txt -o dispatch-only.html current.txt -- --no-config --graph '^dispatch_step$'
  fgreport -P -c base.txt -o request-only.html current.txt -- --no-config --graph '^serve_request$'
  fgreport -P -c base.txt -o warmup-only.html current.txt -- --no-config --graph '^warm_cache$'
)
```

1. 打开 `base-stack.html` 和 `all-callers.html` 的 **Timeline**，分别查看基准和当前记录。带 Compare 的报告，其 Timeline 只显示 **Current**。
2. 在两份 Timeline 的 **Find function** 中输入 `^shared_step$`，按两次 Enter，每次跳转后查看 **Call stack**。**1 / 2 calls** 对应 `serve_request → dispatch_step → shared_step`，**2 / 2 calls** 对应 `warm_cache → dispatch_step → shared_step`。两次都在 `worker-42` 上，仅看直接父函数无法区分。
3. 打开四份带 **Compare** 的报告并筛选 `^shared_step$`。在 `all-callers.html` 和 `dispatch-only.html` 取消勾选 **changed only**，才能看到差值为零的这一行：

| 报告 | Calls（基准 → 当前） | Inclusive（基准 → 当前） | Compare CSV 的 `delta_incl_ns` |
| --- | --- | --- | --- |
| `all-callers.html` | 2 → 2 | 8 µs → 8 µs | `0` |
| `dispatch-only.html` | 2 → 2 | 8 µs → 8 µs | `0` |
| `request-only.html` | 1 → 1 | 2 µs → 6 µs | `4000` |
| `warmup-only.html` | 1 → 1 | 6 µs → 2 µs | `-4000` |

`--graph` 保留以匹配函数名为根的**所有调用树**，不能匹配一整条调用栈。因此，按 `dispatch_step` 裁剪仍保留两条路径。分析自己的记录时，选择能在两侧区分目标阶段的上层函数，再核对裁剪后的调用次数和调用栈。如果记录中没有这样的上层函数，可以[先按操作阶段对齐](#对比同一操作阶段而不是相同偏移)，或单独录制该阶段。这里的 `--graph` 命令适用于 ftrace 文本和解码后的 trace-cmd 数据，不适用于 uftrace 输入。

### PID 不同时怎么对齐任务

下面两份模拟记录中，名为 `worker` 的任务各调用了一次 `handle_job`。基准任务的 PID 是 `4100`，当前任务的 PID 是 `5200`。`fgreport -c` 会对两份输入应用同一个转换筛选条件，因此按当前 PID 筛选也会把基准侧的调用排除掉。

```bash
mkdir -p build/examples/compare-scope
cat > build/examples/compare-scope/base.txt <<'EOF'
# tracer: function_graph
  1000.000010 |   0) worker-4100 |   1.000 us |  handle_job();
EOF
cat > build/examples/compare-scope/current.txt <<'EOF'
# tracer: function_graph
  2000.000010 |   0) worker-5200 |   2.000 us |  handle_job();
EOF
fgreport -P -c build/examples/compare-scope/base.txt build/examples/compare-scope/current.txt \
    -o build/examples/compare-scope/by-pid.html -- --no-config --pid 5200
fgreport -P -c build/examples/compare-scope/base.txt build/examples/compare-scope/current.txt \
    -o build/examples/compare-scope/by-comm.html -- --no-config --comm '^worker$'
```

分别打开两份报告的 **Compare**，查看 `handle_job` 这一行：

| 报告 | **Calls**（基准 → 当前） | 怎么读 |
| --- | --- | --- |
| `by-pid.html` | **0 → 1** | 标成 **new** 是因为基准侧被筛掉了，不是第二次运行才出现了这个函数 |
| `by-comm.html` | **1 → 1** | 精确匹配任务名，两边的调用都保留了 |

只有当两份记录中的任务名都能唯一标识目标工作负载时，才适合用 `--comm '^worker$'`。如果有多个同名任务，先在两份记录中分别核对任务和操作起止，再各自截取或单独采集该操作后做对比。

### 核对同名符号是否来自同一模块

下面两份合成记录各有一次 `handle_packet`。原始记录标注了两个不同的模块，但 **Compare** 会合到同一个名字下。确保 `fgreport` 可用，再从仓库根目录运行：

```bash
(
  set -eu
  mkdir -p build/examples/compare-modules
  cd build/examples/compare-modules
  printf '# tracer: function_graph\n  1.000000 |  0) worker-42 |   2.000 us |  handle_packet [driver_a]();\n' > base.txt
  printf '# tracer: function_graph\n  1.000000 |  0) worker-42 |   6.000 us |  handle_packet [driver_b]();\n' > current.txt
  fgreport -P -o base.html base.txt -- --no-config
  fgreport -P -c base.txt -o compare-modules.html current.txt -- --no-config
)
```

1. 在 `compare-modules.html` 的 **Compare** 中筛选 `^handle_packet$`。表格显示 **调用次数 1 → 1**、**Inclusive 2 → 6 µs**，但不能据此认定同一个实现慢了 `4 µs`。
2. 分别在两份 HTML 的 **Timeline** 搜索 `^handle_packet$`，点 **trace lines → line 2** 跳到 **Text**。`base.html` 记录的是 `handle_packet [driver_a]`；`compare-modules.html` 显示 `handle_packet [driver_b]`，因为它的 Timeline 和 Text 只展示 Current。

分析自己的记录时，如果一行合并了不同实现，不要把差值归到某一个模块。把两边输入都缩小到需要核对的实现，或回到原始调用分别报告结果。记录没有标明模块时，模块身份仍未核实；名称和次数一样不够。

### 对比同一操作阶段，而不是相同偏移

两份样例各有一棵 `measured_operation` 调用树。基线在首个时间戳后 `20 µs` 开始，当前记录则在 `100 µs` 后才开始。用同一个相对时间窗，选中的不是同一段工作：

```bash
mkdir -p build/examples/compare-phase
cat > build/examples/compare-phase/base.txt <<'EOF'
# tracer: function_graph
  1000.000000 |   0) worker-4100 |   1.000 us |  setup();
  1000.000015 |   0) worker-4100 |   1.000 us |  poll_status();
  1000.000020 |   0) worker-4100 |               |  measured_operation() {
  1000.000021 |   0) worker-4100 |   2.000 us |    handle_job();
  1000.000024 |   0) worker-4100 |   4.000 us |  } /* measured_operation */
EOF
cat > build/examples/compare-phase/current.txt <<'EOF'
# tracer: function_graph
  2000.000000 |   0) worker-5200 |   1.000 us |  setup();
  2000.000015 |   0) worker-5200 |   1.000 us |  poll_status();
  2000.000100 |   0) worker-5200 |               |  measured_operation() {
  2000.000101 |   0) worker-5200 |   3.000 us |    handle_job();
  2000.000106 |   0) worker-5200 |   6.000 us |  } /* measured_operation */
EOF
fgreport -P -c build/examples/compare-phase/base.txt build/examples/compare-phase/current.txt \
    -o build/examples/compare-phase/by-offset.html -- --no-config --time-range +10us:+50us
fgreport -P -c build/examples/compare-phase/base.txt build/examples/compare-phase/current.txt \
    -o build/examples/compare-phase/by-operation.html -- --no-config --graph '^measured_operation$'
```

在 **Compare** 找 `measured_operation`。`by-offset.html` 的 **Calls** 是 **1 → 0**，显示 **gone**：第二份记录中操作开始得更晚，落在时间窗外。`by-operation.html` 的 **Calls** 是 **1 → 1**，**Inclusive** 为 **4 → 6 µs**。两侧都保留了子调用 `handle_job`，但不包含外层独立的 `poll_status` 调用。

分析自己的记录时，只有当调用树的入口在两次采集中都对应目标操作，才适合按树对比。先分别核对任务、上层调用和次数。如果其他阶段也会调用该函数，仅凭同名无法对齐，建议单独采集目标操作。这里的生成前筛选适用于 ftrace 文本和解码后的 trace-cmd 输入，不适用于 uftrace。

### 核对 new 和 gone 的含义

回到完整的 `build/examples/compare.html` 报告。在 **Compare** 中筛选 `^(__)?netif_skb_features$` 并按 Enter。把标签和 **Calls** 一起读：

| 记录中的函数名 | 基准 → 当前 | 标签 |
| --- | --- | --- |
| `__netif_skb_features` | `1 → 0` | **gone** |
| `netif_skb_features` | `0 → 1` | **new** |

打开 `samples/sample_io.txt`（基准）和 `samples/sample_io_slow.txt`（当前），分别搜索对应的函数名加 `(`，再看入口行 `/* <-… */` 中的调用者。两边都记录为 `validate_xmit_skb.constprop.0`。Compare 按记录中的函数名分组，不会把这两个名称配成一对。标签只说明哪一边录到了这个名称，不证明代码被删除、新增或重命名。比较耗时前，先核对两边的调用者和采集范围。

保持这个筛选，点 **Export CSV** 可导出这两行，`delta_calls` 分别为 `-1` 和 `1`。调用次数为零的一边，`base_mean_ns` 或 `current_mean_ns` 里的零是占位值，不代表实测到一次零耗时调用。基准值为零时，不要计算百分比涨幅。

## 合并同次采集的分文件

如果同一次采集按 CPU 保存为 `cpu0.txt`、`cpu1.txt`，把它们一次传给 `fgreport`。保留各文件原有的记录顺序、CPU 列和 `funcgraph-abstime` 时间戳，确保各文件使用的时间戳可直接比较。不需要先 `cat` 成一份：

```bash
fgreport -P -o merged.html cpu0.txt cpu1.txt -- --no-config
```

- 终端显示 **`merged 2 inputs by timestamp`** 时，打开 `merged.html`，在 **Timeline** 核对两个 CPU 的已知调用，再到 **Text** 按时间查看附近的原始行。合并按原记录时间戳交织，不会校准时钟、根据文件名补 CPU 编号或删除重复记录。不要同时传入全量文件和它的分文件。
- 两个文件的时间戳相同时，**Text** 按参数顺序排列并列的记录。互换文件顺序时这些行可能换位；这不能用来判断跨 CPU 的先后。
- 若看到 **`inputs without funcgraph-abstime: concatenated in the given order`**，工具只是按参数顺序拼接。即使 Timeline 仍显示时间，也没有恢复跨文件的时间顺序。不要用它推断先后或跨 CPU 等待；需要时间关系时，改用保留了可比较时间戳的记录。

如果这两份文件是两次采集，不要当作一条时间轴合并。想检查调用次数和耗时的变化，用 [Compare](#读-compare-的次数和耗时)；它不会把两次运行拼到同一条时间轴里。

### 合并后调用次数变多

先核对生成报告时传入的文件。常见情况是 `trace.txt` 已包含所有 CPU，却又传了 `cpu0.txt`，或通配符同时匹配了原文件和备份。即使终端显示按时间戳合并，同一条记录也会保留多份。不要按「同函数、同时间戳」删行：它们也可能是不同的实测记录。

如果还有同一次采集的全量文件，用它单独生成一份报告，不改旧报告，也不重录：

```bash
fgreport -P -o full-only.html trace.txt -- --no-config
```

先比较两份报告页头的 **recorded calls**；这个总数不受界面筛选影响。再到 **Text** 清除筛选，核对多出的调用是否也出现在重叠的输入文件里。如果确认输入重叠，保留这一份全量报告，或只用互不重叠的分文件重建。调用次数不同本身不能证明输入重叠；也要核对是否用了同一采集范围和生成选项。

## 选对导出方式

假设你要回答两个问题：**哪个函数累计耗时多？那次 `EAGAIN` 从哪里传出来？** 前者看每函数统计，后者要看逐次错误记录。

**批量统计：** 在仓库根目录运行以下命令。无需内核镜像，也不用打开生成的 HTML。

```bash
mkdir -p build/exports
funcgraph --no-config --export build/exports/functions.csv --output build/exports/functions.html samples/sample_io.txt
funcgraph --no-config --export build/exports/analysis.json --output build/exports/analysis.html samples/sample_io.txt
```

在 `functions.csv` 中，`__x64_sys_recvfrom` 的 `calls=2`、`total=12134`，即两次调用累计 12.134 µs。`errors=0` **不表示两次调用都成功**：此列统计该函数作为源头的非 minor 错误链，不计已传播到这里的错误。`analysis.json` 的 `errors` 列表仍能找到 `origin=udp_recvmsg`、`top=__x64_sys_recvfrom`、`errno=-11`、`fate=user` 的那条链。

**要回到具体记录：** 打开[纯内核示例](https://pengdonglin137.github.io/FuncGraph/sample.html)，在 **Timeline → Tools → Analyze → Errors** 打开汇总。**Export groups CSV** 给每组一行（这组 `chains=1`）；**Export occurrences CSV** 给每次出现一行，带 `origin_line=713`、`top_line=705`，可用同一报告的 Text 核对入口。两者都导出当前范围内的全部匹配项，不只当前页。

**结果少了？** Errors 的共享筛选匹配源头调用。筛 `func:^__x64_sys_recvfrom$` 时，该链不在导出范围；将条件换成 `func:^udp_recvmsg$` 或清除筛选，就能导出它。逐次 CSV 的 `filter` 列记录了导出时的条件；浏览器筛选不会回写命令行生成的文件。完整选项见[导出与自动化](guide.cn.md#9-导出与自动化)。

### 核对对比与导出是否都成功

同时使用 `--compare` 和 `--export` 时，命令行写出的统计只含 **Current**，不是 Base 和 Current 的差值。需要差值时，在生成的报告里用 **Compare → Export CSV**。

如果基线文件存在却无法解码，命令可能已经写出 Current CSV，却没有生成新的对比 HTML。如果复用输出文件名，看到的 HTML 可能是上一次的。把两个输出都写到新目录，仅在命令成功后才一起使用。把 `before.txt.gz` 和 `after.txt` 换成实际输入：

```bash
out=$(mktemp -d) &&
  fgreport -P -c before.txt.gz after.txt -o "$out/compare.html" -- \
    --no-config --export "$out/current.csv" &&
  printf 'Compare report: %s\nCurrent statistics: %s\n' "$out/compare.html" "$out/current.csv"
```

若终端提示 `cannot read comparison input`，先检查**基线**。不能仅凭 `current.csv` 存在就认为对比成功。

### 区分用户态和内核态同名函数

从仓库根目录运行。两份合成的 uftrace JSONL 都有一个用户态和一个内核态 `process_request`；不需要录制、安装 uftrace 或提供内核镜像。

```bash
out=$(mktemp -d)
fgreport -P -c samples/sample_same_symbol_before.jsonl -o "$out/compare.html" \
  samples/sample_same_symbol_after.jsonl -- --no-config --export "$out/functions.csv"
fgreport -P -o "$out/current.html" samples/sample_same_symbol_after.jsonl \
  -- --no-config --export "$out/analysis.json"
python3 - "$out/analysis.json" <<'PY'
import json
import sys

with open(sys.argv[1], encoding='utf-8') as stream:
    functions = json.load(stream)['functions']
row, = (row for row in functions
        if (row['space'], row['name']) == ('kernel', 'process_request'))
print(row['space'], row['name'], row['calls'], row['total'])
PY
printf 'Outputs: %s\n' "$out"
```

1. **只读当前记录：** `functions.csv` 与 `analysis.json` 的 `functions` 列表都有两行：`kernel` 的 `total` 是 `6000`，`user` 的是 `10000`，单位都是 ns。脚本应按 `(space, name)` 查找，不要按行号或只按 `name`；命令应打印 `kernel process_request 1 6000`。即使生成时传了 `-c`，命令行的 `--export` 仍只导出 Current。
2. **比较前后：** 打开 `compare.html`，在 **Compare** 的函数名筛选框输入 `^process_request$`；两行通过 `kernel`、`user` 徽标区分。看 **incl**：内核态从 **3 µs** 增至 **6 µs**，用户态仍是 **10 µs**。用户态的 **self** 从 **7 µs** 变为 **4 µs**，是因为被扣除的已跟踪子调用变长，不是这次用户态调用提前返回。
3. **导出前后差值：** 使用 **Compare → Export CSV**。这里函数列叫 `function`（不是 `name`），以 `(space, function)` 取行。内核态的 `base_incl_ns,current_incl_ns,delta_incl_ns` 是 `3000,6000,3000`；用户态对应 `10000,10000,0`。

### 在比较 CSV 之前核对耗时来源

函数统计 CSV 不带时间模式，也不标出估算耗时。下面三份合成记录都有一次 `work`：一份只有耗时值 `1.000 us`，一份只有入口和返回时间戳，一份只有空的耗时列。在仓库根目录用 Bash 运行；不需要采集或内核镜像。要检查 JSON 里的计时证据，需使用[支持证据字段的构建](guide.cn.md#9-导出与自动化)。

```bash
(
  set -e
  mkdir -p build/export-timing
  cd build/export-timing
  printf '# tracer: function_graph\n 0)   1.000 us   |  work();\n' > timed.txt
  printf '# tracer: function_graph\n1.000000 |   0)   worker-42   |  ...1. |               |  work() {\n1.000001 |   0)   worker-42   |  ...1. |               |  } /* work */\n' > from-timestamps.txt
  printf '# tracer: function_graph\n 0)               |  work();\n' > estimated.txt
  for run in timed from-timestamps estimated; do
      funcgraph --no-config --timeline --export "$run.csv" --output "$run.html" "$run.txt"
      funcgraph --no-config --timeline --export "$run.json" --output "$run.html" "$run.txt"
  done
  diff -u timed.csv from-timestamps.csv
  diff -u timed.csv estimated.csv
  funcgraph --no-config --timeline --compare timed.txt --output compare-timing.html estimated.txt
)
```

两条 `diff` 都没有输出：三个 CSV 的 `calls=1`、`p99=1000`。打开对应 JSON，先看 `meta.mode`，再看 `functions` 中 `name=work` 的 `estimated_calls`。在各 HTML 的 **Timeline → Find function** 搜 `^work$` 并按 Enter，从详情的 **trace lines** 跳到 **Text**，才能区分估算的来源：

| 文件名（不含后缀） | `meta.mode` | `estimated_calls` | Text 中 `1000` 的来源 |
| --- | --- | --- | --- |
| `timed` | `compressed` | `0` | 原始行没有时间戳，但直接记录了 `1.000 us`。 |
| `from-timestamps` | `abs` | `1` | 原始耗时列为空，工具用 `1.000001 − 1.000000` 秒计算，详情标为 **(estimated)**。 |
| `estimated` | `compressed` | `1` | 没有时间戳，耗时列也为空。**(estimated)** 标出的是显示占位值，不能当作实测 `1 µs`。 |

三个 JSON 中 `incomplete_calls` 都是 `0`：调用边界没有缺失，并不代表有可用的计时。`estimated_calls` 只能提示要核对，不能区分时间戳推算和占位值，也不会把估算耗时从 `p99` 中剔除。如果只有 CSV，或旧 JSON 没有这些字段，不要把证据未知当作 `0`；请用原记录重新导出，或请发送方核对原始行。

**再看 Compare。** 打开 `compare-timing.html`，进入 **Compare** 并取消勾选 **changed only**，才能看到零差值的 `work` 行。`timed.txt` 是 Base，`estimated.txt` 是 Current。两侧都能识别到耗时列（哪怕为空），所以同为 `compressed`，不显示 **time modes differ** 或 **Call-order data**。`work` 两边的 **inclusive** 都显示 `1.00 us`，**Export CSV** 也给出 `delta_incl_ns=0`。这里能确认的是两侧各记录了一次 `work`，**不能说耗时没变**。

即使在 `from-timestamps.html` 的 **Call stack → Export stack CSV** 中，`time_mode=abs`、`duration_basis=measured_duration` 也只表示坐标来自时间戳、耗时未扣除跟踪开销；**不证明原始行有耗时值**。要比较耗时，保留两份原始记录，先核对关键调用的耗时值或完整的入口、返回时间戳。证据不足时，只报告能确认的调用次数，或补采缺少的时间信息。

### 区分累计耗时、墙钟跨度和 CPU 时间

函数统计的 `total` 是该函数每次调用的耗时相加，不是把调用区间去重后测得的墙钟跨度。`self` 是逐次减去**已记录的直接子调用**后再相加，不扣除 off-CPU 等待。下面的合成记录可以离线验证，不需要采集权限：

```bash
(
  set -e
  mkdir -p build/export-overlap
  cd build/export-overlap
  cat > overlap.txt <<'EOF'
# tracer: function_graph
1.000000000 |   0)   worker-42   |  ...1. |               |  work() {
1.000000000 |   1)   worker-43   |  ...1. |               |  work() {
1.000001000 |   0)   worker-42   |  ...1. |               |  /* sched_switch: prev_comm=worker prev_pid=42 prev_prio=120 prev_state=D ==> next_comm=idle next_pid=0 */
0) worker-42 => idle-0
1.000003000 |   0)     idle-0    |  ...1. |               |  /* sched_switch: prev_comm=idle prev_pid=0 prev_prio=120 prev_state=R ==> next_comm=worker next_pid=42 */
0) idle-0 => worker-42
1.000003000 |   0)   worker-42   |  ...1. |   2.000 us   |    child();
1.000005000 |   0)   worker-42   |  ...1. |   5.000 us   |  } /* work */
1.000005000 |   1)   worker-43   |  ...1. |   5.000 us   |  } /* work */
EOF
  funcgraph --no-config --timeline --export overlap.csv --output overlap.html overlap.txt
)
```

在 `build/export-overlap/overlap.csv` 中，`work` 的 `calls=2`、`total=10000`、`self=8000`，耗时列单位是 ns。打开 `overlap.html`，在 **Timeline → Find function** 搜 `^work$`，按 Enter 查看两次调用：

| 数字 | 怎么核对 |
| --- | --- |
| 墙钟跨度 **5 µs** | 两个线程分别在 CPU 0、CPU 1 上，调用都从 `1.000000000 s` 到 `1.000005000 s`。 |
| `total` **10 µs** | 两次调用各 5 µs，重叠部分也分别计入每次调用。 |
| `self` **8 µs** | PID 42 减去 `child()` 的 2 µs，剩 3 µs；PID 43 没有记录到子调用，仍是 5 µs。 |

打开 **Off-CPU** 叠加层，查看 PID 42 在这次调用内的 **2 µs** 等待。这段等待仍计在该调用的 3 µs `self` 里，不能把 `self` 当成任务实际在 CPU 上执行的时间。若要分析任务何时运行或等待，查看[调度边界](#在-text-核对等待边界)，而不是用函数统计倒推。

### 导出一次调用的直接子调用

要核对一次 `vfs_write` 内的重复调用，不要用整份报告的每函数统计。打开[纯内核示例](https://pengdonglin137.github.io/FuncGraph/sample.html)，先清除共享筛选，再按以下步骤操作：

1. 在 **Timeline → Find function** 输入 `^vfs_write$` 并按 Enter，选中唯一的一次调用。在详情打开 **Explore all children**；窄窗口可从 **Actions** 菜单进入。
2. **Groups CSV** 有 5 行，每个函数一行，其中 `preempt_count_add` 的 `calls=2`。**Calls CSV** 有 7 行，每次直接记录的子调用一行。两种导出都不限于当前页，也不包含孙辈或合成的内联帧。
3. 只想核对两次 `preempt_count_add`？点该分组行里的 **Calls**，再点 **Calls CSV**。导出的两行都有 `parent_function=vfs_write` 和 `function_scope=preempt_count_add`，`trace_line` 分别是 `75`、`271`。回到同一份报告的 **Text**，用行号核对两条原始记录。

如果导出的行比预期少，先用 **All functions / reset** 清除本面板的函数范围和 **Find**。如果结果仍少，再查 **Tools → Filter calls**：共享筛选匹配的是子调用，不是父调用。比如 `func:^vfs_write$` 只匹配父调用，即使已打开子调用面板也会排除全部子调用。CSV 的 `shared_filter` 列会记录当时应用的条件。

## 复用内核预设

先完成[混合采集案例](capture.cn.md)，得到 `mixed.data/`。将下面变量设为**采集时**
内核对应的值，而不是分析机的当前内核。网页版本必须在所选仓库中真实存在；定制内核
可将 `KERNEL_WEB_REV` 设为上游基线，但应注明它和定制源码可能存在行号差异。

```bash
fgreport init target-kernel --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" \
    --source-rev "$KERNEL_REV" --source-browser github --source-browser-rev "$KERNEL_WEB_REV"
fgreport presets
fgreport -n -p target-kernel --uftrace mixed.data -o mixed-source.html -- \
    --user-src "$PWD"
fgreport -p target-kernel --uftrace mixed.data -o mixed-source.html -- \
    --user-src "$PWD"
```

`VMLINUX` 是带调试信息和所需 BTF 的匹配镜像；`KERNEL_SRC` 是对应源码目录；
`KERNEL_REV` 固定内嵌内核源码，`KERNEL_WEB_REV` 固定 GitHub 链接。
先用 `-n` 检查实际命令，再去掉 `-n` 执行。此例显式选择预设，不改变默认预设。
`--user-src` 仍单独传入，绝不借用内核源码根或内核网页链接。
只需要结构时用前面的无预设流程，不要凑一个不匹配的 `vmlinux`。

### 不切换分支，读取采集版本的内核源码

如果调用点已有 `文件:行号`，但源码正文对不上，先确认 `VMLINUX` 确实来自采集时的构建。将 `KERNEL_SRC` 指向含对应提交的本地 Git 仓库，`KERNEL_REV` 设为该构建的源码提交。将 `SOURCE_FILE` 设为仓库相对路径（如 `fs/read_write.c`），`SOURCE_LINE` 设为报告里的行号。`KERNEL_WEB_REV` 则是网页上能访问的版本；只有网页也有同一提交时才可用同一个值。进入 `trace.txt` 所在目录运行；`--fast` 需要 pyelftools，可在[安装 wheel](../README.cn.md#安装) 时加 `[fast]` 或 `[all]`。

```bash
git -C "$KERNEL_SRC" rev-parse --verify "${KERNEL_REV}^{commit}"
git -C "$KERNEL_SRC" show "${KERNEL_REV}:${SOURCE_FILE}" | nl -ba | sed -n "${SOURCE_LINE}p"
funcgraph --no-config trace.txt --timeline --enable-fold --fast --func-links \
    --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" --source-rev "$KERNEL_REV" \
    --source-browser github --source-browser-rev "$KERNEL_WEB_REV" --output pinned-source.html
```

在 `pinned-source.html` 的 Timeline 里重新选中同一次调用，核对高亮行是否与 `git show` 一致。`--source-rev` 从 Git 对象读取正文，不切分支；`--source-browser-rev` 只改外链，生成时不会访问该网页。定制提交只在本地时，优先核对内嵌正文，不要拿上游网页证明行号正确；如已有可访问的定制源码网页，可用自己的 `--base-url`。源码提交缺失时，先取得匹配提交或源码快照，不要改用分析机的 `HEAD` 猜测。版本匹配也不能补回记录中没有的调用点。

### 只修正内核源码外链，不改内嵌正文

如果源码面板的正文正确，但 ↗ 链接报 404 或打开了错误版本，先复制链接，对照采集时的构建核对仓库、版本、文件路径和行号锚点。上游网页能打开，也不证明它对应打过本地补丁的构建。

- **匹配的版本已发布：** 保留原来的调试镜像和内嵌源码选项。上游 GitHub 仓库用 `--source-browser github --source-browser-rev REV`；自建仓库用 `--base-url`。显式 `--base-url` 优先于内置网页设置。仅某个模块的链接有误时，还要检查该模块的 `--module-url` 映射。
- **没有匹配的网页：** 保留内嵌源码，去掉外链。沿用前例的变量和输入，另存一份报告：

```bash
funcgraph --no-config trace.txt --timeline --enable-fold --fast --func-links \
    --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" --source-rev "$KERNEL_REV" \
    --base-url '' --output offline-source.html
```

保留 `--base-url` 后面的空引号。此例也不读取可能提供模块链接的预设。在新报告选中同一次调用，确认仍能看到 `文件:行号` 和高亮源码，只是不再提供外链。这两种处理都不用重采。

## 大报告与本地查看器

在仓库根目录用小样例演练目录报告，再换成自己的大 trace：

```bash
mkdir -p build/examples &&
    funcgraph --no-config samples/sample_mixed.jsonl --timeline --enable-fold --filter \
        --user-src samples --report-mode sidecar --output build/examples/mixed.report &&
    fgview build/examples/mixed.report --open
```

用终端打印的本地 HTTP 地址打开，按 Ctrl+C 停止服务。给 `fgview` 传**目录**，不要传
`index.html`。默认先进入 Timeline；已保存的偏好或行号锚点可能直接打开 Text。
Text 首次访问时加载。**Full Text** 会渲染全部行；**Windowed Text** 只渲染一个窗口，
但仍用完整索引筛选。两者都不保证整体内存上限。参见[何时切换 Text 模式](viewer.cn.md#窗口化-text-与-full-text)。

也可只在完整 HTML 超过明确的字节阈值时切换；下面的 64 MiB 是示例，不是默认值：

```bash
fgreport -P --report-mode auto --sidecar-threshold 67108864 \
    samples/sample_io.txt -o build/examples/kernel-auto.report -- --no-config
```

小于或等于阈值时仍在该独立目录里生成单文件 `index.html`。目录输出不要与输入 trace
或源码混放。更多加载、取消、重试及只保留 Timeline 的选项见[查看器指南](viewer.cn.md)。

### 分享并重新打开 sidecar

**发送方：** 按[发送前清单](viewer.cn.md#只发送想分享的数据)核对，再从仓库根目录运行。示例用相同的样例和选项生成一份干净副本，不打包可能留有旧数据的 `build/examples/mixed.report`。自己的记录请替换输入和报告选项。如果已有同名压缩包或校验文件，请换一个新的 `archive` 名称。

```bash
(
  set -eu
  archive=mixed.report.tar.gz
  if [[ -e "$archive" || -L "$archive" || -e "$archive.sha256" || -L "$archive.sha256" ]]; then
    printf 'Choose an unused archive name: %s\n' "$archive" >&2
    exit 1
  fi
  stage=$(mktemp -d)
  trap 'rm -rf -- "$stage"' EXIT
  funcgraph --no-config samples/sample_mixed.jsonl --timeline --enable-fold --filter \
      --user-src samples --report-mode sidecar --output "$stage/mixed.report"
  tar -czf "$archive" -C "$stage" mixed.report
  tar -tzf "$archive"
  sha256sum -- "$archive" > "$archive.sha256"
)
```

发送前看 `tar -tzf` 的清单：应有 `mixed.report/index.html`、隐藏的 `.funcgraph-sidecar` 标记和**一份** `data-…/` 资源目录。`tar` 也会打包隐藏文件；如果看到其它记录、旧数据目录或私人文件，不要发送该压缩包。清单只核对有哪些文件，不能代替检查报告内容。

**接收方：** 保留原文件名，将同次传输的压缩包和 `.sha256` 放在同一目录。安装 FuncGraph 后，进入该目录用 Bash 运行：

```bash
(
  set -euo pipefail
  archive=mixed.report.tar.gz
  destination=received-report
  awk -v file="$archive" 'substr($0, 67) == file { entry = $0; count++ } END {
    if (count != 1) { print "Expected one checksum for " file > "/dev/stderr"; exit 1 }
    print entry
  }' "$archive.sha256" | sha256sum --check --strict -
  mkdir -- "$destination"
  tar -xzf "$archive" -C "$destination"
  fgview "$destination/mixed.report" --open
)
```

校验应显示 `mixed.report.tar.gz: OK`。如果 `.sha256` 写的是另一个压缩包，它不能用来核对当前文件。校验失败时请发送方重发两个文件。校验通过只表示字节一致，不证明文件来自谁；只解压可信的压缩包。如果已有 `received-report`，修改 `destination` 为新目录名，不要覆盖旧副本。

没有浏览器时，可先对解压出来的 `received-report/mixed.report` [校验当前入口引用的所有资源](viewer.cn.md#不用浏览器校验-sidecar)。

浏览器没自动打开时，用本机 `fgview` 打印的地址。用样例验证时，在 **Timeline → Find function** 搜索 `^receive_frame$`，走到 **2 / 2 calls**。滚动到 **User call site source**（若已收起就展开），确认高亮行有 `MSG_DONTWAIT`，再点 **trace lines** 下的 **line 1439**，Text 应定位到 `receive_frame` 的入口行。这样可以分别核对时间轴数据、内嵌源码片段和 Text，无需发送方的原始 trace 或源码树。

## 分享一条 Text 原始行

要让同事核对一次调用的原始返回值，发**同一份报告和行号**即可。用 [`sendto` 耗时例子](#从总耗时找到证据)演练：

1. 在 Timeline 选中 `__x64_sys_sendto`，点 **trace lines → line 644**。在 **Text** 核对返回时间 `218.283057` 和返回值 `512`。
2. 点 Text 行首的数字 `644`，复制以 `#L644` 结尾的地址。复制没成功时，从地址栏取 `#L644`，或直接把行号发给同事。自己还要继续看这次调用，可点标签旁的 **Return to Timeline**，不用重新搜索。
3. 接收方打开同一份报告，切到 **Text**，将地址末尾的 `#…` 替换为 `#L644`；没有片段就直接追加。离线 HTML 用接收方自己的文件地址；sidecar 用接收方运行 `fgview` 得到的地址，不要转发发送方的 `127.0.0.1` 地址。

行号不是源码行号，也不是调用序号。重新生成或裁剪后的报告可能不再对应这一行。链接只定位 **Text**，不会还原筛选或时间轴范围；要恢复这些，用[保存的视图](#交接分析现场)。如果报告显示 `Text omitted`，发送方须[重生成含 Text 的报告](guide.cn.md#报告缺少标签页)。

### 只复制原始行，不发送报告

如果对方只需要核对返回记录，可以只发检查过的纯文本，不发 HTML。用[纯内核在线示例](https://pengdonglin137.github.io/FuncGraph/sample.html)或[离线 HTML](../sample.html)试一遍：

1. 在 **Text → Filter** 应用 `ret:all AND func:^__x64_sys_recvfrom$`，核对返回行显示 `ret=-11`。入口行不符合这个筛选条件。
2. 点 Text 工具栏的 **Copy**（窄屏上在 **More** 里），按钮应提示 **Copied 1 lines**。先粘贴到纯文本编辑器，确认只有一行：时间戳 `218.283070`、任务 `demo_io-613`、`__x64_sys_recvfrom ret=-11`。点行号复制的是报告地址，不是行内容。
3. 发送前检查粘贴内容：它仍可能包含任务名、时间戳、参数或返回值。如果对方需要知道入口和其他调用为何没出现，在消息中注明筛选条件，不要把这一行当成完整的调用记录。

**Copy** 会复制未被筛选、折叠或 Events 开关隐藏的所有行，包括当前屏幕下方的行，但不会带上行号或展开的源码面板。只发摘录，不等于原 HTML 里的其他行已删除：清除筛选仍可看到它们。其他分享方式见[发送前清单](viewer.cn.md#只发送想分享的数据)。

### 用 CSV 行号核对 Text

收到[调用栈 CSV](#导出带内联上下文的调用栈)和对应报告后，在 CSV 中找到 `kind=traced` 的 `filemap_read` 行。这个调用有独立的入口和返回记录，分别由 `trace_line` 和 `exit_trace_line` 指向。打开**同一份报告**，把 `#L` 加行号附到地址末尾；如果已有 `#…`，就替换它。不用导入 Saved views。

| 报告 | CSV 中的 PID | 入口 | 返回 |
| --- | --- | --- | --- |
| 纯内核态示例 | `613` | `#L39`：`218.282940` | `#L57`：`ret=4096` |
| 混合示例 | `9416` | `#L83`：`88351.489548861` | `#L668`：`return 4096` |

核对高亮行的函数名和 PID，再使用返回值作为证据。两份报告都显示 `4096`，但不是同一次调用。如果只收到 CSV，或报告显示 `Text omitted`，请让发送方提供含 **Text** 的对应报告。

#### 返回行号为空，或两个行号相同

先看原始行，不要靠两列行号判断调用是否完整。在空目录生成一份小报告，不需要采集权限或内核镜像：

```bash
cat > stack-boundaries.txt <<'EOF'
# tracer: function_graph
  1.000020 |  0) worker-42 |  20.000 us |  finished(); /* ret=0 */
  1.000040 |  0) worker-42 |               |  no_return_record() {
  1.000100 |  0) late-43   |   8.000 us |  } /* only_return ret=0 */
EOF
fgreport -P -o stack-boundaries.html stack-boundaries.txt -- --no-config
```

在 **Timeline → Find function** 依次搜索表里的函数名并按 Enter。每次点 **Call stack → Export stack CSV**，检查选中函数的 `kind=traced` 行，再用最后一列的地址片段跳到 **Text**：

| 函数 | `trace_line` | `exit_trace_line` | `return` | 原始证据 |
| --- | --- | --- | --- | --- |
| `finished` | `2` | 空 | `0` | `#L2` 是一行完整调用：`finished();`、`20.000 us` 和 `ret=0` 都在这一行，不需要单独的返回行。 |
| `no_return_record` | `3` | 空 | 空 | `#L3` 仅有入口 `{`，详情显示 **no exit**。空的 `return` 不是 `0`。 |
| `only_return` | `4` | `4` | `0` | `#L4` 只有返回 `}` 和 `ret=0`，详情显示 **no entry**。两列指向同一条返回记录，并未找到入口。 |

`kind=traced` 表示有原始记录，不保证入口、返回都在。尤其不要把空的 `exit_trace_line` 一律算作丢事件，也不要因为两列相同就认定记录完整。交接时保留同一份报告，注明能核对到哪些边界。

## 交接分析现场

要让同事直接复查一次调用，而不是重新找位置，发送**原报告 + Saved views JSON**。单文件 HTML 直接发文件；sidecar 按上节打包整个目录。视图 JSON 不含报告数据，不能单独打开；分析导出的 `analysis.json` 也不是视图文件。

用[纯内核示例](https://pengdonglin137.github.io/FuncGraph/sample.html)演练。若已有筛选或保存的视图，可在干净的浏览器配置中开始，便于核对下列数量。

1. **发送方：** 在 **Timeline → Tools → Filter calls** 应用 `graph:^__x64_sys_recvfrom$`。在 **Find function** 输入 `^__x64_sys_recvfrom$`，按两次 Enter 到 `2 / 2 calls`。这次返回 `-11 EAGAIN`。
2. 打开 **Tools → Saved views…**，名称填 `Second recvfrom`。展开 **Add a note (optional)**，写下要核对的证据，例如 `Kernel return -11. Check Text line 731.`。点 **Save current view**，展开 **Import / export**，点 **Export views** 下载 JSON。导出会包含这份报告中已保存的视图和备注，不只当前这一条；发出前检查内容。
3. **接收方：** 用另一个浏览器配置打开同一报告（演练时也可用隐私窗口）。在 **Timeline → Tools → Saved views… → Import / export** 点 **Import views…**，选择收到的 JSON。应看到 `Imported 1 view` 和备注。点 `Second recvfrom` 才会恢复现场：选中的是第二次 `recvfrom`，筛选仍是 `58 of 485 calls`，详情可点 **trace lines → line 731** 查看原始返回值。

若报 `different report data`，请让发送方提供导出时用的报告。相同文件名、同名函数，甚至同一份记录用不同选项重新生成，都不保证匹配。导入失败不会改动已有视图。详见[保存范围和限制](guide.cn.md#611-保存分析现场saved-views)。

### 导入成功但未恢复

`Imported 1 view` 只表示视图已加入列表，不会自动跳转。点保存的名称；恢复成功后对话框关闭，并提示 **Restored …**。再核对筛选结果和目标调用是否与发送方一致。

如果点名称后对话框仍开着并提示 **The saved filter could not be applied**，说明视图还在，但保存的筛选没有应用，时间轴也没有跳转。这不是「筛选结果为零」。如果 sidecar 的筛选报错指向 `text-index.json`、HTTP 404 或校验失败，请[恢复同一份报告的资源](viewer.cn.md#恢复缺失或损坏的-sidecar-资源)。把原文件补回原路径后，在同一标签页**再次点视图名称**，不用重新导入。只点 **Retry filter** 不会恢复保存的调用或区间。

### 恢复视图后仍看不到切片

**Saved views** 保存的是选中的调用和已应用的 **Filter calls** 条件，不保存 **Show calls and waits on**（显示 CPU）或 **Call depth**。点视图名称后，如果详情已打开但切片不见了，先在 **Timeline → Tools** 把这两项设为 **All CPUs** 和 **All levels**。这是显示设置，不会清掉恢复的筛选条件，也不需要重新导出报告。如果只想让对方看某个 CPU 或深度，请把设置写进备注。

可用同一个纯内核示例验证：在干净的发送方浏览器配置里，用 **Find function** 搜索 `^udp_recvmsg$`，按两次 Enter，保存并导出第二次调用的视图。在接收方配置先把 **Call depth** 设为 **Through depth 1**，再导入并点击视图名称。详情会打开第二次 `udp_recvmsg`，但 **Find function** 显示 `0 calls`，因为深度限制仍在。改成 **All levels** 后恢复为 `2 / 2 calls`；详情里的返回行仍是 **line 727**。

### 只发送一条已保存的视图

**Export views** 导出整份列表，没有“只导出当前视图”的选项。假设列表里有 `Second recvfrom` 和一条不想发出的内部备注：

1. 在常用浏览器配置里导出完整 JSON，留作本地备份，不发送。
2. 在**独立的浏览器配置**中打开同一份报告（不是普通新标签页），确认 **Saved views** 列表是空的，再导入备份。在这个临时列表里对其他视图点 **Remove**，只留 `Second recvfrom`。
3. 再点 **Export views**，打开这次下载的 JSON，确认 `views` 只有一项，名称、备注、搜索词和筛选式都可以分享。只发送这份新 JSON 和匹配的报告，不要误发完整备份。原浏览器配置里的视图仍保留。

接收方再次导入相同内容时看到 `Imported 0 views`，表示没有新增视图，不是导入失败。导入不会覆盖已有项；同名但备注或视图状态不同的版本会同时保留。发送更新时用不同的名称，方便接收方区分。

这里只精简了视图 JSON，**没有裁剪或脱敏报告**。报告仍须按[发送前清单](viewer.cn.md#只发送想分享的数据)单独检查。

### 在离线 HTML 和 sidecar 之间交接

接收方不能运行 `fgview` 时，请改发可离线打开的单文件 HTML。不要只发 sidecar 的 `index.html`，数据还在其他文件里。如果手上有原始记录，用同一组分析选项重生成离线版。想用样例练习，在仓库根目录用 Bash 运行下面的命令。它不读本地配置，每次把两份新报告放在独立目录：

```bash
(
  set -eu
  work=$(mktemp -d "$PWD/funcgraph-handoff.XXXXXX")
  funcgraph --no-config --timeline --enable-fold --filter --text-view \
      --report-mode single-windowed --output "$work/handoff.html" samples/sample_io.txt
  funcgraph --no-config --timeline --enable-fold --filter --text-view \
      --report-mode sidecar --output "$work/handoff.report" samples/sample_io.txt
  printf 'Handoff directory: %s\n' "$work"
)
```

到 `Handoff directory:` 打印的目录，直接用浏览器打开 `handoff.html`，并在该目录运行 `fgview handoff.report --open` 打开 sidecar。在任意一份报告中重做 `Second recvfrom` 的查找、筛选和导出，再到另一份报告导入 JSON。点击视图名称，应恢复到 `2 / 2 calls`、`58 of 485 calls`；打开 Text 第 731 行核对 `ret=-11`。实际交接时，发给不能运行 `fgview` 的接收方的是核对过的 `handoff.html` 和视图 JSON，不是查看器地址。

**源记录相同还不够。** 生成时裁剪、添加源码等分析选项可能会改变 Timeline 数据。按[裁剪示例](#选择搜索筛选还是裁剪)生成的报告仍有第二次 `recvfrom`，但不能导入完整报告的书签。如果导入提示 `different report data`，请换回匹配的报告，不要手工改 JSON 里的指纹。如果只有 sidecar 且无法重生成，请向发送方索取离线版，或[请对方只提供相关的 Text 行](#只复制原始行不发送报告)。

### 只有裁剪报告时，重新定位同一次调用

在发送报告前，除了视图 JSON，最好在交接消息里写下一个能从原始记录核对的位置：**任务、函数全名、记录时钟的入口时间、返回值**。例如：`demo_io-613 · __x64_sys_recvfrom · 218.283067 s · ret=-11`。这是 **Text** 第 705 行的入口和第 731 行的返回给出的证据；只写 `#L731` 不够，裁剪后行号可能改变。

如果接收方只有同一次采集生成的 `recv-only.html`，可以这样复查，不需要修改原来的视图 JSON：

1. 在 **Timeline → Find function** 搜 `^__x64_sys_recvfrom$`，按 Enter 依次查看命中。样例中的第一个返回 `512`，第二个返回 `-11`。在自己的报告里，不要假定裁剪后仍是第几次命中。
2. 在第二个命中的 **trace lines** 点击入口行，到 **Text** 核对 `218.283067`、`demo_io-613` 和函数名。点 **Return to Timeline**，再打开返回行，核对 `218.283070` 和 `ret=-11`。使用新报告详情给出的行号，不要沿用旧书签里的行号。
3. 要在新报告里保留这个位置，回到 **Timeline → Tools → Saved views…** 保存一个新视图。这只恢复了经核对的调用；原来的范围、筛选和备注不会随之迁移。

如果匹配项很多，可[按记录时钟定位](#按原始时间戳定位)，再核对 Text。若裁剪已删掉目标记录，或没有足够证据区分同名调用，请向发送方索取匹配的报告或更完整的副本；不要把另一份采集里的相同时间戳当作同一次调用。

### 没有 Text 时怎么核对调用

如果发送方确认报告来自同一次采集，即使报告显示 `Text omitted`，仍可用 Timeline 详情核对一次调用。从仓库根目录运行下面的命令，用只含 Timeline 的 `recvfrom` 示例演练：

```bash
fgreport -P --report-mode single -o timeline-handoff.html samples/sample_io.txt -- --no-config --no-text-view
```

1. 打开 `timeline-handoff.html`，在 **Timeline → Find function** 搜索 `^__x64_sys_recvfrom$`，按 Enter 依次查看命中。在详情中核对函数名和 **task**（`demo_io 613`，CPU `6`）。
2. 在第二个匹配项的 **start** 核对原始时间戳 `218.283067 s`，不要用相对本报告起点的 `+902.0 us`。它的 **return** 是 `-11 EAGAIN`。第一个匹配项的入口是 `218.283057 s`，返回 `512`。
3. 这样可以核对报告里的调用和解码后的返回值，不能检查原始入口或返回行。即使省略了 Text，**trace lines** 仍可能列出行号。需要原始行时，请让发送方提供同一次采集生成的含 Text 报告，或发一份[检查过的纯文本摘录](#只复制原始行不发送报告)。

如果 **start** 只显示相对位置，或仍有多次调用符合交接信息，不要凭搜索顺序认定是同一次调用。请索取匹配的报告或更多上下文。省略 Text 也不是脱敏：Timeline 仍可能显示任务、参数和返回值。

## 自己采集后保留什么

要换一台机器重新生成报告，请交接原始记录，不要只发报告。按采集方式判断该复制什么，
不能只看 `.dat` 后缀。

| 记录类型 | 需要交接的文件 | 分析机需要什么 |
| --- | --- | --- |
| ftrace 文本 | 完整文本，包括文件头和丢事件标记。如果采集时按 CPU 分文件，保留各文件。 | FuncGraph；不需要采集器或原生解码器。 |
| `trace-cmd` 二进制记录 | 原始 `.dat` 容器、校验和，以及已知的目标缓冲区名称。`trace-cmd report` 导出的文本不能替代原容器。 | [校验二进制记录并找到目标缓冲区](#校验二进制记录并找到目标缓冲区)。 |
| uftrace | 为了能重新导出，复制整个采集目录，以及同级的 `*.data.fgcapture/` 诊断目录（如有）。对方只需生成报告时，可改发[已完成的 FuncGraph JSONL 导出](uftrace.cn.md#把记录交给没有-uftrace-的分析机)，原记录仍要保留。 | 从采集目录导出需要 FuncGraph 补丁版导出器；读取已导出的 JSONL 不需要 uftrace。 |

### 先校验副本，再转换

采集机上的 `trace.txt` 停止写入后，在文件所在目录运行下面的命令。不想实际采集时，
可把仓库的 [`samples/sample_io.txt`](../samples/sample_io.txt) 复制到一个新目录并命名为 `trace.txt`。

```bash
sha256sum -- trace.txt > trace.txt.sha256
```

把 **`trace.txt` 和 `trace.txt.sha256` 两个文件**一起复制到分析机上的同一个新目录，保留文件名。
在该目录用 Bash 运行以下命令。它只校验实际用于生成报告的 `trace.txt`，不会按校验文件里写的路径去读取别的文件：

```bash
(
  set -o pipefail
  if ! sha256sum -- trace.txt | cmp -s -- - trace.txt.sha256; then
    printf '%s\n' 'Checksum does not match trace.txt' >&2
    exit 1
  fi
  printf '%s\n' 'trace.txt: OK'
  fgreport -P --report-mode single -o trace-handoff.html trace.txt -- --no-config
)
```

校验失败时重新复制原件，不要用收到的文件重算校验值。用样例演练时，打开
`trace-handoff.html`，在 **Timeline → Find function** 搜索 `^__x64_sys_recvfrom$`，应有两个匹配。

校验和只能证明副本字节一致，不能证明目标事件录到了。先看采集诊断有无丢记录，再到报告中
[核对预期的事件或调用](guide.cn.md#判断数据在哪一步缺失)。uftrace 的 `complete:true` 只表示导出已结束，
不表示每个调用都录到了。需要解析或显示源码时，才需要准备匹配的调试镜像和源码版本，并
[单独核对源码映射](guide.cn.md#核对源码和类型)。采集配置和状态恢复见[采集指南](capture.cn.md)。

### 校验二进制记录并找到目标缓冲区

采集机上的 `trace.dat` 停止写入后，在文件所在目录运行下面的命令。如果已经找到需要对方检查的事件，一并交接事件类型（如 `sched:sched_switch`）、记录里的 CPU 和时间戳；知道缓冲区名也一并写上。

```bash
sha256sum -- trace.dat > trace.dat.sha256
```

保留文件名，把这两个文件复制到分析机上的同一个新目录。先在该目录用 Bash 校验 `trace.dat`，成功后再打开：

```bash
(
  set -o pipefail
  if ! sha256sum -- trace.dat | cmp -s -- - trace.dat.sha256; then
    printf '%s\n' 'Checksum does not match trace.dat' >&2
    exit 1
  fi
  printf '%s\n' 'trace.dat: OK'
)
```

校验失败就重新复制原件。如果显示 `trace.dat: OK`，但没看到目标事件，交接时也没有给出缓冲区名称：

1. [列出缓冲区名称](raw-input.cn.md#选择记录缓冲区)。保留默认报告，为候选缓冲区[各生成一份诊断报告](raw-input.cn.md#核对选中的缓冲区解出了什么)。到 **Text** 核对事件行，不要只看 Timeline 有没有函数片段。
2. **在另一个缓冲区找到了：** 用该名称传 `--raw-instance`，转交记录时也注明这个名称。如果多个缓冲区都含同类事件，用记录里的 CPU 和时间戳定位，不要只按事件类型选。
3. **报告里都没找到：** [在原始容器里查实际事件行](raw-input.cn.md#核对原始记录里的事件)。格式表、读取失败或某一份报告缺少一行，都不能证明文件里没有事件。确认原件可读、所有缓冲区都没有匹配行后，只能说现有记录无法回答这个问题；再查采集范围和丢记录提示。校验和不能区分这些原因。

### 只交接内核类型，不传调试镜像

如果只想核对**内核内置函数已经录到的参数或返回值**，不需要复制带 DWARF 的 `vmlinux` 或源码树。在采集机仍运行采集时的内核、`trace.txt` 已写完时，在记录所在的独立目录运行：

```bash
cp -- /sys/kernel/btf/vmlinux kernel.btf &&
    sha256sum -- trace.txt kernel.btf > typed-inputs.sha256
```

如果设备没有这个文件，不要用分析机的 BTF 代替。可先按[无额外类型的流程](#先校验副本再转换)生成报告，把尚未核对的返回值保留为待验证证据。若要解释模块调用，还需要相应的模块 BTF；这一步只复制了内核的 BTF。

把 `trace.txt`、`kernel.btf` 和 `typed-inputs.sha256` 一起交给分析方，保留文件名。对方在同一个新目录用 Bash 校验两份输入；校验文件少了任一项都不会生成报告：

```bash
(
  set -o pipefail
  if ! sha256sum -- trace.txt kernel.btf | cmp -s -- - typed-inputs.sha256; then
    printf '%s\n' 'Checksums do not match trace.txt and kernel.btf' >&2
    exit 1
  fi
  fgreport -P -o without-btf.html trace.txt -- --no-config --no-btf &&
    fgreport -P -o with-kernel-btf.html trace.txt -- --no-config --btf kernel.btf
)
```

在 **Timeline** 的 **Errors** 中对照同一个调用，再用 **trace lines** 核对原始 `ret=`。例如，BTF 若确认函数返回 `void`，负值不会被当成它返回的 errno；原始记录不会因此改写。BTF 不会补录参数，也不提供源码行号。若还需要调用点或内联帧，再[核对匹配的调试镜像与行号表](guide.cn.md#核对内核镜像与行号表)。

# FuncGraph 桌面预览：第一次打开

这是 Linux x86_64 的 KernelShark 桌面包，包含 FuncGraph 插件、trace-cmd 解码器和合成示例，不是 Python wheel。装齐主机运行依赖后，用普通桌面用户启动查看器，不要用 `sudo`。包内的英文说明是 `README.md`。

## 启动前先核对系统

- **只想看看示例，不想安装？** 解压后用浏览器打开 `离线交互报告.html`，不需要 Qt、解码器或本地服务。自己的 `.dat` 可按[使用方法](https://github.com/pengdonglin137/FuncGraph/blob/master/docs/raw-input.cn.md#使用方法)转成 HTML。
- **要用原生桌面查看器？** 发布包在 **Ubuntu 24.04 x86_64** 上构建和验证，需要图形桌面。Ubuntu 22.04 无法启动此构建；文件名只标明架构，并非支持所有 Linux 发行版。可换到兼容桌面或[在目标系统上构建](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark#build-the-bundled-ui--构建仓库自带的界面)。

Ubuntu 24.04 如缺少运行依赖，请在运行 `./start` 前安装：

```bash
sudo apt install python3 libqt5widgets5t64 libqt5network5t64 libglut3.12 \
    libglu1-mesa libjson-c5 fonts-freefont-ttf
```

## 一分钟：打开示例，找到一次调用

解压整个包，从 `FuncGraph-Desktop-Preview` 目录启动，后面的命令也都在这个目录运行：

```bash
tar -xzf FuncGraph-Desktop-Preview-linux-x86_64.tar.gz
cd FuncGraph-Desktop-Preview
./start
```

1. 在 **FuncGraph Timeline** 选 `read_value`。切片很窄时先放大；悬停可以读完整名称，不必靠标签判断调用是否存在。
2. 在 **Selection Details** 看这一次调用，再切到 **Call Tree** 看它的调用层级。需要核对原始记录时，回到详情，选 **Events → Entry event** 或 **Return event**。
3. 要离开桌面应用查看同一示例，用浏览器直接打开包里的 `离线交互报告.html`。不需要运行本地服务。

## 练习一：让 Events 跟随时间轴

```bash
./start Demo/events-browsing.dat --no-preset
```

1. 右击时间轴上方的标尺，选 **Follow timeline in Events**。也可以在 **Events** 的时间菜单选 **Follow visible timeline**。
2. 把鼠标放在时间轴上，用 `Ctrl` 加滚轮缩小时间范围，或用 `Shift` 加滚轮平移。**Events** 应只列出当前可见范围内的匹配事件；悬停一行时，范围内的事件会在轴上显示标线，不会改选中项或 A/B 标记。
3. 如果只想保留这一段供对照，改用 **Capture visible range**；之后缩放不会更新这一范围。选择 **All time** 只清除时间限制，CPU、类型和任务筛选不变。**Move timeline** 是反方向的控制：它决定选中事件时是否移动时间轴，不决定列表是否跟随缩放。

还可在 Events 中按 `C` 回到选中项；表格太窄时用 **Tools → Show all columns** 横向查看完整字段。可见时间窗里没有匹配项时，先确认其他筛选是否仍生效。

## 练习二：从内联切片跳到源码

```bash
./start --inline-demo
```

启动后会选中 `read_value` 并显示调用处源码。在 **Source** 点 **Inline tracks**（窄栏在 **More** 中），再点时间轴上的 `prepare` 或 `decode`，确认右侧跳到对应源码行。内联帧是由调试信息恢复的源码上下文，不是额外录到的函数调用，不要把它们再计入调用次数。

这个示例使用随包附带的 DWARF 和源码。除普通桌面依赖外，还需主机提供 `addr2line`，并且启动器使用的 `python3` 能导入 `pyelftools`；不需要自己的内核镜像或预设。在 Ubuntu 24.04 上可安装：

```bash
sudo apt install binutils python3-pyelftools
```

## 打开自己的记录

```bash
./start /path/to/trace.dat --no-preset
```

把路径换成现有的 trace-cmd 容器；ftrace 文本、uftrace 目录和 JSONL 应走 [HTML 报告入口](https://github.com/pengdonglin137/FuncGraph/blob/master/README.cn.md#已有记录直接生成报告)。只有调度事件的 `.dat` 可以看事件和等待，但不会有未录制的函数调用。按 `Ctrl+K` 查任务或 PID，从结果选 **Open FuncGraph Timeline**。如果正看的是 CPU 结果，请改选任务。

需要源码时，按[内核预设说明](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark#kernel-preset--内核预设)设置与采集匹配的镜像和源码。要分享当前分析，选 **HTML report…**（按钮放不下时用 **View → HTML report…**），把 **Output** 改成 **Save as…**，再点 **Generate Report**。分享之前检查报告中的参数、文件路径和源码。

## 启动失败时先看哪里

| 现象 | 下一步 |
| --- | --- |
| `GLIBC_… not found` 或 `GLIBCXX_… not found` | 主机系统库比发布包需要的版本旧。换到兼容系统，或在目标系统上重新构建；不要替换系统库或靠软链接改库名。 |
| Ubuntu 24.04 缺少 `libglut.so.3.12`、`libGLU.so.1` 或 `FreeSans.ttf` | 补齐[运行依赖](#启动前先核对系统)，再用 `./start --app` 看还有没有其他错误。 |
| Qt 无法连接显示器，或无法初始化平台插件 | 在图形会话的终端用普通用户运行 `./start --app`。无图形桌面的 SSH 会话可改用 HTML 报告。 |
| 想确认启动入口和插件文件完整 | 运行 `./start --app --check-launch`。它只检查启动文件，不启动 Qt；即使通过，也不能证明能开窗。 |
| 普通示例能打开，但内联演示缺少源码 | 检查终端错误、`addr2line` 和 `python3` 能否导入 `pyelftools`，并确认 `Demo/Inline` 随包完整解压。 |
| 文件可打开，但某任务没有完整调用 | 试 `./start --empty-task-demo`，点 **Try PID 42** 对比。自己的记录请核对所选任务、缓冲区和采集内容；加载调度事件不等于记录了 `function_graph`。 |

想继续练习时，在 Events、Call Tree 或时间轴按 `?` 查看当前区域的快捷键；按 `Ctrl+Shift+P` 搜索操作。更多菜单、预设和构建选项见[桌面集成参考](https://github.com/pengdonglin137/FuncGraph/tree/master/integrations/kernelshark)。

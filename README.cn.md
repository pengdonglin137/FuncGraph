# FuncGraph

**从用户函数到内核调用，看清执行过程和时间去向。**

将 Linux ftrace、uftrace 记录变成可离线打开的交互式 HTML。沿调用链找慢调用，查看记录到的参数、返回值和对应源码。

[English](README.md) · [简体中文](README.cn.md) ·
[使用指南](docs/guide.cn.md) ·
[命令行参数](docs/cli.cn.md) ·
[下载安装包](https://github.com/pengdonglin137/FuncGraph/releases)

[![CI](https://github.com/pengdonglin137/FuncGraph/actions/workflows/ci.yml/badge.svg)](https://github.com/pengdonglin137/FuncGraph/actions/workflows/ci.yml)

**从你的任务出发：**

- **第一次自己录制：** [安装](#安装)后，跟着[快速开始](#快速开始)采集、出报告、找调用。
- **手里已有文件：** [打开现成报告，或用原始记录生成报告](#已有记录直接生成报告)。
- **只想先看效果：** [跟着示例追踪一次 UDP 发送](docs/examples.cn.md#沿一次-udp-发送从用户态追到内核)，从参数走到原始记录；也可以[直接打开混合报告](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html)，无需安装。
- **想用桌面界面：** 在 Linux x86_64 上[试用 KernelShark 桌面包](#试用-kernelshark-桌面包)，打开内置示例或自己的 `trace.dat`。
- **已经遇到问题：** [按报错或症状排查](#按报错或症状排查)，无需从头读使用指南。

[![用户态与内核态混合 Timeline，展示记录的参数与源码](sample_mixed.png)](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html)

## 安装

命令行工具需要 Python **3.8+**。从 [GitHub Releases](https://github.com/pengdonglin137/FuncGraph/releases/latest) 下载 wheel（不从 PyPI 安装），按用途选：

- **读取 ftrace 文本或导出的 FuncGraph JSONL，或只录内核：** 选 `py3-none-any.whl`。录内核需要目标机的 Linux tracefs 和 root 权限，打开报告不需要。
- **录用户态或混合模式，或读取 uftrace 采集目录：** 在运行 uftrace 的机器上执行 `uname -sm`，确认是 Linux，再按架构选 `linux_x86_64.whl` 或 `linux_aarch64.whl`。两者都内置补丁版 uftrace；只分析导出的 JSONL 不需要它。
- **将 trace-cmd 的 `.dat` 转为 HTML：** 不需要装桌面。可用[兼容的包内解码器](docs/raw-input.cn.md#可选依赖)，或用通用 wheel 加本机解码库。Ubuntu 22.04 遇到 `GLIBC_… not found` 时，见[本机转换步骤](docs/raw-input.cn.md#在-ubuntu-2204-上不启动桌面转-html)。

**想用 KernelShark？** 从 v0.9.15 起，发布的 Linux x86_64 wheel 自带桌面程序和 Qt。安装后运行 `fgreport kernelshark trace.dat`。也可跳过 wheel 安装，直接用[独立桌面包](#试用-kernelshark-桌面包)。通用和 ARM64 wheel 不含桌面程序；旧版或本地构建的 wheel 可[核对包内内容](integrations/kernelshark/README.md#check-which-wheel-you-have--核对-wheel-内容)。

在 wheel 下载目录中，用 Bash 和虚拟环境安装，不需要 `sudo`。以下以通用 wheel 为例；将 `<version>` 换成下载文件的版本号，选了平台 wheel 则用它的完整文件名。如果 `$HOME` 路径含空格，将 `venv` 改为可写的无空格绝对路径，以免 `fgreport` 无法直接启动：

```bash
venv="$HOME/.venvs/funcgraph"
python3 -m venv "$venv" &&
  "$venv/bin/python" -m pip install './funcgraph-<version>-py3-none-any.whl' &&
  "$venv/bin/fgreport" --help &&
  source "$venv/bin/activate" &&
  command -v fgreport
```

如果 `venv` 提示缺少 `ensurepip`，在 Ubuntu/Debian 上安装 `python3-venv` 后重试。遇到 `externally-managed-environment`，检查是不是用了系统 Python；不要用 `sudo pip` 或 `--break-system-packages` 绕过。新开终端时重新激活环境；如果 `command -v fgreport` 没有指向 `$HOME/.venvs/funcgraph/bin/fgreport`，[核对实际运行的命令](docs/guide.cn.md#核对实际运行的命令)再继续。

需要快速符号解析和源码高亮时，在引号内的 wheel 文件名后加 `[all]`。这只安装 Python 可选依赖，不会安装 `.dat` 解码库或 KernelShark。平台 wheel 的系统库要求和手动指定采集器的方法见[安装包选择与依赖](docs/capture.cn.md#选择安装包与采集模式)。

分析机不能联网？[校验并离线安装 wheel](docs/guide.cn.md#在离线分析机上安装-wheel)。

**不采集也能试用刚装的 wheel。** 激活虚拟环境后，用 Bash 运行下面的命令。不必检出仓库：当前目录已有 [sample_io.txt 原始文本](https://raw.githubusercontent.com/pengdonglin137/FuncGraph/master/samples/sample_io.txt) 时直接用其副本，否则用 `curl` 下载。每次在新目录保存样例和报告，不覆盖旧文件：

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

### 试用 KernelShark 桌面包

在**打开记录的机器**上运行 `uname -sm`；如果采集机和分析机不同，以分析机为准。若输出 `Linux x86_64`，[下载独立桌面包](https://github.com/pengdonglin137/FuncGraph/releases/latest/download/FuncGraph-Desktop-Preview-linux-x86_64.tar.gz)（`FuncGraph-Desktop-Preview-linux-x86_64.tar.gz`）。打开内置示例不用安装 wheel、检出仓库、编译或申请采集权限。需要校验和或其他版本，可到 [GitHub Releases](https://github.com/pengdonglin137/FuncGraph/releases) 选取对应附件，并[校验下载](integrations/kernelshark/preview-guide.md#校验桌面包下载)。

**从 v0.9.15 起，桌面包面向 Ubuntu 22.04/24.04 x86_64，自带 Qt，无需另装 KernelShark 或 `trace-cmd`。** 开窗仍需 Python 3 和支持 OpenGL 的 X11/XWayland 环境。旧版同名包的要求不同，请[检查手头的包是否自带 Qt](integrations/kernelshark/preview-guide.md#检查手头的包是否自带-qt)。不能开窗时，可[改用浏览器报告](#已有记录直接生成报告)。

在下载目录运行。升级或重试时，把 `install_dir` 改成尚不存在的目录名，不要覆盖已经解压的版本：

```bash
install_dir=desktop-preview
mkdir -- "$install_dir" &&
  tar -xzf FuncGraph-Desktop-Preview-linux-x86_64.tar.gz -C "$install_dir" &&
  cd -- "$install_dir/FuncGraph-Desktop-Preview" &&
  ./start
```

在同一解压目录运行 `./start --no-preset -- "/path/to/trace.dat"`，打开自己的 trace-cmd 记录。如果只想看示例，包内的 `离线交互报告.html` 可直接用浏览器打开，不需要桌面运行依赖。想试试 Events、内联源码或排查启动失败，请看[桌面上手指南](integrations/kernelshark/preview-guide.md)。需要本机构建时，参照[构建说明](integrations/kernelshark/README.md#build-the-bundled-ui--构建仓库自带的界面)。

**看到 `Bundled KernelShark is unavailable`？** 启动器还没读取记录就退出了。手头有独立桌面包，就从解压目录运行 `./start`，不用重装 wheel。带 `x86_64` 后缀的 wheel 不一定有桌面程序。可以先[核对实际调用的启动器和安装包](integrations/kernelshark/README.md#bundled-kernelshark-is-unavailable)。

**已经从源码构建了 KernelShark？** 不用再下载桌面包。在 FuncGraph 仓库根目录运行 `./fgreport kernelshark /path/to/trace.dat`。不要省略 `./`：`PATH` 上的 `fgreport` 不会自动使用当前仓库。

用当前源码构建的版本也可运行 `./fgreport kernelshark /path/to/ftrace.txt`，直接浏览文本记录。参见[支持的文本格式和限制](integrations/kernelshark/README.md#open-ftrace-text--打开-ftrace-文本)。

## 快速开始

### 最佳实践：采集 → 生成报告 → 分析

**1. 采集并生成：** 在有 root 权限、tracefs 空闲（`tracing_on=0`）的 Linux 目标机上，先激活虚拟环境，再用 Bash 运行下面的示例。只有采集用 `sudo`；每次使用新目录，不覆盖已有记录。内核是默认模式，不用传 `--kernel`。

```bash
(
  set -eo pipefail
  if ! recorder=$(command -v fgcapture) || ! command -v funcgraph >/dev/null; then
    printf '%s\n' 'fgcapture or funcgraph not found. Install FuncGraph and activate its virtual environment.' >&2
    exit 127
  fi
  work=$(mktemp -d "$PWD/funcgraph-capture.XXXXXX")
  printf 'Capture directory: %s\n' "$work"
  sudo "$recorder" -o "$work/kernel.txt" -- cat /etc/hostname 2>&1 | tee "$work/capture.log"
  funcgraph --no-config --timeline --enable-fold --filter --output "$work/kernel.html" "$work/kernel.txt"
  printf 'Report: %s\n' "$work/kernel.html"
)
```

分析自己的程序时，把 `--` 后面的命令换成能复现问题的工作负载。只有需要用户态调用时，才[选择 `--user` 或 `--mixed`](#采集用户态与内核态)。
如果采集器提示追踪活动中，不要关闭其他会话；改用空闲测试环境，或[重放样例](#重放内置样例)。

**2. 核对并打开：** 只有前面的命令都成功，才会打印最后的 `Report:`。在浏览器打开该路径；目标机没有浏览器时，把 `kernel.html` 拷到本机打开即可。读调用结构不需要 `vmlinux` 或预设；要看源码，可对同一份 `kernel.txt` [用内核预设重新生成](#可选保存内核预设)，不用重录。

如果提示找不到命令，先[检查安装](#安装)并激活虚拟环境，再重试。如果打印了 `Capture directory:` 却没有 `Report:`，到该目录下查看 `capture.log`。如果记录已保存、只是转换失败，保留 `kernel.txt`，只重试转换。即使生成了报告，也要检查日志中的 `command exited with N` 和丢事件警告；[采集成功不等于被测程序成功或没有丢事件](docs/capture.cn.md#采集报错后核对保存了什么)。

**3. 分析：** 在 Timeline 选中调用，再点击 trace 行链接跳到 Text 查看上下文。先试界面筛选，再决定是否缩小报告或重新采集。保留原始记录和日志，便于复查。

日常只需要两个命令：`fgcapture` 录原始数据，`fgreport` 调用底层的 `funcgraph` 生成报告。已有记录不用重新录，已有 HTML 直接用浏览器打开。

### 已有记录：直接生成报告

不用重新采集。先区分手里的是**报告**还是**原始记录**：

- **自包含的 HTML 报告：** 直接用浏览器打开，不用安装 FuncGraph。如果只收到一个 HTML，却看到 **Sidecar data needs HTTP**，请向发送方索取完整报告目录；用 `fgview` 打开这个文件也不会补齐数据。
- **含 `index.html` 的报告目录：** 保留整个目录，运行 `fgview capture.report --open`。把 `capture.report` 换成实际目录，不要传 `index.html`。不确定能否离线打开时，[检查 HTML 入口](docs/viewer.cn.md#没有生成日志怎么判断报告格式)。
- **同事发来的 sidecar 压缩包：** 先[校验并解压可信压缩包](docs/examples.cn.md#分享并重新打开-sidecar)，再把直接包含 `index.html` 的那一层目录传给 `fgview`，不要传压缩包。

如果是**原始记录**，先看由哪个工具生成。来源不明时，[查文件头](#识别来源不明的记录)，不要只看 `.dat` 或 `.jsonl` 后缀。在分析机安装 FuncGraph 后，以普通用户运行相应的命令：

| 手上的原始记录 | 生成 `trace.html` | 额外要求 |
| --- | --- | --- |
| ftrace `function_graph` 文本 | `funcgraph --no-config --timeline --filter --output trace.html "trace.txt"` | 仅看调用结构无额外依赖；也支持[压缩文件和管道](docs/guide.cn.md#压缩文件与管道)，或[合并同次采集的分文件](docs/examples.cn.md#合并同次采集的分文件)。 |
| `trace-cmd record` 或 `fgcapture --raw` 生成的二进制容器 | `funcgraph --no-config --timeline --filter --input-format raw --output trace.html "trace.dat"`，或[用桌面包直接转 HTML](integrations/kernelshark/preview-guide.md#不用启动桌面也能生成-html) | [带静态解码器的 wheel](docs/raw-input.cn.md#可选依赖)无需安装解码库；其他 wheel 需要原生解码依赖。若没有受支持的事件，[检查记录缓冲区](docs/raw-input.cn.md#选择记录缓冲区)。 |
| 完整的 uftrace 采集目录 | `funcgraph --no-config --timeline --filter --output trace.html --uftrace "capture.data"` | FuncGraph 补丁版 uftrace；安装包内置时自动选用。详见[导入已有记录](docs/uftrace.cn.md#打开已有记录)。 |
| FuncGraph uftrace JSONL 导出 | `funcgraph --no-config --timeline --filter --input-format uftrace --output trace.html "capture.jsonl"` | 无需本机 uftrace。文件头或结束标记有误时，[核对导出文件](docs/uftrace.cn.md#导入失败时)；跨机器分析时，按[导出和校验 JSONL 的步骤](docs/uftrace.cn.md#把记录交给没有-uftrace-的分析机)操作。 |

把输入换成实际路径；如果已有 `trace.html`，就选一个新的输出名。等 `funcgraph` 成功退出并打印 `Generated interactive visualization: trace.html`，再从运行命令的目录找到这个文件，用浏览器打开并选择 **Timeline**。只看到 `Timeline: … slices` [不代表文件已经写出](docs/viewer.cn.md#确认转换写出了报告)。分析机没有图形界面时，可把这一个 HTML 文件拷到能打开浏览器的机器。

这些命令不读取本地配置。确认能打开后，需要[常用预设](#可选保存内核预设)时再用 `fgreport`。trace-cmd 容器也可以[在 KernelShark 中直接打开](#试用-kernelshark-桌面包)，无需生成 HTML。

### 识别来源不明的记录

不确定文件是否经过压缩，可先运行 `file -- "recording.dat"`（替换为实际文件名）。若它识别出压缩格式，按[压缩记录验头示例](docs/raw-input.cn.md#检查压缩记录的文件头)检查里面的记录；确认是 gzip 包裹的 trace-cmd 容器但文件名没有 `.gz` 时，可[不改原件，直接转 HTML](docs/raw-input.cn.md#后缀不对时保留原件并转换)。对未压缩的文件，可根据这些线索选择表中对应的入口：

- **trace-cmd 容器：** 即使 `file` 只显示 `data`，也可以读取前 10 个字节来判断，不必把二进制内容直接打印到终端：

  ```bash
  od -An -tx1 -N 10 -- "recording.dat"
  ```

  把 `recording.dat` 换成实际文件名。看到 `17 08 44 74 72 61 63 69 6e 67` 就是 trace-cmd 文件头，但不能据此判断记录是否完整、是否包含所需事件。
- **ftrace 文本：** 已确认是文本且保留了原始文件头时，可以查找 `# tracer: function_graph`。`trace-cmd report -R` 输出的逐事件字段不是这种格式。
- **FuncGraph uftrace JSONL：** 在文本编辑器里查看第一条记录是否包含 `"type":"metadata"` 和 `funcgraph.uftrace.v1` schema（空格可能不同）。如果手头是包含 `task.txt` 和各任务 `.dat` 文件的目录，请保留整个目录，按 uftrace 目录导入，不要单独选择某个 `.dat` 文件。

**不是可导入的记录：** 裸 `trace_pipe_raw` 页、`perf.data`、Perfetto protobuf，以及 FuncGraph 用 `--export` 导出的分析 JSON/CSV。改后缀不能转换格式。手头没有受支持的输入，也可以[重放内置样例](#重放内置样例)。

如果交接时约定必须是 trace-cmd 二进制容器，可[让转换命令拒绝其他格式](docs/raw-input.cn.md#要求输入必须是二进制容器)，避免把同名的文本或导出文件当成原始记录。

### 可选：保存内核预设

经常分析同一内核的 trace 时，用 `fgreport init` 保存**与采集时运行的内核匹配**的 `vmlinux` 和源码路径。`target` 是自选名称，把示例路径换成实际路径：

```bash
fgreport init target --vmlinux /path/to/matching/vmlinux --kernel-src /path/to/linux
fgreport -p target --open kernel.txt
```

`init` 只保存配置，不采集也不生成报告。用 `fgreport presets` 查看已有预设；在 `init` 时加 `--default`，之后未设置 `FG_PRESET` 时可不写 `-p target`。只用一次则直接传参。

想让不同项目用各自的 INI，而不改用户默认配置？参见[在项目目录里固定配置](docs/guide.cn.md#在项目目录里固定配置)。

### 不用预设，直接传参

如果只为本次报告指定镜像和源码，可直接传给 `fgreport`，不用先运行 `init`：

```bash
fgreport -P --open trace.txt -- --vmlinux ./vmlinux --kernel-src ./linux
```

- **`--` 是分隔符**：前面是 `fgreport` 的选项，后面是 [funcgraph 的选项](docs/cli.cn.md#funcgraph)。显式传入的值优先于配置文件。
- **`-P` 跳过预设**，但 `[default]` 仍可生效；没有默认预设、也没设置 `FG_PRESET` 时可以省略。
- **`--no-config` 非必需**：放在 `--` 后让转换器忽略配置文件。只在希望不受本机配置影响时使用，例如重放样例。

### 重放内置样例

先取得本仓库（wheel 不含 `samples/`），再从仓库根目录执行。命令特意跳过本机配置，不需要 root、采集器或匹配的内核镜像：

```bash
mkdir -p build/examples
fgreport -P -o build/examples/kernel.html samples/sample_io.txt -- --no-config
fgreport -P -o build/examples/mixed.html samples/sample_mixed.jsonl -- --no-config --user-src samples
```

打开 `build/examples/kernel.html`，在 **Text → Filter → cpu** 选择 CPU 6，可以看到
`demo_io`（PID 613）的调用。确认范围后，用同一份 trace 另存只保留该任务 `read` 调用树的小报告。
第一条命令的 `-n` 只预览转交给 `funcgraph` 的命令，第二条才写入文件：

```bash
fgreport -P -n -o build/examples/task.html samples/sample_io.txt -- --no-config --pid 613 --graph '^__x64_sys_read$'
fgreport -P -o build/examples/task.html samples/sample_io.txt -- --no-config --pid 613 --graph '^__x64_sys_read$'
```

## 报告怎么看

| 你想确认什么 | 下一步 |
| --- | --- |
| 找不到标签页，或显示 `Text omitted`？ | [核对报告生成时包含哪些视图](docs/guide.cn.md#报告缺少标签页)，不用先重新采集。 |
| 转换调度记录时提示 `Timeline: 0 slices`？ | [查看任务等待和切换事件](docs/guide.cn.md#时间轴没有函数切片时怎么看)，不用找函数调用。 |
| 不知道先看哪个调用？ | [在一段时间内找慢调用](docs/examples.cn.md#在一段时间内找慢调用)，不用预先知道函数名。 |
| 慢在哪里？ | 跟着[一次 `sendto` 的耗时分析](docs/examples.cn.md#从总耗时找到证据)，在 **Timeline** 拆分总耗时，再跳到 **Text** 核对原始记录。 |
| 调用返回错误，操作也失败了吗？ | 跟着[一次 `recvfrom` 的错误链分析](docs/examples.cn.md#沿错误链核对返回值)，核对内核返回值、用户态调用点和调用者的处理结果。 |
| 只看某个 CPU 或事件？ | 在 **Text → Filter → cpu** 勾选 CPU，或用 **Event type**（手机端在 **More** 中）勾选事件类型。控件需要报告中有相应记录；旧报告可重新生成。 |
| 只关心某个函数或任务？ | 跟着[搜索、筛选与裁剪的对照](docs/examples.cn.md#选择搜索筛选还是裁剪)。先用浏览器定位或筛选，确认范围后再另存较小报告。 |
| 改动前后有区别吗？ | 先在浏览器里[跟着 Compare 样例区分调用次数和单次耗时](docs/examples.cn.md#读-compare-的次数和耗时)。对比自己的记录时，用同一工作负载和采集设置各录一次，再运行 `fgreport -c baseline.txt --open current.txt`；不要用同一个 PID 筛不同运行。 |

## 采集用户态与内核态

| 想录什么 | 选哪个模式 | 输出与要求 |
| --- | --- | --- |
| 看内核调用，不重编应用 | `fgcapture --kernel`（默认） | ftrace 文本；需要 Linux tracefs 和 root，不需要 uftrace 或 `trace-cmd`。 |
| 只录全系统调度，不录函数调用 | `fgcapture --raw` | trace-cmd `.dat`；采集端需要 root、tracefs 实例支持和 `trace-cmd`。 |
| 只看用户态调用 | `fgcapture --user` | uftrace 目录；需要对应用插桩并使用补丁版 uftrace，不需要 root 或 tracefs。 |
| 看同一次运行中的用户态与内核态调用 | `fgcapture --mixed` | uftrace 目录；在用户态要求之外，还需要 root 和专用测试机上的空闲 tracefs。 |

### 同时录制内核调用与调度事件

在 tracefs 空闲的 Linux 测试机上，给内核采集加 `--sched`。`--` 后的工作负载也以 root 运行；生成 HTML 用普通用户即可。

```bash
work=$(mktemp -d "$PWD/funcgraph-kernel.XXXXXX") &&
sudo "$(command -v fgcapture)" --kernel --sched -o "$work/kernel.txt" -- cat /etc/hostname &&
fgreport -P -o "$work/kernel.html" "$work/kernel.txt" -- --no-config
```

在 Timeline 开启 **Off-CPU**，点击等待区间打开 **Wait chain**。内核支持 `sched:sched_blocked_reason` 时，还可查看阻塞函数和 I/O wait 标记。想缩小内核采集范围，用 `-g FUNC` 指定调用树根函数，或用 `-p TID[,TID]` [跟踪已运行进程的指定线程](docs/capture.cn.md#跟踪正在运行的进程的线程)；这两个参数不会把调度事件限制在对应调用或线程。要[加录其他事件](docs/capture.cn.md#函数调用与额外事件一起采集)，用 `-e SYSTEM:EVENT`。

### 录制全系统调度，供 FuncGraph 或 KernelShark 查看

先录一个短窗口，在采集期间用另一个终端复现问题。`--raw` 默认记录调度事件，不录函数调用。

```bash
work=$(mktemp -d "$PWD/funcgraph-raw.XXXXXX") &&
sudo "$(command -v fgcapture)" --raw -d 2 -o "$work/sched.dat" &&
fgreport -P -o "$work/sched.html" "$work/sched.dat" -- --no-config
```

保留原始 `.dat`，也可直接用 [KernelShark](#试用-kernelshark-桌面包) 打开。转 HTML 不需要 KernelShark，但需要[二进制解码器](docs/raw-input.cn.md#可选依赖)；受支持的 x86_64 发布 wheel 已内置。想让 `.dat` 同时包含内核调用，先确认 [`--function-graph` 对 tracefs 实例的要求](docs/raw-input.cn.md#采集新记录)。

### 录制用户态调用，或关联同次运行的内核调用

安装[对应架构的 Linux 原生 wheel，或单独构建补丁版 uftrace](docs/capture.cn.md#选择安装包与采集模式)。原生 wheel 自带采集器，但仍需要兼容的系统库。从 FuncGraph 仓库[编译带插桩和调试信息的示例](docs/capture.cn.md#编译并准备输入)，并准备 `demo-input.txt`：x86_64 用 `-pg`，ARM64 用 `-fpatchable-function-entry=2`。先用普通用户试录：

```bash
: > demo-output.txt &&
fgcapture --user -o user.data -- ./demo_mixed demo-input.txt demo-output.txt &&
fgreport -P --uftrace user.data -o user.html -- --no-config
```

需要把同一次运行中的用户态与内核态调用放到同一条时间轴上时，在 tracefs 空闲的专用测试机改用混合模式：

```bash
: > demo-output.txt &&
sudo "$(command -v fgcapture)" --mixed -o mixed.data -- ./demo_mixed demo-input.txt demo-output.txt &&
fgreport -P --uftrace mixed.data -o mixed.html -- --no-config
```

每次录制都换一个新的 `-o` 路径。打开报告后搜索 `dispatch_datagram`，确认用户态调用确实录到了。混合模式只录选定的内核调用树，不是所有内核函数；范围见[默认行为](docs/capture.cn.md#默认行为)。

### 采集后核对并保留原始记录

- **保留原始记录和采集日志。** uftrace 要保留完整目录及同级的 `.fgcapture` 目录，不要只复制其中的 `.dat` 文件。若只是转 HTML 失败，重试转换即可，不用重录。
- **检查工作负载退出状态和丢事件告警。** 生成了 HTML 不代表被测程序成功，也不代表事件齐全。内核事件有丢失时，缩短录制时间、减少事件，或用 `-b KB` 增大每 CPU 缓冲区。详见[采集报错后核对保存了什么](docs/capture.cn.md#采集报错后核对保存了什么)。
- **tracefs 忙时，不要关闭别人的采集。** 换一台空闲测试机，或先[重放内置样例](#重放内置样例)。用[采集清单](docs/capture.cn.md#先决定要采集什么)核对短录结果是否覆盖要分析的问题。

## 源码与类型信息

**用户态与内核态源码分别配置。** 用[混合模式示例](docs/capture.cn.md#混合采集)得到 `mixed.data` 后，可按下面的方式添加源码。内核路径和版本必须对应**采集时运行的内核**，而不是分析机的内核：

```bash
VMLINUX=/path/to/matching/vmlinux
KERNEL_SRC=/path/to/linux
KERNEL_REV=recorded-kernel-commit
KERNEL_WEB_REV=matching-upstream-tag-or-commit
fgreport -P --uftrace mixed.data -o mixed.html -- --no-config \
    --user-src "$PWD" --vmlinux "$VMLINUX" --kernel-src "$KERNEL_SRC" \
    --source-rev "$KERNEL_REV" --source-browser github --source-browser-rev "$KERNEL_WEB_REV"
```

- **用户源码：**`--user-src` 指定允许嵌入的本地源码根目录，按记录路径选择：
  上面的新采集使用 `"$PWD"`，公开 JSONL 样例使用 `samples`。
  用户路径不会套用内核源码浏览器链接。
- **内核源码：**匹配的 `vmlinux`、源码树和工具链用于解析调用点及内联栈。
  `--source-rev` 控制嵌入的内核源码，`--source-browser-rev` 独立控制网页链接。
  默认使用 GitHub 的 `torvalds/linux`，也可通过 `--source-browser elixir` 切换。
  请固定匹配的标签／commit，不要依赖会变化的 `master`／`latest`。
- **参数与返回值：**可用的内核 BTF 用于修正已知参数个数、位宽及返回值解释；
  用户参数名和类型来自可用的已记录 DWARF／规格信息，而不是内核 BTF。
  原始证据、未知信息和不支持的情况保持可区分。

内核配置可[保存为预设](#可选保存内核预设)，用户源码仍可在生成报告时用 `-- --user-src "$PWD"` 指定。
模块、交叉工具链、路径映射和自定义浏览器等配置，见[使用指南](docs/guide.cn.md)。
没有调用点、有行号却没正文，或网页打开了错误的版本？先看[源码排查](docs/guide.cn.md#核对源码和类型)。

## 大型 trace

**先试默认单 HTML**：可离线打开、方便分享，大报告会自动采用窗口化 Text。
如果希望 Text 和源码按需从磁盘读取，再生成 **sidecar 目录**：

```bash
fgreport --report-mode sidecar -o trace.report --open trace.txt
```

用 `fgview trace.report --open` 重新打开。发给别人时[打包整个目录](docs/examples.cn.md#分享并重新打开-sidecar)，不要只发 `index.html` 或本地地址。
需要浏览器原生整篇查找时，在窗口化 Text 中切换 **Full Text**。其他模式和阈值见[报告格式选型](docs/viewer.cn.md#生成报告时怎么选格式)。
如果报告卡顿，先[按症状判断是换格式还是缩小分析范围](docs/viewer.cn.md#排查大报告卡顿)，再决定是否重新生成。

分享报告前，检查嵌入的参数、路径和源码是否有敏感信息。要能重生成报告，请单独保存原始 trace 和匹配的调试文件。
要让接收方回到同一个调用和筛选范围，另附 [Saved views JSON](docs/examples.cn.md#交接分析现场)。

## 文档导航

### 按任务做一遍

| 想做什么 | 从这里开始 |
| --- | --- |
| 不安装工具，先看懂一份报告 | [在浏览器读报告](docs/examples.cn.md#在浏览器里读报告) |
| 打开已有记录，或生成第一份报告 | [打开或生成报告](docs/examples.cn.md#打开或生成报告) |
| 对比两次记录，或导出统计、错误明细和分析 JSON | [对比与导出](docs/examples.cn.md#对比与导出) |
| 把报告发给同事，或找回打不开的报告和视图 | [分享与恢复](docs/examples.cn.md#分享与恢复) |
| 开始采集纯内核、纯用户或混合执行流 | [采集自己的工作负载](docs/examples.cn.md#采集自己的工作负载) · [完整采集案例](docs/capture.cn.md) |

### 按报错或症状排查

| 看到什么 | 先做什么 |
| --- | --- |
| 找不到 `fgreport` / `fgcapture`、启动了旧版，或提示 `bad interpreter` | [核对安装位置、命令解析和解释器](docs/guide.cn.md#核对实际运行的命令) |
| `Bundled KernelShark is unavailable` | [按报错后面的原因选择处理办法](integrations/kernelshark/preview-guide.md#按已安装的-fgreport-报错排查) |
| 换装桌面 wheel 时，pip 提示 `already installed with the same version` | [核对新 wheel 并替换旧包](integrations/kernelshark/README.md#replace-a-wheel-with-the-same-version--替换同版本的-wheel) |
| `.dat` 转 HTML 失败 | [按原始报错检查解码器、运行库和记录缓冲区](docs/raw-input.cn.md#转换失败时) |
| `Error writing output file` | [检查输出路径和报告模式](docs/viewer.cn.md#输出路径被拒绝时)，不要打开原路径留下的旧报告。 |
| 解压或管道报错，却生成了 HTML | [直接传入完整压缩文件，或让管道只在成功时保留报告](docs/guide.cn.md#管道失败却生成了-html) |
| `fgreport` 因 `configparser` 报错退出 | [不改配置，用原记录生成一份对照报告](docs/guide.cn.md#配置文件无法解析时) |
| `fgcapture` 提示 `events were lost`，但报告没有丢失标记 | [分别检查采集日志和原始文本](docs/capture.cn.md#日志提示丢事件但报告没有标记) |
| 报告缺少标签页，或打开后找不到调用或事件 | [先核对报告生成了哪些标签页](docs/guide.cn.md#报告缺少标签页)；标签页在时，[区分没显示、没导入和没录到](docs/guide.cn.md#判断数据在哪一步缺失) |
| 有行号却看不到源码 | [区分正文未嵌入与配套资源读取失败](docs/viewer.cn.md#有行号却看不到源码) |
| sidecar 报 `404`、校验失败，或筛选无法应用 | [确定是重新解压完整报告，还是恢复原文件后重试](docs/viewer.cn.md#恢复缺失或损坏的-sidecar-资源) |

没有找到对应症状？看[完整排错索引](docs/guide.cn.md#10-常见问题)。

### 查参数、用法和排错

| 目标 | 从这里开始 |
| --- | --- |
| 查每个命令的参数、默认值、限制和选项归属 | [命令行参数参考](docs/cli.cn.md) |
| 了解控件、过滤、配色和分析面板 | [使用指南](docs/guide.cn.md) |
| 反馈异常或卡顿 | [提交问题时带上哪些信息](docs/guide.cn.md#反馈问题) |
| 编译并跟踪真实工具和依赖库 | [pigz + zlib](docs/pigz.cn.md) |
| 安装／构建 uftrace，了解采集边界 | [uftrace 集成](docs/uftrace.cn.md) |
| 读取 trace-cmd 二进制输入 | [raw 输入](docs/raw-input.cn.md) |
| 分析 Host QEMU/KVM 进入与退出时序 | [Host KVM Timeline](docs/kvm.cn.md) |
| 打开大报告，选择交付方式 | [本地查看器](docs/viewer.cn.md) |
| 理解实现或维护发布流程 | [设计文档](docs/design.md) · [发布操作清单与验收记录](docs/releasing.cn.md) |

## 开发与验证

激活[虚拟环境](#安装)后，从仓库根目录执行 `python3 -m pip install '.[all]'` 可安装源码版；它不会编译 uftrace。需要构建采集器时，见[固定版本构建步骤](docs/uftrace.cn.md)。

```bash
tests/run.sh
```

测试覆盖解析、分析、命令行流程和浏览器交互。安装 Playwright／Chromium、Node 后
可执行浏览器和 JavaScript 检查；可选原生与真实内核测试还需对应依赖。
请按[发布验证说明](docs/releasing.cn.md)准备环境，不要将跳过的可选测试当作已覆盖。
第三方源码固定到 commit，uftrace 的本地修改通过可校验的补丁序列维护：
[依赖版本锁](third_party/README.md) · [uftrace 补丁](patches/uftrace/README.md)。

背景文章：[ftrace 可视化工具](https://mp.weixin.qq.com/s/xRVVgF5IDnLXGu2i-TbS5Q) ·
[续篇](https://mp.weixin.qq.com/s/Mq8uTR3c8V1gAR2zklsFPw) ·
[写了个 ftrace 可视化工具](https://mp.weixin.qq.com/s/rNiWXC8YlZiAjfcjv7QtQA)。

# FuncGraph

录制 Linux 函数调用，用浏览器在交互式 HTML 时间轴上离线分析。

[English](README.md) · [直接看样例报告](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html) · [下载](https://github.com/pengdonglin137/FuncGraph/releases) · [用户指南](docs/guide.cn.md)

[![CI](https://github.com/pengdonglin137/FuncGraph/actions/workflows/ci.yml/badge.svg)](https://github.com/pengdonglin137/FuncGraph/actions/workflows/ci.yml)

## 快速开始

**录制 → 生成 HTML → 浏览器打开。** [已有 `trace.txt`](#已有记录直接生成报告)？直接生成报告。

目标机装了 FuncGraph 就用 [`fgcapture`](#已装-funcgraph用-fgcapture)；没装就只拷一个 [`fgcapture.sh`](#目标机没装-funcgraph用-fgcapturesh)，不用装 Python。

两种录制方式都需要 Linux 测试机、root 权限和空闲的 tracefs。`--` 后的命令也以 root 运行，只用信任的命令。

### 已装 FuncGraph：用 `fgcapture`

[安装 wheel](#安装)并激活虚拟环境后，在 Bash 里运行：

```bash
type fgcapture fgreport >/dev/null &&
  work=$(mktemp -d "$PWD/funcgraph-capture.XXXXXX") &&
  sudo "$(command -v fgcapture)" -o "$work/trace.txt" -- cat /etc/hostname &&
  FG_CONFIG=/dev/null fgreport -P --report-mode single -o "$work/trace.html" "$work/trace.txt" -- --no-config
```

成功后打开终端打印的 `trace.html`，在 **Timeline** 点击一个函数块查看详情。把 `cat /etc/hostname` 换成你的被测命令即可。每次录制都使用新目录；排查问题时可以[同时保存采集日志](docs/capture.cn.md#录制并保留采集日志)。

### 目标机没装 FuncGraph：用 `fgcapture.sh`

在仓库目录运行[自带的 Bash 便捷脚本](fgcapture.sh)，或者只把脚本拷到 Linux 目标机运行。这种方式只录内核文本，目标机不用装 Python 或 wheel：

```bash
work=$(mktemp -d "$PWD/funcgraph-capture.XXXXXX") &&
  sudo bash ./fgcapture.sh -o "$work/trace.txt" -- cat /etc/hostname &&
  printf 'Trace: %s\n' "$work/trace.txt"
```

把 `trace.txt` 拷到分析机，[生成报告](#已有记录直接生成报告)即可。要录调度事件、二进制 `trace.dat`、用户态或混合调用，见[采集指南](docs/capture.cn.md)。

## 安装

内核文本录制和 HTML 分析：需要 Python **3.8+**，从 [GitHub Releases](https://github.com/pengdonglin137/FuncGraph/releases) 下载 `py3-none-any.whl`。其他采集模式见[安装包选择](docs/capture.cn.md#选择安装包与采集模式)。

在下载目录用 Bash 运行，不要加 `sudo`。把 `<version>` 换成文件名里的版本：

```bash
venv="$HOME/.venvs/funcgraph"
python3 -m venv "$venv" &&
  "$venv/bin/python" -m pip install './funcgraph-<version>-py3-none-any.whl' &&
  source "$venv/bin/activate"
```

新终端需重新执行 `source "$HOME/.venvs/funcgraph/bin/activate"`。安装遇到问题？看[安装指南](docs/guide.cn.md#2-安装)。

**不想录制？** [用样例生成报告](docs/examples.cn.md#用样例验证安装)。

## 已有记录：直接生成报告

如果是 ftrace 文本（包括 `fgcapture.sh` 的输出），在 `trace.txt` 所在目录运行：

```bash
FG_CONFIG=/dev/null fgreport -P --report-mode single -o trace.html trace.txt -- --no-config
```

生成报告不需要 root 或 `vmlinux`。成功后用浏览器打开 `trace.html`；要保留旧报告，请换一个 `-o` 路径。

其他输入：[二进制 `trace.dat`](docs/raw-input.cn.md#使用方法) · [uftrace 目录或 JSONL](docs/uftrace.cn.md#打开已有记录) · [识别未知格式](docs/raw-input.cn.md#识别来源不明的记录) · [打开已有报告](docs/viewer.cn.md#使用)。

## 试用 KernelShark 桌面包

只看 HTML 不需要 KernelShark。想用桌面查看器，见[安装和使用指南](integrations/kernelshark/preview-guide.md)；源码构建可[打开 ftrace 文本](integrations/kernelshark/README.md#open-ftrace-text--打开-ftrace-文本)。

## 文档导航

| 你想做什么 | 从哪里开始 |
| --- | --- |
| 选择采集模式、筛选事件或排查丢记录 | [采集指南](docs/capture.cn.md) |
| 阅读时间轴、筛选调用、对比或导出 | [实战示例](docs/examples.cn.md) · [用户指南](docs/guide.cn.md) |
| 配置源码、类型或预设 | [源码与类型](docs/guide.cn.md#核对源码和类型) · [配置和预设](docs/guide.cn.md#44-配置文件和预设) |
| 按报错排查或查参数 | [常见问题](docs/guide.cn.md#10-常见问题) · [CLI 参考](docs/cli.cn.md) |
| 从源码构建、验证或发布 | [开发与发布清单](docs/releasing.cn.md) |

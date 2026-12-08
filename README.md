# FuncGraph

Record Linux function calls and explore them in an interactive, offline HTML timeline.

[简体中文](README.cn.md) · [Open a sample report](https://pengdonglin137.github.io/FuncGraph/sample_mixed.html) · [Download](https://github.com/pengdonglin137/FuncGraph/releases) · [User guide](docs/guide.en.md)

[![CI](https://github.com/pengdonglin137/FuncGraph/actions/workflows/ci.yml/badge.svg)](https://github.com/pengdonglin137/FuncGraph/actions/workflows/ci.yml)

## Quick start

**Record → Generate HTML → Open in your browser.** [Already have `trace.txt`?](#already-have-a-trace-generate-a-report-directly) Skip recording.

Use the installed [`fgcapture`](#funcgraph-installed-fgcapture), or copy just [`fgcapture.sh`](#no-funcgraph-on-the-target-fgcapturesh) to a target without Python.

Both recorders need root and idle tracefs on a Linux test machine. The command after `--` also runs as root; only use commands you trust.

### FuncGraph installed: `fgcapture`

[Install the wheel](#install), activate the virtual environment, then paste this into Bash:

```bash
type fgcapture fgreport >/dev/null &&
  work=$(mktemp -d "$PWD/funcgraph-capture.XXXXXX") &&
  sudo "$(command -v fgcapture)" -o "$work/trace.txt" -- cat /etc/hostname &&
  FG_CONFIG=/dev/null fgreport -P --report-mode single -o "$work/trace.html" "$work/trace.txt" -- --no-config
```

On success, open the `trace.html` path printed in the terminal and click a function slice in **Timeline**. Replace `cat /etc/hostname` with your workload. Each run uses a new directory. See [how to save a capture log](docs/capture.md#record-with-a-capture-log) if you need to troubleshoot.

### No FuncGraph on the target: `fgcapture.sh`

Run the repository's [standalone Bash script](fgcapture.sh) from the checkout, or copy it to the Linux target and run it there. No Python or wheel is needed on the target for this kernel-only text capture:

```bash
work=$(mktemp -d "$PWD/funcgraph-capture.XXXXXX") &&
  sudo bash ./fgcapture.sh -o "$work/trace.txt" -- cat /etc/hostname &&
  printf 'Trace: %s\n' "$work/trace.txt"
```

Copy `trace.txt` to the analysis machine and [generate the report](#already-have-a-trace-generate-a-report-directly). For scheduler events, binary `trace.dat`, or user-space and mixed capture, see the [capture guide](docs/capture.md).

## Install

For kernel-text capture and HTML, use Python **3.8+** and download `py3-none-any.whl` from [GitHub Releases](https://github.com/pengdonglin137/FuncGraph/releases). For other capture modes, see [which package to install](docs/capture.md#choose-a-package-and-capture-mode).

From the download directory, run this in Bash without `sudo`. Replace `<version>` with the version in the filename:

```bash
venv="$HOME/.venvs/funcgraph"
python3 -m venv "$venv" &&
  "$venv/bin/python" -m pip install './funcgraph-<version>-py3-none-any.whl' &&
  source "$venv/bin/activate"
```

In a new shell, run `source "$HOME/.venvs/funcgraph/bin/activate"` again. See the [installation guide](docs/guide.en.md#2-installation) if you get stuck.

**Try it without recording:** [Generate a report from a sample](docs/examples.md#try-the-installed-wheel-with-a-sample).

## Already have a trace? Generate a report directly

For ftrace text (including output from `fgcapture.sh`), run from the directory containing `trace.txt`:

```bash
FG_CONFIG=/dev/null fgreport -P --report-mode single -o trace.html trace.txt -- --no-config
```

No root or `vmlinux` is needed to generate a report. On success, open `trace.html` in your browser; use a different `-o` path to keep an existing report.

Other inputs: [binary `trace.dat`](docs/raw-input.md#quick-start) · [uftrace directory or JSONL](docs/uftrace.md#open-a-recording-you-already-have) · [identify an unfamiliar format](docs/raw-input.md#identify-an-unfamiliar-recording) · [open an existing report](docs/viewer.md#usage).

## Try the KernelShark desktop preview

HTML reports do not need KernelShark. For the desktop viewer, see the [installation and usage guide](integrations/kernelshark/preview-guide.en.md); the source build can [open ftrace text](integrations/kernelshark/README.md#open-ftrace-text--打开-ftrace-文本).

## Documentation

| What you want to do | Where to start |
| --- | --- |
| Choose a capture mode, filter events or diagnose lost records | [Capture guide](docs/capture.md) |
| Read the timeline, filter calls, compare or export | [Worked examples](docs/examples.md) · [User guide](docs/guide.en.md) |
| Set up source, types, or presets | [Source and types](docs/guide.en.md#check-source-and-types) · [Configuration and presets](docs/guide.en.md#44-config-file-and-presets) |
| Diagnose an error or look up a flag | [Troubleshooting](docs/guide.en.md#10-faq) · [CLI reference](docs/cli.md) |
| Build, test or publish from source | [Development and release checklist](docs/releasing.md) |

# KernelShark in FuncGraph

| Provenance | Value |
| --- | --- |
| Upstream | `https://git.kernel.org/pub/scm/utils/trace-cmd/kernel-shark.git` |
| Tag | `kernelshark-v2.2.1` |
| Commit | `adbd1f326e655f6ef0c7c866580e8b13750446ab` |

The import incorporates the former `patches/kernelshark/series` through patch
0102. This is not an upstream upgrade. The upstream license texts are in
[`LICENSES`](LICENSES) and the icon license is in [`icons/CC_BY-4.0`](icons/CC_BY-4.0).
The source path is distinct from the old `third_party/kernelshark/` gitlink so
existing checkouts can update without first removing their submodule directory.

Edit the GUI, trace model and native plugins directly under [`src/`](src/).
FuncGraph-specific analysis and report integration are maintained under
[`integrations/kernelshark/`](../../integrations/kernelshark/). From the FuncGraph
root, run `bash integrations/kernelshark/build.sh` to build both. Use
`./fgreport kernelshark path/to/trace.dat` to run the result. The build uses
`build/kernelshark/` for generated files and binaries. Use the FuncGraph build
script rather than the standalone instructions in the upstream `README`.
CI also builds the desktop UI and plugin from the Python source distribution,
without a Git checkout or the old patch queue.

To review local changes, export the commit above from a separate upstream clone
into a scratch directory and compare it with this directory using
`git diff --no-index`. When upgrading, compare the old and new upstream trees,
merge the upstream changes while preserving FuncGraph behavior, and update the
provenance table in the same change. Rebuild the native UI and plugin together
and rerun the [GUI checks](../../integrations/kernelshark/README.md).

维护者直接修改 `src/` 中的原生界面和 trace 模型；FuncGraph 专用分析和报告逻辑仍在
`integrations/kernelshark/`。升级时用表中的上游提交作为旧基线做三方合并，保留本地
功能并更新来源记录，不再逐个维护补丁。

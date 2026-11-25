# KernelShark 补丁

`third_party/kernelshark` 固定为上游 KernelShark 2.2.1（`adbd1f326e655f6ef0c7c866580e8b13750446ab`），不在子模块内修改或提交。这里的 `series` 定义按顺序应用的补丁；构建只修改 `build/` 中的源码副本。

| 补丁 | 用途 |
| --- | --- |
| `0001-load-sibling-funcgraph-plugin.patch` | 仓库版 KernelShark 启动时加载相邻的 FuncGraph 插件；系统安装版不受影响，仍可用 `-p` 手动加载插件。 |
| `0002-expose-trace-view-bridge.patch` | 暴露已加载的事件行、A/B 标记和加载通知，允许调用树定位精确事件而不移动标记。调用树逻辑仍由插件维护。 |
| `0003-task-track-extension.patch` | 在原生主图为所选任务预留可变高度的子轨道；提供上下文菜单、绘制和精确行选择通知。普通重绘不再重复发送 A/B 变化通知。 |
| `0004-timeline-keyboard-navigation.patch` | 主图聚焦时支持 WASD、聚焦区间和全图适配；键盘缩放跟随鼠标指向的时间点，鼠标经过主图时不抢走搜索框的焦点。 |
| `0005-tabbed-trace-details.patch` | 让原始事件和插件的调用树共用一个可折叠的底部标签面板，保留全宽时间轴。 |

更新补丁时，在独立开发检出上以锁定提交为基线，用 `git format-patch` 导出，按顺序更新 `series`，再执行：

```bash
bash integrations/kernelshark/build.sh check
bash integrations/kernelshark/build.sh
```

升级上游时，同时更新子模块 gitlink、`third_party/versions.json`、此处基线和插件的 ABI 检查。随后重新验证构建、**Tools → FuncGraph Timeline**、**Tools → FuncGraph Call Tree** 和 **Tools → Analyze with FuncGraph**。与上游无关的界面集成代码仍放在 `integrations/kernelshark/`，不必做成上游补丁。

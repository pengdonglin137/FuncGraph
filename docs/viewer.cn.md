# 本地报告查看器

[English](viewer.md) · [使用指南](guide.cn.md) · [命令行参考](cli.cn.md#fgview)

`fgview` 通过本机只读 HTTP 打开已有报告，不转换 trace，也不改变报告的渲染方式。
如果手里只有原始 trace，请[先生成报告](../README.cn.md#已有记录直接生成报告)。

| 我想…… | 从这里开始 |
| --- | --- |
| 打开收到的报告，但不知道是什么格式 | [检查 HTML 入口](#没有生成日志怎么判断报告格式)，确认是否需要整个目录。 |
| 转换前选好输出格式 | [比较离线 HTML、Sidecar 和 Auto](#生成报告时怎么选格式)。 |
| 查看存放在另一台机器上的报告 | [在远端启动查看器，再转发端口到本机](#用本机浏览器查看远端-sidecar)。 |
| 发给同事报告和调查现场 | [分享完整副本，交接 Saved views](#分享报告)。 |
| 处理 `Sidecar data needs HTTP`、404 或校验失败 | [按错误选择恢复步骤](#常见问题)。 |
| 排查加载或筛选卡顿 | [先确认哪一步慢，再决定是否换格式](#排查大报告卡顿)。 |

## 使用

| 手里有什么 | 怎么打开 |
| --- | --- |
| 自包含的 `.html` 文件，包括离线窗口化 Text | 直接用浏览器打开文件，不需要 `fgview`。 |
| 含 `index.html` 和配套资源的 sidecar | 运行 `fgview REPORT_DIRECTORY --open`，传入**目录**，不要传 `index.html`。 |
| 打包的 sidecar，例如 `mixed.report.tar.gz` | 先[校验并解压可信压缩包](examples.cn.md#分享并重新打开-sidecar)，再打开**直接包含 `index.html`** 的目录。不要传压缩包或解压后的外层目录。 |
| `auto` 模式生成的报告目录 | 两种结果都能用 `fgview REPORT_DIRECTORY --open`。如果生成摘要显示 `single`，也可离线打开其中的 `index.html`。 |

例如，解压后入口是 `received-report/mixed.report/index.html`，安装 FuncGraph 后运行：

```bash
fgview "received-report/mixed.report" --open
```

把引号里的路径换成实际目录。从源码仓库运行时，把 `fgview` 换成 `./fgview`，并按仓库所在位置填写报告路径。

- 首行输出就是应打开的完整 URL，包含本次服务专用的随机路径。
- 只绑定 `127.0.0.1`。默认自动选择空闲端口，`--port 0` 含义相同；没有全网绑定参数。
- 只有 `--open` 才启动浏览器。启动浏览器失败时服务仍保持运行，可以手动打开打印的 URL。
- 按 Ctrl+C 关闭服务；旧 URL 随即失效，下次启动使用不同随机路径。
- `--help` 查看选项，`--version` 显示已安装的 FuncGraph 版本。

### 确认转换写出了报告

1. **先看退出状态和输出路径。** `funcgraph` 成功退出时会打印 `Generated interactive visualization:` 和写出路径。相对路径以运行命令的目录为准，不是原记录所在目录。`auto` 模式下，`Report entry:` 给出 `index.html` 的具体路径。再按上表决定直接打开 HTML，还是运行 `fgview`。
2. **如果写出失败，用同一份记录重试。** `Timeline: … slices` 在写文件之前就会打印。若还看到 `Error writing output file`，[先修正输出路径](#输出路径被拒绝时)，换一个输出名再试；不要打开原路径留下的旧报告。不用重录或更换解码器。
3. **再检查报告里的证据。** 写出了报告，不代表目标调用或事件一定在里面。`Resolved 0 … functions` 统计的是源码解析结果，不是实测调用数。如果没有函数切片，可先[查是否录到了调度数据](guide.cn.md#时间轴没有函数切片时怎么看)，或[判断数据在哪一步缺失](guide.cn.md#判断数据在哪一步缺失)。

### 没有生成日志，怎么判断报告格式

如果只收到一个 HTML，或者收到报告目录却没有生成日志，先检查 HTML 本身。把 `received.html` 换成实际路径；如果手里是目录，就检查其中的 `index.html`。这条命令只读取文件，不运行其中的脚本：

```bash
grep -Eo \
  -e '^[[:space:]]*<script type="application/json" id="(fgDataManifest|tlData|cmpData)"[ >]' \
  -e '^[[:space:]]*<div id="textViewport" role="region" aria-label="Trace text">' \
  -- "received.html"
```

按下表从上往下判断，不按标记在文件里出现的顺序判断：

| 找到的标记 | 怎么打开 |
| --- | --- |
| 有 `fgDataManifest`，即使同时有 `textViewport` | 这是 sidecar。在**完整报告目录**上运行 `fgview "trace-report" --open`，把路径换成实际目录。若只收到 `index.html` 或缺少 `data-…/`，请索取完整目录或离线版；改名或只托管这个 HTML 不会恢复数据。 |
| 无 `fgDataManifest`，有 `tlData` 或 `cmpData` | HTML 内嵌了 Timeline 或 Compare 数据，可直接用浏览器打开。有 Compare 不代表一定有 Timeline。 |
| 只有 `textViewport` | 纯 Text 报告可直接用浏览器打开。确认所需的原始行实际能看到；仅凭标记不能判断文件是否完整。原本需要 Timeline 或 Compare 时，[核对生成了哪些视图](guide.cn.md#报告缺少标签页)。 |
| 没有匹配或读取报错 | 尚未确认格式。先核对路径，或向发送方确认报告是怎么生成的。 |

不要以 `data-…/` 是否存在为准：`auto` 从 sidecar 切回单文件后，会留下旧数据目录，供尚未刷新的页面使用。若只打算发送离线 `index.html`，先单独复制出来打开，核对要分享的视图和证据。这些标记不验证文件完整性，也不表示不可信文件可以安全打开。

### 更新目录报告后怎么打开

| 发生了什么 | 怎么操作 |
| --- | --- |
| 重新生成到原来的 `sidecar` 或 `auto` 报告目录 | 等生成成功，再刷新 `fgview` 打印的地址，不用重启查看器。未刷新的标签页仍显示旧报告，继续读取它原来的资源。 |
| 移动了报告、解压了新副本，或者在同一路径替换了整个目录 | 用 Ctrl+C 停掉旧 `fgview`，运行 `fgview NEW_REPORT_DIRECTORY --open`，打开新打印的地址。旧进程仍指向启动时打开的目录，刷新不会切到替换后的目录。 |
| 只想把新报告发给别人 | 在新目录里生成并核对，再[打包这个新目录](examples.cn.md#分享并重新打开-sidecar)。不要打包反复使用的旧目录，里面可能还留有旧版报告的数据。 |

还有人在查看旧版报告时，不要删除它的 `data-…/` 目录。如果需要分开保留两版或腾出磁盘空间，先在新目录生成并验证替代报告，再关闭旧标签页和查看器，归档或移除旧目录。如果之后还要回到旧报告的分析位置，先[导出 Saved views](examples.cn.md#交接分析现场)；新报告的数据变了，就不能导入旧视图。

### 重启后找不到已保存的视图

**Saved views** 显示空列表，不一定是书签被删了。浏览器按访问地址的协议、主机名和端口分别保存设置；`fgview` 默认选空闲端口，重启后可能换端口。随机路径虽然每次都变，但它不影响浏览器存储。

1. 查上次地址里的端口。如果上次用的是 `127.0.0.1:9000`，且端口可用，就用同一端口重新启动：`fgview trace-report --port 9000`。打开这次打印的**新地址**，不要复用旧随机路径，也不要把 `127.0.0.1` 换成 `localhost`。
2. 用原来的浏览器配置打开同一报告，在 **Timeline → Tools → Saved views…** 查看列表，再点视图名称恢复。复用端口只是找回原存储，不会自动跳到书签，也不会让不同报告的书签通用。
3. 必须换端口、换浏览器或从离线 HTML 换到 HTTP 时，先在还能看到书签的原页面点 **Import / export → Export views**，或用已有的视图 JSON 备份。打开匹配报告，在新地址用 **Import views…** 导入，再点名称恢复。只复制 `index.html` 或报告目录不会带走书签。

如果已报 `different report data`，换回原报告。手上只有从同一记录生成的裁剪版时，可以[按入口时间和返回值重新定位](examples.cn.md#只有裁剪报告时重新定位同一次调用)，不能导入原视图。

如果原地址也没有书签，检查是否换过浏览器配置、清过站点数据，或重新生成了内容不同的报告。如果某个标签页仍显示书签，但有浏览器存储警告，[先导出，再刷新该标签页](#浏览器无法保存书签时)。

### 浏览器无法保存书签时

如果对话框提示 **Browser storage is unavailable or full**（或 **Browser storage is unavailable**），新的改动只保留在当前标签页。即使界面提示已保存，刷新后也可能只看到以前成功写入的书签。

1. **刷新或关闭标签页前**，打开 **Timeline → Tools → Saved views… → Import / export → Export views**，保留下载的 JSON。它包含当前标签页显示的整份列表，包括未能写入浏览器存储的书签。
2. 打开**匹配的报告**，在 **Saved views** 里选择 **Import / export → Import views…**，选中 JSON，然后**点视图名称**恢复调用或范围。只导入不会跳转 Timeline。
3. 如果导入后仍显示警告，**保留 JSON**：本标签页可以使用导入的书签，刷新后需要再次导入。如果原标签页已经关闭且没有导出，重新打开相同地址也不能找回只保留在原标签页里的改动。

### 另一标签页改过 Saved views

看到 **Saved views changed in another tab**，表示另一标签页已更改同一报告的书签列表。当前操作（保存、删除或导入）被拒绝，**没有覆盖已保存的内容**。不必清除站点数据，也不要反复点保存。

1. **刷新前先保留现场。** 如果刚才保存失败，先另外记下名称、备注以及要恢复的调用或范围。**Import / export → Export views** 可以备份当前标签页已保存的列表，但不包括这次保存失败的视图，也不包括另一标签页的新改动。
2. **刷新当前报告**，重新打开 **Timeline → Tools → Saved views…**，确认列表已更新。如果是新建视图，重新定位调用或范围，再填入名称和备注保存；如果刚才是删除或导入，先核对更新后的列表，再决定是否重试。
3. 只有想恢复旧列表中的某些项时才导入备份。导入会合并，可能把另一标签页刚删除的项加回来；可以先[只保留要恢复的视图](examples.cn.md#只发送一条已保存的视图)。

### 用本机浏览器查看远端 sidecar

报告目录在无桌面的采集机上，且你已有获准使用端口转发的 SSH 账户时，可以不用搬整个目录。`fgview` 和 SSH 转发的监听端都只绑定各自机器的回环地址。自包含的 `.html` 则直接复制到本机打开，无需转发。

1. 在远端终端进入报告目录的上一级，启动查看器（不加 `--open`），保留进程和终端打印的完整 URL：

   ```bash
   fgview trace-report --port 9000
   ```

2. 在**本机另一个终端**启动转发。将 `analyst@capture-host` 换成平时使用的 SSH 账户和主机，并保持此命令运行：

   ```bash
   ssh -N -o ExitOnForwardFailure=yes -L 127.0.0.1:9000:127.0.0.1:9000 analyst@capture-host
   ```

3. 在本机浏览器原样打开第一步的 URL。保留 `127.0.0.1`、端口和随机路径，不要换成采集机的主机名。

**两端端口必须相同。** `fgview` 校验浏览器发送的主机和端口；端口不同会返回 `403`。任一端的 `9000` 被占用，就换一个两端都空闲的端口，重启查看器和转发，再使用新 URL。看完在两个终端分别按 Ctrl+C。若环境不允许 SSH 转发，按[发送前清单](#只发送想分享的数据)核对后，复制整个目录到本机查看；不要把查看器暴露到网络上。

## 生成报告时怎么选格式

| 需求 | 生成方式 | 打开或发送什么 |
| --- | --- | --- |
| 要一个能离线打开、方便发送的文件 | 先用默认方式：`fgreport -o trace.html trace.txt`。符合条件的大报告会自动启用窗口化 Text。 | `trace.html` |
| 仍要单文件，但小报告也希望直接使用窗口化 Text | [显式选择 `single-windowed`](#离线窗口化-html)。它减少一次渲染的 Text 行数，不减少从磁盘读入的 HTML。 | `trace-windowed.html` |
| 只在需要时从磁盘读取 Text 和源码块 | [显式选择 `sidecar`](#生成-sidecar-报告)。收发双方都能运行本地查看器时再选。 | 完整的 `trace-report` 目录，用 `fgview trace-report --open` 打开。 |
| 对一批报告应用同一大小规则 | [带字节阈值的 `auto`](#超过显式字节阈值时自动切换)。即使结果为 `single`，也要指定独立输出目录。 | `fgview` 打开目录；仅当生成提示为 `Automatic report mode: single` 时，也可以双击 `index.html`。 |

接收方不能运行 `fgview` 时，请生成离线 HTML 再分享。窗口化 Text 是阅读方式，不意味着必须使用 HTTP。需要用浏览器查找整篇 trace 或打印时，切换到 **Full Text**。

## 排查大报告卡顿

- **滚动或切到 Text 时卡：** 如果正在用 **Full Text** 且有 **Windowed Text** 按钮，先切回窗口化模式。它减少同时挂载的行数，但浏览器仍要读完整个自包含 HTML。如果旧报告没有这个选项，又需要离线打开，可重新生成 [`single-windowed`](#离线窗口化-html)。
- **整个 HTML 打开慢，但主要看 Timeline：** 试试 [sidecar](#生成-sidecar-报告)，让 Text 和源码块延后读取。这改变的是读取时机，不是报告包含哪些调用；不会缩小 Timeline 本身的数据，也不限制浏览器总内存用量。用 `fgview` 打开已有 HTML 不会把它转换成 sidecar。
- **图表能打开，但应用过滤慢：** 先[确认过滤是在等提交、正在运行，还是已经失败](#过滤慢时先看状态)，不用急着重新生成。只想按名称跳到某个函数时，用 **Find function**。
- **只是想找一段时间或某个任务：** 先放大 Timeline 或用 [Text 过滤器](guide.cn.md#57-统一过滤器)。缩放复位或清除过滤即可看到其余数据，不用重新生成。
- **Timeline 本身太重，或只需要部分调用：** 保留原 trace，另生成一份范围更小的报告。生成时省略的调用，不能靠清除浏览器过滤找回来。

下面是两个独立的选择。以 ftrace 文本为例，第一条命令省略 Text，但不限定时间范围；第二条保留 Text，按**调用树根调用的开始时间**筛选，不是按是否与区间重叠筛选：

```bash
funcgraph --no-config --timeline --no-text-view --output trace-timeline.html trace.txt
funcgraph --no-config --timeline --time-range +800us:+830us --output trace-interval.html trace.txt
```

带 `+` 的时间相对于输入的首个时间戳，不是相对于当前 Timeline 的缩放范围。区间前开始的树即使与区间重叠也可能被省略；选中的树则可能延伸到区间结束之后。见[浏览器选区与裁剪的对照示例](examples.cn.md#从选区生成小报告)和 [CLI 参考](cli.cn.md#funcgraph)。示例忽略已保存的配置，便于对照。

### Text 打开很慢时

点开 **Text** 后，先看提示，再决定等待、补齐文件，还是换一份报告。Timeline 能打开，不代表 Text 已经加载。

| 报告显示 | 怎么处理 |
| --- | --- |
| **Text omitted** | 生成时省略了逐行记录，即使还有 **Text** 按钮，等待或刷新也不会补回。可以先[在 Timeline 核对调用](examples.cn.md#没有-text-时怎么核对调用)；需要原始行时，[用原始记录重生成含 Text 的报告](guide.cn.md#报告缺少标签页)。 |
| **Loading Text rows**，带行数进度 | 浏览器正在读取 Text 分块。可以等待；若出现 **Back to Timeline**，也可以先返回时间轴，之后再打开 **Text**。行还没显示不等于需要重新生成。 |
| **Unable to open text**，报 `404`、`size mismatch` 或 `checksum mismatch`，并有 **Retry** | [核对打开方式并恢复原始资源](#恢复缺失或损坏的-sidecar-资源)。如果只把 `index.html` 传给了 `fgview`，改为打开整个目录。当前查看器能读到正确资源后，再点 **Retry**；切换渲染模式不会补回缺失文件。 |
| **Unable to open text**，带 **Reload report** 按钮 | Text 初始化失败。点 **Reload report** 重新打开页面，从头初始化 Text。如果问题复现，保留完整报错以便排查。 |
| **This browser cannot decompress report data** | 换用支持 gzip 解压的浏览器，或[重新生成不压缩的窗口化 HTML](#浏览器无法解压窗口化报告)。只去掉 `gzip` 参数可能仍会触发默认压缩。 |
| **Preparing Text…** 或 **Preparing Text navigation…** | 浏览器正在准备界面或行导航索引。如果只需要时间轴，看到 **Back to Timeline** 时可直接返回，不必重新生成报告。 |
| 打开 Full Text 时出现 **Finishing Text layout…** | 浏览器即将布局全部记录行，可能暂时无响应。若只查看某一行，可[用窗口化 Text 打开同一行](#窗口化-text-与-full-text)，不必等 Text 工具栏恢复响应。 |

### 只保留 Timeline 和源码

想在 Timeline 看调用点代码，但不需要逐行 **Text**？在仓库根目录用同一份 JSONL 生成两份报告。这个样例的用户态调用点已记录，不用重录或准备内核镜像：

```bash
fgreport -P -o timeline-positions.html samples/sample_mixed.jsonl -- \
    --no-config --no-text-view --user-src samples
fgreport -P -o timeline-source.html samples/sample_mixed.jsonl -- \
    --no-config --no-text-view --user-src samples --keep-source
```

在两份报告的 **Find function** 输入 `^receive_frame$`，按两次 Enter 选中第二次调用（`2 / 2 calls`）。两份都能看到记录里的调用点 `demo_mixed.c:49`，但只有 `timeline-source.html` 提供源码片段。向下滚动详情到 **User call site source**（若已收起就展开），可看到高亮的 `MSG_DONTWAIT` 调用行。`--keep-source` 保留生成时能解析并读取的源码；分析自己的记录时仍需要[匹配的调试和源码文件](guide.cn.md#核对源码和类型)。

两份报告的 **trace lines** 仍显示行号，但不能打开原始 Text 行。如果还需要搜索原始事件或逐行核对，去掉 `--no-text-view` 和 `--keep-source`，或使用[延后加载 Text 的 sidecar](#生成-sidecar-报告)。省略 Text 不等于脱敏；发送前仍要[检查报告实际包含的内容](#只发送想分享的数据)。

### 有行号却看不到源码

在 **Timeline** 选中具体调用或内联切片。**Call stack** 或内联链里的 `文件:行号` 是源码位置；**trace lines → line N** 跳到 **Text** 的原始记录行，不是源码行。内嵌源码正文和 ↗ 网页链接也各自独立。

| 看到什么 | 先做什么 |
| --- | --- |
| Timeline 的悬停提示显示 **Select the call to retry** | 点击该切片，不必继续悬停等待。在调用详情中展开已收起的 **Call site source**。如果面板仍报错，按下方 **Source not loaded:** 一行处理。 |
| **Call site source** 或 **User call site source** 等源码面板已收起 | 展开面板。Sidecar 可以在这里加载对应的源码块，不需要先打开 Text。 |
| **Loading source…** | 正在读取和校验源码块；等它完成，不用重新生成。 |
| 源码面板显示 **Source not loaded:**，后面是 HTTP 404、大小或校验和不匹配 | 这是报告资源读取失败，不是调用地址解析失败。用 `fgview` 打开包含 `index.html` 的**完整目录**。如果副本缺文件或版本混用，把同一份完整报告解压到新目录并重新打开，不要改清单。若只是临时读取失败，资源恢复后可在原面板点 **Retry**，不必重新找调用。 |
| 内联切片提示 **Source excerpt not included in this report**，或有源码位置却没有面板和加载错误 | 这份报告没有嵌入选中位置的正文。内联链有源码外链时可先用外链。需要内嵌正文时，用同一份记录和[匹配的源码输入](guide.cn.md#核对源码和类型)重新生成。如果省略了 Text，也检查是否同时指定了 `--keep-source`。刷新或换查看器不会补出正文。 |
| 内嵌源码能打开，但 ↗ 链接报 404 或代码对不上 | 这是报告以外的源码网页。[核对外链版本或去掉外链](examples.cn.md#只修正内核源码外链不改内嵌正文)；恢复 sidecar 资源不会改变这个地址。 |

**如果手上只有报告：** 加载失败时，向发送方索取**同一次生成的完整报告**；正文原本就没嵌入时，请对方**重新生成带正文的报告**，不要只重发旧文件。用函数名、任务和入口时间戳定位同一次调用，也可提供同一份报告的 **trace lines → line N**。如果是内联切片，再附内联帧名和 `文件:行号`。查看内嵌正文不需要原始源码树；访问 ↗ 链接则需要能打开相应的源码站点。

### 过滤慢时先看状态

Timeline 的 **Find function** 在当前过滤范围内按名称高亮并跳转，不会加载 Text 过滤索引，也不会改变已应用的过滤。要修改过滤，打开 **Tools → Filter calls** 并点 **Apply**。Text 显示匹配的行；Timeline 会淡化未匹配的调用，调用统计只纳入匹配项。显示 **Unapplied changes** 表示表达式还没有提交。

- **Loading full-trace filter index…：** 即使 Timeline 已经显示，sidecar 仍可能需要加载过滤索引。过滤针对整份报告，不限于画面上可见的时段。新查询完成前，原来的过滤结果仍生效。要取消新查询但保留原结果，点进过滤输入框按 Esc；**Clear** 则会连已应用的过滤一起清除。
- **Filter not applied：** 过滤没有应用，原结果仍生效。如果报 HTTP 404 或校验失败，先[检查报告目录和配套资源](#常见问题)，不用改过滤表达式。资源可用后，在 Timeline 点 **Retry filter**；如果已改写表达式，改点 **Apply**。可用[临时报告走一遍恢复步骤](#练习恢复缺失的筛选索引)。

## 分享报告

- **自包含 HTML：** 发送文件即可，接收方只需要浏览器。
- **Sidecar：** 把整个报告目录打包，连同校验和一起发送。接收方校验后解压到新目录，再在自己的电脑运行
  `fgview`。不要发送终端打印的 `127.0.0.1` 地址，它只在运行服务的电脑上有效。
  参见[打包和重新打开的示例](examples.cn.md#分享并重新打开-sidecar)。
- **只想指向一条原始记录：** 附上 [Text 行号或 `#L…` 片段](examples.cn.md#分享一条-text-原始行)。接收方把片段加在同一份报告的本地地址上。如果报告显示 `Text omitted`，先[核对 Timeline 里还保留了什么](examples.cn.md#没有-text-时怎么核对调用)。
- **想发证据但不发报告：** [复制并检查所需的 Text 行](examples.cn.md#只复制原始行不发送报告)。复制范围由 Text 的显示条件决定，不是屏幕上当前可见的几行。
- **想发统计，不发报告：** [选择统计 CSV](#选择统计-csv)，区分选定时段与生成报告时纳入的全部调用。
- **要一起发送调查位置和备注：** 另附 [Saved views JSON](examples.cn.md#交接分析现场)。接收方需要先打开匹配的报告，再导入视图并点名称恢复；分享 HTML 或目录本身不会带上浏览器中的视图。若接收方使用另一种输出格式，见[离线 HTML 与 sidecar 的交接示例](examples.cn.md#在离线-html-和-sidecar-之间交接)。

从 KernelShark 交接时，[另存 HTML 并检查实际副本](../integrations/kernelshark/preview-guide.md#保存并核对要交接的-html)。**Export Session** 生成的是[桌面会话 JSON](../integrations/kernelshark/preview-guide.md#续看分析或发给同事)，不能作为 Saved views 导入浏览器。

### 收到报告后核对所需证据

打开**实际交接的副本**，不要用原来打开的标签页代替。收到 `#L…` 行号或 Saved views 时，先确认打开的是发送方所指的那份报告。压缩包校验通过只说明传输的字节一致；Timeline 出现只说明时间轴已打开。两者都不能证明目标 Text 行或源码片段已包含且可以读取。

| 要核对什么 | 在收到的副本里怎么检查 |
| --- | --- |
| 保存的调查位置和筛选 | 导入 JSON 后点保存的视图名称，核对调用或区间以及筛选结果。若导入成功但点击后没有跳转，见[导入成功但未恢复](examples.cn.md#导入成功但未恢复)。 |
| 原始事件或返回记录 | [打开约定的 Text 行](examples.cn.md#分享一条-text-原始行)，核对时间戳、任务和值。页头的 **Text omitted** 或所选调用 **Actions** 菜单里的 **Text view is not included in this report**，都表示生成时没有纳入 Text。请发送方重导包含 Text 的报告，或发送核对过的几行原文。用 `fgview` 打开同一批文件不会补出这些行。 |
| 报告里嵌入的源码片段 | 选中约定的调用，展开 **Call site source** 或 **User call site source**，核对高亮代码，不要只看 **Call stack** 里的 `文件:行号`。如果只有位置且没有加载报错，请[回到生成端核对源码选项](#有行号却看不到源码)；接收方查看已嵌入的正文不需要另装源码树。 |
| Timeline 正常，但 Text 或源码面板报错 | 如果出现 HTTP 404、大小或校验和不匹配，[核对副本或恢复同一份报告的资源](#恢复缺失或损坏的-sidecar-资源)，不要用另一份报告的资源替代。 |

可以用 [sidecar 交接示例](examples.cn.md#分享并重新打开-sidecar)练习：选中第二次 `receive_frame`，在源码面板核对 `MSG_DONTWAIT`，再跳到 Text 第 `1439` 行。发送前，打开实际要交接的压缩包解压副本或 HTML 试一遍，并告诉接收方要核对哪次调用或哪一行。

#### 不用浏览器校验 sidecar

在没有桌面的机器上，也能对**解压后的交接副本**做一次只读检查。压缩包校验只检查传输是否一致；下面的命令读取 `index.html` 实际引用的清单，逐个核对其中资源的大小和 SHA-256。不读取旧版本留下的其他 `data-…/` 目录。

把 `trace-report` 换成实际包含 `index.html` 的目录。只用于可信的 FuncGraph sidecar，不用于自包含 HTML。只需 Python 3，不需要 `fgview`。

```bash
python3 - "trace-report" <<'PY'
import hashlib
import json
from pathlib import Path
import re
import sys

def checked(directory, descriptor):
    path = directory
    for part in descriptor["file"].split("/"):
        if not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.-]*", part):
            raise ValueError(f"Invalid resource path: {descriptor['file']}")
        path = path / part
        if path.is_symlink():
            raise ValueError(f"Unexpected symbolic link: {path}")
    if not path.is_file():
        raise ValueError(f"Missing or non-regular file: {path}")
    digest, size = hashlib.sha256(), 0
    with path.open("rb") as resource:
        for block in iter(lambda: resource.read(1024 * 1024), b""):
            size += len(block)
            digest.update(block)
    if size != descriptor["bytes"] or digest.hexdigest() != descriptor["sha256"]:
        raise ValueError(f"Size or checksum mismatch: {path}")
    return path

try:
    root = Path(sys.argv[1])
    entry = root / "index.html"
    if entry.is_symlink() or not entry.is_file():
        raise ValueError(f"Missing or non-regular entry: {entry}")
    match = re.search(r'<script type="application/json" id="fgDataManifest">(.*?)</script>',
                      entry.read_text(encoding="utf-8"), re.S)
    if not match:
        raise ValueError("No sidecar descriptor in index.html; check the report format")
    descriptor = json.loads(match[1])
    manifest_path = checked(root, descriptor["manifest"])
    manifest = json.loads(manifest_path.read_bytes())
    if descriptor["version"] != 1 or manifest["version"] != 1 or manifest["report_id"] != descriptor["report_id"]:
        raise ValueError(f"Manifest identity or version mismatch: {manifest_path}")
    resources = manifest["resources"]
    for resource in resources.values():
        checked(manifest_path.parent, resource)
except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
    sys.exit(str(error))
print(f"Sidecar OK: {len(resources)} resources verified via {manifest_path}")
PY
```

检查失败时，记下报错里的路径，[恢复同一次生成的完整副本](#恢复缺失或损坏的-sidecar-资源)。命令会读取所有引用的资源，大报告可能耗时。`Sidecar OK` 不代表报告包含某一条 Text 或某段源码，也不代表报告可放心执行；仍要[打开实际副本核对所需证据](#收到报告后核对所需证据)。

### 只发送想分享的数据

1. **在生成时裁剪，不要只在浏览器里筛选。** 浏览器筛选只改变视图，接收方可以清除筛选。
   如果不想把无关调用写入文件，请用原始记录重新生成报告。
   [`recv-only.html` 示例](examples.cn.md#选择搜索筛选还是裁剪)用 `--graph` 保留
   `recvfrom` 调用树，不写入 `sendto`。这种裁剪支持 ftrace 文本和解码后的 trace-cmd 输入，
   不支持 uftrace 目录和 JSONL。如果不希望对方看到某些 uftrace 调用，不能只在浏览器里隐藏后就把报告发出去。
2. **检查新报告是否仍含敏感数据。** 裁剪不等于脱敏。保留的调用可能仍带有参数、返回值、
   地址、路径和嵌入源码。例如，即使用了 `--no-text-view`，样例中的 `__sys_recvfrom`
   参数里也仍有 `ubuf=0x4c7300`。如果这些信息不能外发，就不要直接发送该报告。
   点页头的 **ⓘ**：**Environment → Hostname** 是生成报告的机器，不一定是采集机；
   **Parameters** 可能显示原始记录路径和生成参数。`--no-config` 和 `--no-text-view` 都不会隐藏这些信息。
3. **核对实际要发送的文件。** 将 sidecar 生成到**新的独立目录**，再打包整个目录；
   复用旧目录可能把旧报告数据也发出去。[查看压缩包清单](examples.cn.md#分享并重新打开-sidecar)，确认没有多余的 `data-…/` 或其他文件。
   若同时导出 Saved views，请单独检查 JSON 里的所有
   视图名称、备注、搜索词和筛选式：它包含该报告已保存的全部视图，不只当前这一条。只需交接一条时，可[在独立配置中生成精简的 JSON](examples.cn.md#只发送一条已保存的视图)而不删除原书签。
   原始 trace 和调试文件另行保存，供重新生成报告使用。

### 选择统计 CSV

| 你需要什么 | 从哪里导出 | 发送前核对什么 |
| --- | --- | --- |
| 选定时段的汇总 | 通过 **Timeline → Tools → Select range** 选区，再点范围汇总里的 **Export CSV**。统计遵循所选轨道和已应用的调用筛选，不导出 p99。[CPU 和深度显示选项不缩小这份 CSV](examples.cn.md#只显示一个-cpu-后为何仍导出其他调用)。 | `scope` 可能包含任务名和 PID，`filter` 保留实际的筛选表达式；连同函数名一起检查。对方已有同一份报告时，可[按 CSV 边界回到那段时间](examples.cn.md#回到导出的时间范围)。 |
| 生成报告时纳入的全部调用的每函数次数或 p99 | [命令行 `--export`](#只发送每函数统计)。在浏览器里选时间范围或设置筛选，都不会更改这份 CSV。 | 确认输入和生成选项只纳入了准备统计的数据，再检查导出的名称和数值。 |
| 两份记录的每函数差值 | **Compare → Export CSV**。包含所有匹配行，不限当前页；不含分位数。要比 p50 或 p99，[分别导出两侧](examples.cn.md#差值为零时仍可能有分布变化)。 | 另记哪份是 Base、哪份是 Current，以及 `changed only`、函数筛选和是否扣除了跟踪开销；不要把零差值当作两侧分布相同。 |

#### 只发送每函数统计

对方只需要调用次数或 p99 时，不必发送 HTML。下面的命令会同时生成两个文件；请在自己的工作目录中使用未占用的输出文件名：

```bash
funcgraph --no-config --timeline --no-text-view \
    --export functions-to-share.csv --output private-review.html trace.txt
```

把 `trace.txt` 换成实际记录。只检查并发送 `functions-to-share.csv`，不要一起发送 `private-review.html`。
`.csv` 导出包含每函数的名称、次数、耗时统计和错误计数（有用户态和内核态区分时还会标出地址空间），
不含 HTML 的主机名、输入路径或调用参数字段。函数名和统计本身仍可能敏感，发送前要逐列核对。
比较 p99 前，在本机用 [JSON 和原始行核对耗时来源](examples.cn.md#在比较-csv-之前核对耗时来源)。别直接用完整 `.json` 代替要发送的 CSV：它可能含记录路径、任务名、PID 和更详细的分析记录。对方需要计时证据时，另行说明是否发现耗时估算、边界缺失或丢事件标记；没核对过就注明未知。

## 单文件与目录模式

**单文件模式**只提供指定的 HTML 文件，不能通过猜测文件名访问任何兄弟文件。适用于当前的自包含报告，不会顺带暴露旁边的源码或工作目录。

**目录模式**要求存在 `index.html`，会提供所选目录下普通、非隐藏的文件，包括嵌套 JSON 资源，但不提供目录列表。必须选择独立报告目录：它不是仅允许 manifest 资源的白名单，不能指向包含其他私人文件的整个源码/工作目录。Sidecar 使用此模式读取相对资源。

## 生成 Sidecar 报告

```bash
funcgraph trace.txt --timeline --report-mode sidecar --enable-fold --filter --output trace-report
fgview trace-report --open
```

文本和二进制 raw 输入共用此输出模式；转换二进制记录仍需要 [raw 解码器](raw-input.cn.md#可选依赖)。Sidecar 必须配合 `--timeline`，输出为独立目录而非文件，并通过 HTTP 打开。默认离线输出不会自动创建 Sidecar 目录。

### 离线窗口化 HTML

未指定输出模式时，带 Timeline 且经过命令行预筛选后仍有至少 75,000 行 Text 的
离线报告默认使用 gzip 窗口化 HTML。更小的报告、纯 Text 或省略 Text 的报告仍使用普通格式。
`fgreport` 也使用这一默认策略，不会因为原始输入超过 150,000 行而省略 Text。
显式 `--report-mode` 可覆盖默认选择：`--report-mode single` 直接挂载完整 Text（`fgreport`
在纯文本输入超过 150,000 行时还需加 `--text`，才能绕过旧的省略规则）；
目标浏览器不支持 gzip 解压时，可用 `--windowed-compression none` 保留自动窗口化但不压缩。

```bash
funcgraph trace.txt --timeline --report-mode single-windowed --enable-fold --filter --output trace-windowed.html
```

直接在浏览器打开或复制这个 HTML 文件；不需要 `fgview` 或配套目录。首次默认进入
Timeline，打开 Text 时按需解析可见行，最多挂载 160 条。完整筛选索引和源码也在文件内。
需要整篇浏览器查找或打印时选择 **Full Text**。该模式需要 `--timeline`，不与
`--no-text-view` 同用；`fgreport --report-mode single-windowed --open` 默认输出 `.html`。
索引和转义可能让文件更大。`--windowed-compression gzip` 会压缩内嵌的 Text 索引、正文分块和源码，浏览器通过 gzip `DecompressionStream` 按需解压。打开时仍会读入整个 HTML；如果希望按视图读取磁盘，使用 sidecar。

#### 浏览器无法解压窗口化报告

如果 Timeline 能打开，但 Text 或源码提示 **This browser cannot decompress report data**，可换用支持 gzip `DecompressionStream` 的浏览器，或由报告生成者显式禁用压缩：

```bash
funcgraph trace.txt --timeline --report-mode single-windowed --windowed-compression none \
    --enable-fold --filter --output trace-compatible.html
```

保留原命令所用的采集范围、筛选和源码参数，只改压缩方式并另存一个文件。不要仅删掉 `--windowed-compression gzip`：筛选后达到 75,000 行 Text 时，省略压缩参数仍会默认使用 gzip。新文件仍是窗口化 Text，可离线单文件打开，不必重录。

### 超过显式字节阈值时自动切换

```bash
# 示例阈值为 64 MiB，不是内置默认值，也不表示所有环境都适用。
funcgraph trace.txt --timeline --report-mode auto --sidecar-threshold 67108864 --output trace-report
fgview trace-report --open
# 包装脚本默认输出 trace.report，超过 15 万行也保留 Text。
fgreport --report-mode auto --sidecar-threshold 67108864 --open trace.txt
```

Auto 同样需要 `--timeline`，且两种结果的输出目标都为独立**目录**。按假想完整单文件 HTML 的未压缩 UTF-8 字节数判断，包含 Text、内嵌源码、视图数据和脚本；只有严格 `>` 才采用 sidecar，恰好相等或更小均为可离线打开的自包含 `index.html`。阈值是非负整数字节数；`0` 让任意非空报告进入 sidecar。**没有默认阈值**，auto 未指定阈值时在处理前报错。trace 行数、压缩文件体积、外壳大小不作为判断依据，避免相同行数但源码池大小不同的报告被误判。

CLI 输出实际模式、完整 HTML 字节数、阈值和入口路径；进入 sidecar 时还会输出经过 shell 引号处理的 `fgview` 命令。两种结果均可用 `fgview` 打开。目录模式下 `fgreport --open` 在前台启动本机只读服务，按 Ctrl+C 结束，不再打开 `file://` 目录地址。两个选项均支持 INI 默认值/preset，也可用 `fgreport init NAME --report-mode auto --sidecar-threshold BYTES` 保存；显式 `--report-mode single` 覆盖配置的 auto，恢复普通 HTML 文件输出。显式选择 `single-windowed`、`sidecar` 或 `auto` 会默认保留 Text。

生成仍完整渲染一次，并暂存过滤索引；未超限时丢弃该索引。临时磁盘需要容纳完整 HTML、索引，以及超限后的外置资源，不减少解析或符号解析工作。更新已托管目录可在两种模式间切换，入口路径不变；切回 single 也保留旧 sidecar 资源供已打开页面使用，不能仅凭历史资源目录判断当前模式。首次生成的小报告只发布 `index.html` 和隐藏归属标记。下述发布保护同样适用于两种结果。

### 输出路径被拒绝时

先核对 `--report-mode`，不要急着改动或删除现有文件。`single` 和 `single-windowed` 输出一个 HTML **文件**；`sidecar` 和 `auto` 输出一个报告**目录**，即使 `auto` 最终显示 `Automatic report mode: single` 也是如此。

| 报错 | 怎么处理 |
| --- | --- |
| `output directory … does not exist` 或 `is not writable` | 检查 `--output` 的**上一级目录**。目录不存在就先创建，没权限就换到当前用户可写的位置。 |
| `report destination is not a regular file` | 单文件模式要传文件名，如 `reports/trace-v2.html`，不要传报告目录。 |
| `sidecar output is not a directory` 或 `sidecar output must not be a symlink` | 目录模式应另选一个新目录路径，不能用现有 HTML 文件或符号链接。 |
| `refusing to overwrite an unmanaged non-empty directory`、`unrecognized sidecar report marker` 或 `managed sidecar output requires a regular index.html` | 换一个独立的新目录。如果旧报告是复制来的，请把完整压缩包解压到新目录，连同隐藏的 `.funcgraph-sidecar` 标记一起保留。不要手动补写标记，也不要通过删除无关文件来强行更新。 |
| `No space left on device` | 把输出放到空间足够的文件系统。生成时会在目标同级位置暂存文件；更新时可能需要同时容纳新产物和旧报告。 |

例如，要保留旧报告并从同一份记录生成新 sidecar，可以选一个尚未使用的 `reports/trace-v2`：

```bash
mkdir -p reports
funcgraph --no-config --timeline --report-mode sidecar --output reports/trace-v2 trace.txt
```

用 `fgview reports/trace-v2 --open` 打开新目录。先验证新报告再归档旧报告；归档时保留整个目录。

### 窗口化 Text 与 Full Text

浏览大 trace 或使用报告内筛选时，选 **Windowed Text**，不需要一次渲染全部行。
要用浏览器原生的整篇查找、全选或打印，选 **Full Text**，等待全部 Text 加载和渲染。
对于分块 sidecar，可在 `fgview` 打印的地址后加 `?text=windowed` 或 `?text=full`，
指定 Text 的初始渲染模式；不会改变输出格式或 `auto` 的字节阈值。
新生成的分块 sidecar 达到 65,536 条记录或 64 MiB Text 正文时默认使用
[窗口化 Text](performance-text-window.md)。

**要找尚未显示的事件？** 用 **Text → Filter** 筛选整份报告，不要用浏览器查找结果推断记录是否存在。例如[按事件名查找唤醒记录](examples.cn.md#按事件名查找唤醒记录)，再检查事件正文里的目标 PID。

**不挂载 Full Text，也能打开同一行。** 例如查看器地址以 `index.html#L8500` 结尾，
就改成 `index.html?text=windowed#L8500`。保留地址其余部分，包括查看器的随机路径。
参数要放在 `#L8500` **前面**；如果已有查询参数，就改掉原有的 `text` 值，或在 `#` 前
追加 `&text=windowed`。Text 工具栏无响应时，可以用新标签页打开这个地址。报告支持
窗口化时，Text 会定位到原来那一行，并显示 **Full Text** 切换按钮。打开链接仍需读取
Text 索引和目标行所在的分块，但不必加载全部记录行的分块。

### Sidecar 加载行为

至少 1 MiB 的外置资源使用最多两个按需启动的 SHA-256 Worker，原始缓冲区转移而非复制；
通过大小/摘要校验后才解码和缓存。`fgview` 的 CSP 只新增允许本页生成的 `blob:` Worker，
网络仍限同源，不允许远程 Worker。浏览器无 Worker 能力、无法启动或 5 秒内未就绪时，
自动保留主线程完整校验；运行中的 Worker 失败会让池内活动校验任务报错，Retry 使用主线程。
优先复用空闲 Worker，否则选择未完成预约最少的 Worker，启动中的预约也计入负载。
取消独立校验任务只终止它所在的 Worker，不影响其他消费者、资源任务或已预约请求。
两个 Worker 的限制不是待处理资源或总内存上限；实测见[并行校验](performance-checksum-workers.md)。
Text 最多预取下一网络块，仍在全部准备后挂载；
这不是视口窗口化。实测、开销和限制见 [Text 交付优化](performance-text-delivery.md)。

- 首次 Timeline 读取完整模型，不获取 Text/Compare/源码正文，不创建逐行 Text DOM。精简的 trace 行号 → source ID 索引仍内嵌；源码 HTML 按最多 64 条源码记录放入 `source-<首个ID>.json`。展开 Text 源码或已打开的 Timeline 调用点面板时只读取对应块；收起的调用点面板等到打开才请求。已解析的悬停位置直接使用 Timeline 紧凑位置，不请求源码 HTML；旧版/未知位置可读取对应块回退。
- 源码块沿用大小/SHA-256 校验和共享请求；等待时显示 **Loading source…**，失败提供 **Retry**，不显示部分代码。收起、替换/关闭详情或离开视图会取消当前消费者，忽略迟到结果；离开时尚未加载完成的展开面板在返回后重新请求，同块的其他消费者可继续完成。新生成报告的 sidecar 源码资源缓存采用 LRU，最多保留 **8 块且合计不超过 16 MiB 的已校验 UTF-8 JSON 字节数**，实际读取或加载命中才刷新顺序。超限淘汰最久未读的块，已显示的源码不消失，需要时重新下载并校验；单块超过 16 MiB 仍可完整查看，但不保留在资源缓存，也不挤掉其他块。chain/flat 按钮继续同步。预算不是 JS heap、并发请求或完整报告的内存上限：单条大源码不会拆开，已填充 DOM 和完整模型仍可能累积。单文件和 auto 未超阈值的输出继续完整内嵌源码，保留离线行为；旧报告需重新生成才能使用此策略。
- Timeline 统一过滤首次读取 `text-index.json`，按 Text 表达式和调用树语义扫描全部 trace 行，不创建 Text DOM。进度可用 Escape / Clear 取消，新查询替代旧查询；失败保留上次结果并提供 **Retry filter**。完整索引缓存至 Text 挂载；下载、解析和调用树准备仍占用主线程及内存。
- 首次进入 Text、跳转 trace 行号或访问 `#L<number>` 时，按所选模式准备 Text。新生成且超过 4,096 条原始记录（含表头）的 sidecar 使用 `text-<first>.html`，每块最多 4,096 条。窗口模式读取完整索引及所需分块；完整模式逐块读取全部行，不先构造一个完整 Text HTML 字符串。小型/旧报告仍使用完整 `text.html`。Text HTML 资源缓存独立限制为最多 4 块、合计 16 MiB 已校验 UTF-8 字节；真实读取刷新 LRU，单块超预算仍可加载但不缓存，预算不约束并发请求、JS heap 或完整报告内存。
- Text 在文档外累计全部行与元数据，显示加载/准备进度，期间可返回 Timeline、切换标签或按 Escape；取消会丢弃未挂载节点，不暴露半成品行。分块路径重入复用仍在缓存的资源，已淘汰的块需要重读；旧单资源路径保留原有完整 HTML 缓存行为。全部结果挂载前，**Finishing Text layout…** 先获得绘制机会；最后的初始化/布局仍同步执行，可能阻塞。使用前重新应用当前过滤，成功后释放索引及 Text HTML 资源缓存。完整 Text DOM 随后常驻，不是视口窗口化，也没有 DOM 上限；总打开时间不保证更短。保存的 Text 偏好和行号锚点直接打开 Text。没有索引的旧 sidecar 仍以完整 Text 过滤。
- 资源请求/校验或文档外 Text 解析失败可 Retry；Escape/返回可取消当前视图的等待/准备，迟到结果不会激活旧视图。若最后的 Text 初始化中途失败，提供 **Reload report**，不复用半初始化的监听器/状态。已有报告需要重新生成才能使用新的准备流程。
- 索引和已挂载 Text 的过滤共用完整记录模型。延后加载的 Text 复用已准备的索引模型，或在节点尚未挂载时快照全部原始行，不为准备 Text 额外请求索引。行快照、校验和完整折叠元数据都在准备阶段协作让出执行机会，保留状态反馈和取消入口；最终挂载时才发布完整模型，首次折叠直接复用。挂载前元数据失败可 Retry；取消丢弃部分工作，已校验 HTML 遵循上述资源缓存策略。内嵌 Text 仍保留惰性同步准备。生成的折叠摘要不属于 trace 输入，稳定元数据不受任务/耗时重排影响。释放 `fgData` 输入缓存并不释放这份逻辑模型：记录和完整 DOM 仍常驻。这是将工作纳入可见准备过程，并未移出主线程；完整就绪时间可能增加，初始化/实际布局仍可能阻塞，导航和展示也没有虚拟化。已有报告需重新生成，才能使用这些行为及修复后的 `sort:asc` / `sort:desc` 指令。
- 新分块 Text 仅在浏览器支持 `content-visibility: auto`、内在块尺寸及 `:has()` 时跳过离屏布局；全部原始行仍已挂载，分析不缩减到可见范围。离屏占位按报告现有字体/内边距估算非空行、空行和源码可展开行尺寸，过滤、折叠及重排不读取几何信息即可刷新；已访问块在内容或响应式断点变化后清除浏览器记忆尺寸，避免旧高度留下空白。尺寸估算不是跨字体回退的像素级总高度保证，遇到更长行时横向范围可能增长。选中/聚焦块及展开源码保留正常布局，避免焦点目标和源码高度丢失。远距离跳行立即到达，不跨离屏块做平滑动画；附近导航仍平滑，旧锚点的延迟滚动不得覆盖新键盘目标或其他视图。打印和不支持的浏览器使用完整布局。访问更多块后浏览器样式/布局内存仍可能累积，不代表 DOM/模型内存有界，也不是虚拟列表。
- `--no-text-view` 继续省略 Text，也不生成 Text 资源；`--keep-source` 的源码解析语义不变。
- 挂载后的 Text 也共用非 DOM 的折叠成员、计数与可见性模型。过滤及 Clear 保留祖先折叠，展开仍尊重被拒绝的行，只恢复可见行保存的源码状态。普通折叠按预建的精确成员范围访问子树，不再为查找成员扫描全 trace；批量折叠只投影实际改变状态的子树并集，每行一次，任务交错的其他行不被包进范围。范围索引增加准备和常驻内存成本，深度控制及完整 DOM 布局仍有全量工作；该折叠索引与上述网络分块独立，并不提供窗口化，已有报告需重新生成。
- Text 导航索引完整数字行号及源码展开能力，不保存 DOM 节点。延后准备在挂载前采集这些事实，完成后才发布；取消/重入遵循上述资源缓存策略。少量可见性变化增量更新计数树，最近/循环目标及首末跳转按秩查找，不再因局部折叠刷新全表候选。大量变化改为延后一次线性重建，避免全量过滤逐行更新树；重排仍提交完整展示排列并保留选中行身份。初始准备、全量过滤/重排、源码展开、原生焦点/滚动和完整布局仍有全量或 DOM 工作。这不是窗口化渲染或有界内存；实测与边界见 [Text 导航性能记录](performance-text-navigation.md)。

产物含 `index.html`、隐藏归属标记及不可变的 `data-<report-id>/` 资源（manifest、Timeline、可选 Compare、完整 Text 和源码块），记录精确 UTF-8 字节数及 SHA-256。共享/归档必须携带**整个目录**，不能只复制 index.html。

本地 72,176 行 trace 实测，完整 Timeline 就绪中位数由 1.87s 降到 0.34s，采样 renderer RSS 由约 758 降到 202 MiB；但首次完整 Text 挂载单次仍需 8.46s。不是所有机器/trace 的性能承诺，方法、限制与可复测脚本见[设计 §8.7](design.md#87-显式-sidecar-的首次-timeline2026-11-10)。

发布先在目标同级目录完整生成、同步。新/空目录仅在全部成功后发布；拒绝非空且无标记的目录、文件目标及输出符号链接。更新已标记资源包时先发布新版本资源，最后原子替换 index.html；失败保留旧入口。旧资源目录故意保留，保证已打开页面仍能读取，所以反复更新会增加磁盘占用；清理时先关闭旧查看器/页面，再删除旧资源包目录后重新生成，或改用新的独立目录。

查看器通过打开的目录句柄固定所选根目录；不提供根下的符号链接、路径逃逸、隐藏路径、FIFO 或其他非普通文件。若显式选择的入口路径本身是符号链接，则选中其解析后的目标。平台必须支持目录相对且不跟随符号链接的文件访问；缺少能力时明确报错，不降级成不受限服务器。

## Text 横向阅读

新报告把 Text 正文的横向滚动与页头、标签页和工具栏分开；超长参数、符号、路径和源码仍完整保留，不截断 trace 来适应屏幕。触屏横滑、鼠标/触控板横向滚动，以及 `h` / `l`（含大写）只移动正文，输入框不拦截这些字母。纵向滚动仍属于整页，不增加一个嵌套的纵向列表。行号锚点、键盘纵向导航和视图往返保留横向阅读位置；过滤移除内容或窗口变宽时，浏览器仍可按实际范围收敛位置。

分块 sidecar 继续跳过离屏布局，并记住已布局块的横向尺寸，避免远跳后因宽行暂时离屏而把阅读位置复位。尚未访问的更长行仍可能增加横向范围。内容/响应式尺寸失效策略保持不变；这不减少 DOM、模型或加载记录数，也不是有界内存或虚拟列表。单文件和 sidecar 均适用，旧报告需重新生成。实现、实测与边界见 [Text 横向阅读记录](performance-text-viewport.md)。

新报告的行号复制、源码单击/双击共用正文级事件委托，不再为每条 trace 行绑定这些处理器。原有键盘、触屏、源码链接、折叠和文本选择方式不变；重排和视图切换不重复绑定。旧报告需重新生成。这减少事件处理开销，但完整 DOM/模型仍保留；[实测与边界](performance-text-interactions.md)不等于窗口化完成。

## 安全与加载边界

只支持 GET/HEAD。请求必须使用有效的回环 Host 和本次随机路径；显式跨源 Origin 被拒绝，没有 CORS、上传、编辑、删除或 shell 接口。响应禁止缓存和 MIME 嗅探、限制跨源读取，并提供兼容报告现有内联脚本/样式及同源 fetch 的内容安全策略。

请只打开可信报告。报告的 JavaScript 仍会在浏览器中执行；查看器不是 HTML 净化器或安全沙箱。随机 URL 不是多用户认证，获知地址的本地用户仍可读取所选资源。不要将它当作公开报告共享服务。

启动不会解析或提前读取 Timeline、Text、源码资源；发送文件时每次读取不超过 1 MiB，HEAD 不读取正文。这只限制查看器的传输缓冲，不限制浏览器内存。完整性校验、取消和重试仍由 `fgData` 负责，普通报告依然内嵌全部数据。

## 常见问题

### 命令没启动、整页 404，还是面板 404？

| 错误出现在哪里 | 下一步 |
| --- | --- |
| `fgview` 终端报错，没有打印 URL | 先核对命令里的路径。解压了 sidecar 就选直接包含 `index.html` 的目录；只有自包含 HTML 才可以把单个文件传给查看器。 |
| 浏览器只显示 `Report resource not found.`，没看到报告界面 | 从**当前仍在运行的** `fgview` 终端重新复制完整地址，保留端口和随机路径。不要用 `127.0.0.1:端口` 代替，也不要用上次启动留下的书签。若浏览器提示连接不上，先确认查看器还在运行。 |
| 报告界面出现了，但面板提示 `Unable to load … (HTTP 404)` | 如果启动时传的是 `index.html`，按 Ctrl+C 停止，再用**报告目录**启动，打开新地址。只换地址不能让原进程提供同目录的其他文件。如果已经传的是目录，按[资源恢复步骤](#恢复缺失或损坏的-sidecar-资源)检查报错里的文件。 |

- **Timeline 能打开，但没有 Text 或源码片段**：[区分未导出与加载失败](#收到报告后核对所需证据)。
- **Sidecar data needs HTTP**：对包含 `index.html` 的目录运行 `fgview REPORT_DIRECTORY --open`，使用打印的 HTTP 地址，不要直接双击 `index.html`。
- **Report resource size mismatch / checksum mismatch**：浏览器收到的文件与报告清单不符，按下方流程重新打开完整副本。
- **403**：使用打印的地址，不要改成自定义域名或从其他源发起请求。如果走 [SSH 转发](#用本机浏览器查看远端-sidecar)，还要检查两端端口是否一致。
- **端口被占用**：只在本机看时，可以省略 `--port` 或用 `--port 0` 自动选择端口。用 SSH 转发时，显式选两端都空闲的同一个端口。
- **替换整个目录后还是看到旧报告**：[重启 `fgview`，打开新打印的地址](#更新目录报告后怎么打开)。旧进程不会自动切换到同路径下的新目录。
- **平台缺少安全文件访问能力**：使用支持目录相对 no-follow 访问的平台，不提供不安全回退。单文件 HTML 仍可脱离查看器离线打开。

### 恢复缺失或损坏的 sidecar 资源

1. 如果接收的副本不完整、校验失败，或不确定文件来自哪次生成，先按[分享示例](examples.cn.md#分享并重新打开-sidecar)校验压缩包；校验通过后解压到**新目录**，再用 `fgview /path/to/fresh-report --open` 打开，别把新文件覆盖到旧目录。如果拿不到完整压缩包，请发送方重发，或从原始 trace 重新生成。
2. 如果只是某个资源暂时不可用，先从报错确定文件名。比如 `Unable to load text-4096.html (HTTP 404)` 缺的是一个 Text 分块，不是 `text.html`。目录里有多个 `data-…/` 时，在浏览器开发者工具的 **Network** 面板中重试加载，找失败请求地址里的 `data-…/text-4096.html`。已打开的标签页可能还在读旧版本，因此不要选最新的目录来猜。
3. 只有能在当前报告目录的**原相对路径**恢复同次生成的原始文件时，才在原处修复。恢复后在报错面板点 **Retry**；手动筛选失败时点 **Retry filter**；[恢复 Saved views 失败](examples.cn.md#导入成功但未恢复)时再点视图名称。无需重新打开报告，浏览器会重新请求并校验该资源。如果无法确认文件版本，按第 1 步更换完整副本。

不要混用不同次生成的 `index.html` 和 `data-…`，也不要修改清单来跳过校验。

#### 练习：恢复缺失的筛选索引

从仓库根目录在 Bash 中执行。只移动新生成的临时报告里的索引，不要在正在使用的报告上做这个练习：

```bash
work=$(mktemp -d) &&
  fgreport -P --report-mode sidecar -o "$work/filter-retry.report" \
    samples/sample_io.txt -- --no-config &&
  index=("$work/filter-retry.report"/data-*/text-index.json) &&
  mv -- "${index[0]}" "${index[0]}.bak" &&
  printf 'Report: %s\n' "$work/filter-retry.report"
```

1. 在另一个终端运行 `fgview "/path/to/filter-retry.report" --open`，把引号内替换为 `Report:` 后打印的完整路径。切到 **Timeline**，用 **Find function** 搜索 `^__x64_sys_recvfrom$` 并按 Enter。仍能找到 **1 / 2 calls**，说明时间轴可以定位调用，但不代表筛选索引也可读。
2. 打开 **Tools → Filter calls**，应用 `func:^__x64_sys_recvfrom$`。看到 **Filter not applied** 和 `Unable to load text-index.json (HTTP 404)` 时，不要改查询；这不是零匹配。
3. 保持浏览器标签页和 `fgview` 打开，回到第一个终端，把原索引移回原位置：

   ```bash
   mv -- "${index[0]}.bak" "${index[0]}"
   ```

4. 在原页面点 **Retry filter**。不刷新也能看到 **2 of 485 calls**，说明同一个查询已成功应用。练习结束后，在运行 `fgview` 的终端按 Ctrl+C。实际排错时，如果只找到另一次生成的同名索引，应[换用同一次生成的完整报告](#恢复缺失或损坏的-sidecar-资源)，不要拿它替换缺失文件。

English: [Local Report Viewer](viewer.md)。后续 sidecar 工作见[按需加载方案](plans/2026-11-10-sidecar-lazy-loading.md)。

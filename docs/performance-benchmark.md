# Zort Windows Markdown 性能对照

测试日期为 2026-11-26。测试机使用 Intel Core 7 250H、31.5 GiB 可用物理内存和 Windows 11 26H2（26300.9974）。桌面为 2560 × 1440，Windows 报告刷新率约 59 Hz。

## 首屏与内存实测

**同一份 1 MiB 多块笔记，Zort 首屏中位数为 390 ms，Typora 1.14.15 为 4,316 ms。** 两者都识别到了同一正文标记，各 5 次。Zort 的耗时约为 Typora 的 1/11，首屏后 1 秒的进程私有提交量为 99 MiB，Typora 为 1,250 MiB。

| 软件与模式 | 1 MiB 多块 | 10 MiB 多块 | 10 MiB 单代码块 | 1 MiB 私有提交量 |
| --- | ---: | ---: | ---: | ---: |
| Zort x64 Release，可视编辑 | 390 ms，5/5 | 554 ms，5/5 | 423 ms，5/5 | 99 MiB |
| Typora 1.14.15，默认可视编辑 | 4,316 ms，5/5 | 14 秒内 0/5 | 14 秒内 0/5 | 1,250 MiB |
| Notepad++ 8.9.9.1，纯文本对照 | 893 ms，5/5 | 895 ms，5/5 | 899 ms，5/5 | 81 MiB |

Zort 两个 10 MiB 用例都存在较慢的首个样本。多块的范围为 522–1,386 ms，单代码块为 405–1,329 ms。Typora 的 1 MiB 范围为 4,184–4,352 ms。Typora 的两个 10 MiB 用例都更新了标题，随后额外复跑各一次，分别得到 457 和 448 个可用画面采样，持续到 14 秒，始终没识别到完整标记。两次诊断的根进程在截止前仍存活。原始数据保留这些未确认样本，便于和崩溃或探针无画面的情况区分。

Notepad++ 在 100 MiB 单代码块中取得 902 ms 首屏中位数，5/5 次确认，私有提交量中位数为 307 MiB。这个对照只打开和绘制 Markdown 源码。它体现了纯文本编辑路径在大文件体积增加时的稳定性，也说明固定启动成本会改变小文件的排序。

Zort 的 100 MiB 正常桌面复测确认了 2/3 次首屏，分别为 792 ms 和 973 ms，首次未确认样本只有一小段时间能采到窗口像素。两次确认样本的私有提交量分别为 507 和 535 MiB。早期在受限环境运行的 5 次中只确认了 1 次，两个环境的样本单独保留。百兆首屏稳定性和内存仍需继续验证。

## Zort 分段测量

同一 Release 文档核心和 DirectWrite，在一个已启动的独立基准进程里做预热和 5 次采样。首屏排版一列包含前 20 个逻辑行的显示投影、样式设置和 DirectWrite 度量。它不包含进程启动、Direct2D 绘制、GPU 提交和桌面合成。下列均为中位数。

| 文件 | 逻辑行数 | 读取 | UTF-8 校验、分行、围栏索引 | 前 20 行排版 | 中部单字符事务 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 MiB 多块 | 112,747 | 0.71 ms | 13.20 ms | 0.88 ms | 2.9 µs |
| 10 MiB 多块 | 1,127,497 | 4.66 ms | 147.69 ms | 0.85 ms | 2.7 µs |
| 10 MiB 单代码块 | 238,319 | 4.36 ms | 38.27 ms | 0.17 ms | 3.0 µs |
| 100 MiB 单代码块 | 2,383,134 | 41.91 ms | 484.31 ms | 0.21 ms | 3.9 µs |

所有单字符事务只重扫了两行。这个指标只覆盖文档事务，键盘输入到屏幕呈现的延迟尚未测量。两个 10 MiB 文件体积几乎相同，多块文件的全文索引耗时约为单代码块的 3.9 倍。文件打开的下一轮优化优先落在逐行存储的内存占用、全文扫描和数据复制上。前 20 行已排版的数据规模很小，可以继续复用当前原生绘制接口。

## 渲染核心对照

| 软件 | Windows 上的正文路径 | 公开资料能确认的设计 |
| --- | --- | --- |
| Zort | Win32 → 逐行 Markdown 投影 → DirectWrite + Direct2D → D3D11/DXGI | 原文为 UTF-8，全文建立逻辑行与围栏状态，按可见范围创建文字布局。当前原型覆盖 ATX 标题、常见强调与代码，采用固定行高。 |
| Typora | Electron/Chromium → HTML/CSS 可视编辑 | 官方说明确认 Windows 的框架、Live Preview 和 CSS 主题。完整解析器、DOM 构建策略及视口虚拟化细节没有公开依据。 [框架与故障排查](https://support.typora.io/Trouble-Shooting/) · [Live Preview](https://support.typora.io/Quick-Start/) · [CSS 主题](https://support.typora.io/About-Themes/) |
| MarkText | Electron/Chromium → Muya → DOM | Muya 使用 Markdown 块模型和浏览器 DOM 构建可视编辑。独立源码模式使用 CodeMirror。 [v0.23.0 架构](https://github.com/marktext/marktext/blob/v0.23.0/packages/website/content/docs/dev/ARCHITECTURE.md) · [Muya 说明](https://github.com/marktext/muya) |
| Obsidian | Electron/Chromium → CodeMirror 6 编辑组件与装饰 | Live Preview 借助编辑组件隐藏源码或替换为可编辑的视觉元素。官方编辑扩展示例可在 `visibleRanges` 内生成装饰。阅读视图是另一种测量对象。 [桌面框架](https://obsidian.md/help/updates) · [编辑与阅读模式](https://obsidian.md/help/edit-and-read) · [装饰与可见范围](https://docs.obsidian.md/Plugins/Editor/Decorations) |
| Joplin | Electron 桌面端 → TinyMCE 富文本视图，另有 Markdown 源码和预览路径 | 富文本编辑使用 TinyMCE。独立 Markdown 渲染包依赖 `markdown-it`。笔记通常先导入配置目录。 [TinyMCE 集成](https://github.com/laurent22/joplin/tree/dev/packages/app-desktop/gui/NoteEditor/NoteBody/TinyMCE) · [预览依赖](https://github.com/laurent22/joplin/blob/dev/packages/renderer/package.json) · [富文本编辑](https://joplinapp.org/help/apps/rich_text_editor/) |
| Folia | WinUI 3 外壳 → 原生文档画布 → Direct2D/DirectWrite | 统一块树、可保留原始写法的行内 CST 和视口渲染计划。原生路线最贴近 Zort，功能覆盖更广。 [原生架构](https://github.com/water2004/Folia) · [WinUI 绘制管线](https://github.com/water2004/Folia/blob/master/src/app-winui/README.md) |
| Notepad++ | Win32 → Scintilla 文本编辑组件 | 纯文本编辑与词法样式，显示 Markdown 源码。Windows Scintilla 支持 GDI、DirectWrite/Direct2D 等绘制选项。 [Notepad++ 源码](https://github.com/notepad-plus-plus/notepad-plus-plus) · [Scintilla 绘制选项](https://www.scintilla.org/ScintillaDoc.html#SCI_SETTECHNOLOGY) |

**11 倍是两套完整应用在这份文件上的打开到可见差异。** 其中包含启动、读盘、构建文档结构、排版和合成。Zort 当前处理的语法和界面功能少于成熟编辑器。Typora 的闭源流水线也没有分段数据，现有结果无法单独衡量 GPU、DOM 或 Markdown 解析。Obsidian 公开的按视口装饰是一种可借鉴的 Web 方案。Folia 的原生架构可以继续作为同绘制 API 的功能对照。

## 便携包验证结果

| 软件 | 验证结果 |
| --- | --- |
| MarkText 0.23.0 和 0.17.1 | 两个版本都使用官方 x64 ZIP 与隔离配置。0.23.0 在创建编辑窗口前退出，诊断码为 `0x80000003`。另试 0.17.1，去掉配置参数并使用独立环境后，仍在创建窗口前退出，诊断码为 `0xFFFF7003`。无桌面首屏数据。 [0.23.0 发布](https://github.com/marktext/marktext/releases/tag/v0.23.0) · [0.17.1 发布](https://github.com/marktext/marktext/releases/tag/v0.17.1) |
| Folia 0.4.0 | 校验并仅解包官方 MSI，成功启动到空白编辑窗口。命令行校准未打开指定样本。经文件对话框提交同一份 1 MiB 文件后，窗口显示正在解析。观察期间未确认正文，未把这次交互路径混入首屏表。 [官方发布](https://github.com/water2004/Folia/releases/tag/v0.4.0) |
| Joplin 3.7.24 | 校验后启动官方便携包。16 秒的启动检查未识别到归属该测试进程的窗口。Joplin 的文件入口是导入到笔记本，适合单独设计已导入笔记的切换测试。 [官方发布](https://github.com/laurent22/joplin/releases/tag/v3.7.24) · [Markdown 导入](https://joplinapp.org/help/apps/import_export/#importing-from-markdown-files) |
| Obsidian 1.15.1 | 校验官方发布件并只解压 x64 文件。分别尝试恢复单笔记临时仓库，以及额外传入官方打开 URI。进程在出现编辑窗口前退出，复查诊断码为 `0x80000003`。无桌面首屏数据。 [官方发布](https://obsidian.md/changelog/2026-11-12-desktop-v1.15.1/) · [官方 URI](https://obsidian.md/help/uri) |

Obsidian 与 MarkText 的退出发生在正文探针之前，无法由此判断它们的渲染速度。Obsidian 的架构条目来自官方文档，窗口退出结果仅限这台机器上的临时解包运行。

## MarkText 所用 Muya 的独立测试

在本机安装的 Chrome 158.0.8127.36 无头模式中运行发布版 `@muyajs/core` 0.2.0，浏览器沙箱保持启用。计时从 `new Muya` 开始，到合成标题的实际编辑 DOM 可以返回视口内的文字几何为止。浏览器已启动，打包脚本、读盘、数据传送及桌面合成均在成功样本的计时之外。这组独立库数据单列，MarkText 的桌面壳、功能配置和应用启动另有开销。 [MarkText 的 Muya 依赖](https://github.com/marktext/marktext/blob/v0.23.0/packages/desktop/package.json) · [Muya 编辑 API](https://github.com/marktext/muya)

| 语料 | 首次确认标题排版 | 样本 |
| --- | ---: | ---: |
| 183 字节校准 | 41.4 ms | 3/3，中位数 |
| 约 64 KiB 多块 | 2,394 ms | 3/3，中位数 |
| 1 MiB 多块 | 20 秒内未确认 | 0/1 |
| 10 MiB 单代码块 | 867 ms | 1/1 |
| 10 MiB 多块 | 20 秒内未确认 | 0/1 |

64 KiB 多块样本的构造中位数为 53.6 ms，`init()` 中位数为 2,340.5 ms。`init()` 包含构建可编辑块、挂载 DOM 和焦点初始化等工作。10 MiB 单代码块比这个小得多的多块样本更快出现在视口里。两个 10 MiB 应用用例和这个库测试使用相同校验值的合成输入，说明文件形状值得在大文件评估中单列。大型样本的小样本量适合复现和定位，不能给出可靠的尾延迟估计。

## 口径与复现

- 首屏从启动新应用进程计时。系统文件缓存未清空。用两份不同正文标记校准每款软件的窗口画面，再独立重开确认校准有效。画面探针每轮至少等待 12 ms，能够采到无遮挡的合成像素时逐次核对正文签名。窗口标题与标记首次匹配分别记录。
- 多块语料高密度重复短标题、粗体、行内代码和小代码块。单代码块语料的首屏具有相同标记，随后马上进入巨型围栏。围栏无语言声明，语料不含图片、链接、表格、公式或插件。参加同机对照的应用使用相同字节的文件，以 SHA-256 核对。该语料侧重放大文档结构和行数差异，阅读视图、滚动掉帧与输入呈现有各自的测量口径。
- 各应用进程树的私有提交量在首次确认标记约 1 秒后采样。这个指标包含应用框架和子进程，占用口径与物理内存、工作集及显存不同。14 秒内没有正文匹配以未确认记录，不参与中位数。正文标记可见也不能代替编辑就绪验证。
- 使用仓库中的 `benchmarks/windows_open.py` 实际生成语料和日志。`--scratch` 应指向独立空的临时目录，`--app-args` 接受 JSON 字符串数组，`--cases` 控制工作负载。`--obsidian-live-preview` 会准备独立配置和每个用例单独的一个文件仓库。构建时加 `-D ZORT_BUILD_BENCHMARKS=ON` 可获得 `zort_open_stages.exe`。用相同的 `.md` 文件运行这个阶段探针，输出为 CSV。

[首屏原始数据](benchmark-data/windows-open-2026-11-26.csv) · [Zort 分段原始数据](benchmark-data/zort-stages-2026-11-26.csv) · [Muya 原始数据](benchmark-data/muya-chrome-2026-11-26.csv)

```powershell
python benchmarks/windows_open.py --app out/release/Zort.exe --scratch out/local-perf --output out/local-perf/open.csv --trials 5
cmake -S . -B out/release -D ZORT_BUILD_BENCHMARKS=ON
cmake --build out/release --target zort_open_stages
.\out\release\zort_open_stages.exe out/local-perf/mixed-1.md out/local-perf/mixed-10.md out/local-perf/code-10.md out/local-perf/code-100.md
```

Muya 测试脚本为 `benchmarks/muya-browser.js` 和 `benchmarks/muya-browser-run.mjs`。把两个脚本复制到临时 Node 工作目录，安装 `@muyajs/core@0.2.0`、`esbuild@0.28.2`、`playwright-core@1.65.1`。用 esbuild 以浏览器 IIFE 格式把入口打包为 `bundle.js`，字体和图片资源使用 `dataurl` 加载器。执行 `node muya-browser-run.mjs <Chrome.exe> <结果.csv> <语料.md...>`。脚本从该目录加载 `bundle.js` 和打包生成的 `bundle.css`。

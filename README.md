# Zort

Zort 是面向大 Markdown 文件的 Windows 原生可视编辑器。当前原型在同一画布上支持 UTF-8 文件的打开、编辑和保存，使用 DirectWrite、Direct2D 和 DXGI。三级标题、粗体和围栏代码块的 Markdown 标记在可视模式中隐藏，正文直接可编辑。

## 构建和运行

在 Visual Studio 2026 的 x64 开发者命令提示符中运行以下命令。需要安装 C++ 桌面开发工具、Windows SDK、CMake 和 NuGet。

```powershell
cmake -S . -B out/winui-native -G "Visual Studio 18 2026" -A x64 -D ZORT_WINUI=ON
cmake --build out/winui-native --config Release --resolve-package-references=on
ctest --test-dir out/winui-native -C Release --output-on-failure
.\out\winui-native\Release\Zort.exe
```

文件和视图菜单、工作区目录、编辑工具栏、插入面板、查找、超链接表单和文档滚动条由 WinUI 3 绘制。正文画布使用独立子窗口和原生 DirectWrite、Direct2D、DXGI，打开和保存文件使用 Windows 文件选择器。运行时文件随 `Release` 目录生成，移动可执行文件时请保留整个目录。

应用也接受一个本地 Markdown 文件路径作为命令行参数。`Ctrl+O` 打开，`Ctrl+S` 保存，`Ctrl+Shift+M` 切换可视与源码模式。方向键、选区、剪贴板与撤销共用同一份原文。按住 Shift 滚动可查看长行的后半部分。

`Ctrl+Shift+O` 打开工作区文件夹，`Ctrl+\` 切换侧栏。侧栏显示可展开的目录和 Markdown 文件。编辑区工具栏可设置段落、文字样式、列表和对齐方式，`Ctrl+F` 查找，`Ctrl+Shift+I` 打开插入面板。面板支持方向键、Enter 和 Esc，窄窗口中其他格式命令可以从工具栏的更多菜单访问。

开发者可在进程环境中设置 `ZORT_TRACE=1`，通过 Windows 调试输出捕获文件打开到第一帧提交与文本编辑到帧提交的时间。`ZORT_TRACE_PRESENTS=1` 会额外记录每次正文帧提交，可用于检查工具栏悬停是否触发正文重绘。

按 `F6` 将键盘焦点移至工具栏，按 `Esc` 回到正文。需要和原自绘界面对照时，可使用 Ninja 构建。

```powershell
cmake -S . -B out/release -G Ninja -D ZORT_WINUI=OFF -D CMAKE_BUILD_TYPE=Release -D CMAKE_TRY_COMPILE_CONFIGURATION=Release
cmake --build out/release
```

## 原型范围

当前可视编辑支持 ATX 标题、常见行内样式、基本列表和任务勾选、引用、围栏代码及带首尾竖线的基本表格。本地图片插入后显示替代文字，保留 Markdown 图片地址。布局按逻辑行虚拟化，长行使用水平滚动。中文组字走 Win32 IMM32，后续验证微软拼音的实际候选、上屏和取消行为，并接入 TSF。

后续里程碑、原文保真规则和性能验收口径见 [技术方案](docs/technical-design.md)。

同机实测、渲染核心对照及原始数据见 [性能报告](docs/performance-benchmark.md)。

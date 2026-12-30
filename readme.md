# BookVoice

BookVoice 是一个 Windows 本地电子书阅读器（C++ / Win32 / Direct2D），用来读 PDF、EPUB、TXT、Markdown，并且能把书读给你听。界面是白色背景单窗口，阅读区自动重排文字，不依赖浏览器内核；朗读用 Windows 自带语音（SAPI），**在窗口最小化或别的程序在前台时，也能用全局热键开始、暂停、继续、停止朗读**。

![欢迎页](docs/media/welcome.png)

## 功能

- **四种格式**：PDF、EPUB、TXT、Markdown，拖文件到窗口或命令行直接打开。打开大 PDF 时先同步加载首屏（前 4 页；若上次读到后面，同时加载上次阅读页附近 4 页）立即显示，其余页面在后台分批解析并自动合并，滚动、目录、朗读与阅读位置保持连续。
- **浏览**：全文连续纵向滚动（滚到底自动接下一章，不再按章截断）、目录侧栏、章节切换、自定义滚动条、全屏；字号、正文字体、左右留白可调；会自动记住上次读到哪一页/哪一章，重新打开时精确回到上次位置。
- **图片显示**：Markdown 中的本地图片（`![说明](路径)`，相对 md 所在目录或绝对路径）、EPUB 内嵌的 `<img>` / `<svg><image>` 图片、PDF 中的嵌入图片都会按正文宽度居中显示；没有文字的扫描 PDF 页会整页渲染成图片显示；图片缺失或无法加载时显示占位框与替代文字。
- **朗读**：从当前段朗读，或双击正文任意段落从那里开始；正在朗读的句子在页面上用**黑色下划线**标出（字体自带下划线，不铺底色、不压字形）；在工具栏“语音”菜单里选语音（自动 / 康康-中文男声 / 慧慧-中文女声 / 瑶瑶-中文女声 / Zira-英文女声，具体取决于系统已安装的语音），在“语速”菜单里调语速。中文的康康、瑶瑶这类新版语音走 WinRT 语音合成，选谁就真的用谁的音色。
- **全局热键**（任何程序在前台都有效）：

  | 热键 | 作用 |
  | --- | --- |
  | `Ctrl + Alt + Z` | 开始朗读 → 暂停 → 继续（按一次切换一次） |
  | `Ctrl + Alt + S` | 停止朗读 |
  | 键盘 / 耳机媒体播放暂停键 | 开始朗读 → 暂停 → 继续（全局低级键盘钩子 + `WM_APPCOMMAND`） |

- **最近阅读**：欢迎页列出最近读过的 5 本书，点一下接着读；顶部工具栏的 **最近 ▾** 下拉按钮可随时打开最近读过的文件（最多 40 条，显示文件名与进度）；平时不带文件启动时会**自动打开上一次阅读的文件**并精确恢复到上次关闭时的滚动位置（首次使用或上次文件已不存在时显示欢迎页）。
- **墨水屏全刷**：接了大上（Dasung）Paperlike 系列墨水屏时，翻页（`PageDown` / `PageUp`，或滚轮滚满一屏）后会自动让屏幕完整清一次残影。全部在后台完成，界面上没有“全刷”按钮，也不需要启动 Dasung 自带的客户端。
- **单实例**：程序只运行一个窗口；再次双击 exe（或双击另一个电子书文件）会把文件转给已打开的窗口。

## 界面与阅读效果

Markdown（标题、粗斜体、引用、列表、代码块）：

![Markdown 阅读](docs/media/reading_md.png)

EPUB（目录带嵌套层级，正文按 XHTML 结构重排）：

![EPUB 阅读](docs/media/reading_epub.png)

PDF（pdfium 提取文字后按正文重新排版，嵌入图片按位置插入文中；没有文字的扫描页整页渲染为图片）：

![PDF 阅读](docs/media/reading_pdf.png)

正文中的图片（按正文列宽等比缩放、居中显示，PDF / EPUB / Markdown 均支持）：

![图片显示](docs/media/reading_images.png)

真实 PDF 书籍（《大模型基础+完整版》，290 页，约 1.9 秒打开，目录按书签生成）：

![真实 PDF 阅读](docs/media/reading_real_pdf.png)

朗读中：当前句子下方加黑色下划线（字体自带下划线），顶部按钮变为“Ⅱ 暂停”：

![朗读中](docs/media/tts_playing.png)

工具栏“字体”菜单切换为宋体（另有微软雅黑、等线、楷体）：

![宋体](docs/media/font_songti.png)

## 支持的格式

| 格式 | 扩展名 | 说明 |
| --- | --- | --- |
| 纯文本 | `.txt` | 自动识别 UTF-8 / UTF-16 / GB18030（GBK）；按“第X章”“序章”“楔子”等行自动分章，没有章节标题时整篇一章 |
| Markdown | `.md` `.markdown` | 标题、段落、加粗/斜体/行内代码、引用、有序/无序列表（含嵌套）、围栏代码块、分隔线、表格（转成等宽对齐文本）、本地图片 `![说明](路径)`；按一级标题分章，没有 H1 时按二级标题分章 |
| EPUB | `.epub` | 支持 EPUB 2（NCX）与 EPUB 3（nav）目录，含嵌套锚点；正文按 XHTML 结构排版（标题/段落/引用/列表/代码/粗斜体），内嵌 `<img>` 与 `<svg><image>` 图片直接显示 |
| PDF | `.pdf` | 基于 pdfium 提取文字，按字号/行距/缩进合并段落并识别标题，提取嵌入图片按页面纵向位置插入正文；有书签则按书签分章，没有则每页一章；没有文字的扫描页整页渲染成图片显示 |

## 使用

### 运行

- 双击 `dist\BookVoice.exe`（或 `release\BookVoice.exe`），默认自动打开上一次阅读的文件；点“打开”选其他文件，也可以把文件直接拖进窗口。
- 也可以在命令行带文件：`BookVoice.exe "D:\books\某本书.pdf"`，或 `BookVoice.exe --open "D:\books\某本书.pdf"`（命令行指定文件时优先打开该文件）。也可以把文件直接拖进 BookVoice 窗口打开。
- 最近阅读会显示在欢迎页；关闭时自动保存当前章节，再次打开同一本书恢复到原处。

### 鼠标与菜单

- **单击目录项**：跳到对应章节/段落。
- **双击正文段落**：从该段第一句开始朗读。
- **右键**：从这里开始朗读 / 暂停·继续 / 停止 / 复制本段文字 / 放大缩小字号。
- **Ctrl + 鼠标滚轮**：调整字号。
- 顶部工具栏（不显示文件名，书名见窗口标题栏）：左侧 目录、打开、最近 ▾、上一章、下一章；右侧 A−、A+、边距、字体、语音、语速、朗读·暂停·继续、停止、全屏、帮助。窗口较窄（小于约 920 逻辑像素宽）时“上一章/下一章”自动收起。
- 工具栏下拉菜单：
  - **最近**：列出最近打开过的文件（最多 40 条，点击即可切换）；
  - **边距**：很窄（16）/ 窄（40）/ 标准（72）/ 宽（112）/ 更宽（160）/ 超宽（240），调节正文左右留白宽度；
  - **字体**：微软雅黑 / 宋体 / 等线 / 楷体；
  - **语音**：列出系统可用语音，中文优先、男声优先（自动模式下默认中文男声）。传统 SAPI 语音（慧慧 Desktop、Zira）走 SAPI 朗读；Windows 10/11 的 OneCore 语音（康康、慧慧、瑶瑶等）改走 WinRT 语音合成 + waveOut 播放，音色会真正切换；还想要更多语音可在“Windows 设置 → 时间和语言 → 语音”里添加，重启本程序即可看到；
  - **语速**：很慢 / 慢 / 正常 / 快 / 很快 / 更快 / 飞快 / 极速，对应相对正常语速 **1.0 / 1.31 / 1.46 / 1.77 / 2.08 / 2.38 / 2.69 / 3.0 倍**。整体比旧版更快：最慢的“很慢”就是以前的正常速度，极速 3 倍（SAPI 语音换算成 `SetRate(0~10)`，新版 OneCore 语音直接用合成倍率）。
- **帮助**（同 F1 使用说明）和 **全屏** 为工具栏按钮；关闭窗口请用窗口右上角关闭按钮或 `Alt+F4`。

### 命令行参数

| 命令 | 作用 |
| --- | --- |
| `BookVoice.exe [文件]` | 打开指定文件（PDF / EPUB / TXT / MD）；不带文件时打开上一次阅读的文件 |
| `BookVoice.exe --open <文件>`（或 `-o <文件>`） | 同上，显式指定文件（路径含空格时请加引号） |
| `BookVoice.exe --register` | 把 BookVoice 注册为 PDF / EPUB / TXT / MD 的可选打开程序（写入当前用户注册表）后退出 |
| `BookVoice.exe --default-apps` | 注册并打开 Windows“默认应用”设置页，把 BookVoice 设为默认 |
| `BookVoice.exe --help` | 弹出命令行用法说明 |

### 设为默认打开程序（PDF / EPUB / TXT / MD）

1. 在命令行执行 `BookVoice.exe --default-apps`（或只注册用 `--register`）。
2. 程序会在当前用户下注册文件关联信息（`BookVoice.Document` ProgID、`Applications\BookVoice.exe`、`Capabilities`、`RegisteredApplications`，并为 `.pdf` `.epub` `.txt` `.md` `.markdown` 添加“打开方式”候选），然后自动打开 Windows 的 **设置 → 应用 → 默认应用**。
3. 在设置页里把 PDF、EPUB、TXT、MD 的默认程序选为 **BookVoice** 即可（Windows 10/11 出于安全限制不允许程序静默修改默认程序，需要用户在设置里确认一次；也可以右键文件 → 打开方式 → 选择 BookVoice 并勾选“始终使用”）。
4. 如果 BookVoice.exe 换了位置，再执行一次 `BookVoice.exe --default-apps` 即可更新关联路径。

### 窗口内快捷键

| 按键 | 作用 |
| --- | --- |
| `空格` | 开始 / 暂停 / 继续朗读 |
| `←` / `→` | 上一章 / 下一章 |
| `↑` / `↓` | 向上 / 向下滚动 64 像素 |
| `PgUp` / `PgDn` | 翻页（不触发全刷，保持阅读连贯） |
| `Home` / `End` | 文首 / 文末 |
| `Ctrl + Home` / `Ctrl + End` | 第一章 / 最后一章 |
| `Tab` | 显示 / 隐藏目录侧栏 |
| `Ctrl + O` | 打开文件 |
| `Ctrl + +` / `Ctrl + -` | 放大 / 缩小字号（步长 2） |
| `Ctrl + S` | 立即保存阅读进度 |
| `F11` / `Esc` | 切换全屏 / 退出全屏 |
| `F1` | 使用说明（关于） |

### 墨水屏显示优化（`inkMode`）

墨水屏只有很少的灰阶，彩色屏惯用的 ClearType 子像素抗锯齿在这里会变成灰噪与彩色描边，白底也容易被抖成脏点。`config.ini` 的 `[general] inkMode` 控制文本光栅化方式：

| 值 | 行为 | 适用 |
| --- | --- | --- |
| `0` | ClearType（子像素彩色抗锯齿） | 纯液晶屏，想要最锐的彩屏文字 |
| `1` | 灰度抗锯齿 + 中性渲染参数（默认） | 通用，墨水屏与高分彩屏都合适 |
| `2` | 灰度 + 强对比（gamma 0.5、增强对比 1.0） | 墨水屏阅读，字更黑、边缘灰更少 |

同时 `inkMode >= 1` 会把主题压成“纯黑白纸”：正文纯黑 `#000000`、背景纯白 `#FFFFFF`，弱化文字加深到 `#555555`，边框加深到 `#9E9E9E`，侧栏与代码块底色一律拉白 —— 浅灰在墨水屏上会被抖动成噪点。

### 墨水屏全刷（Dasung Paperlike）

大上 Paperlike 系列在 HDMI 的 DDC/CI 通道上有一条私有命令通道：VCP code `0x08`，数值的高字节是命令类型、低字节是参数，其中 `0x06` 是“清残影”：

| 值 | 含义 |
| --- | --- |
| `0x0601` | 软刷新 |
| `0x0602` | 强刷新 |
| `0x0603` | 软 + 强（最彻底，等同机身 `C` 按钮） |

BookVoice 直接对检测到的 Dasung 屏发送 `SetVCPFeature(hMonitor, 0x08, 0x0603)`，**不需要启动 Dasung 自带客户端**：

- **翻页不再刷屏**：`PgDn`/`PgUp` 只翻页，不再触发全刷；只有滚轮连续滚动累计满一屏时才在后台发一次 `0x0603`，所以正常阅读不会出现整屏黑闪。想连这一处也关掉，把 `config.ini` 里 `[general]` 的 `einkRefresh` 改成 `0`。
- 只对本机识别出的 Dasung 屏（EDID 厂商码 `DSC`）发送，不会误发给其它显示器；没接墨水屏时按钮只提示“未找到 Dasung 墨水屏”。
- 走 HDMI 的 DDC 线，中间不要经过会切断 DDC 的 KVM / 转接头。

## 配置文件

绿色软件：配置保存在 `BookVoice.exe` 同目录的 `config.ini`（字号、字体、左右留白 `marginX`、文本光栅化 `inkMode`、语音、语速、侧栏、窗口位置与大小、最近阅读列表、每本书的阅读位置、墨水屏翻页自动全刷 `einkRefresh`），整个程序目录拷走即可连同配置一起带走；设置环境变量 `BOOKVOICE_CONFIG_DIR` 可改用指定目录（测试用）。

- 设置环境变量 `BOOKVOICE_CONFIG_DIR=<目录>` 可改用别的配置目录（便携或自动化测试用）。
- 设置 `BOOKVOICE_NO_SINGLE_INSTANCE=1` 可绕过单实例限制（自动化测试启动独立实例用）。

如果 `Ctrl+Alt+Z` 已被别的程序占用（注册失败），窗口内的空格键仍然可用；媒体播放暂停键走独立低级键盘钩子，并兼容 `WM_APPCOMMAND` 路径。

## 自行编译

需要 Visual Studio 2026（含“使用 C++ 的桌面开发”工作负载）和 CMake（VS 自带即可）：

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config RelWithDebInfo
```

构建产物在 `build\RelWithDebInfo\BookVoice.exe`，同时会自动复制到 `dist\` 与 `release\`（连同 `pdfium.dll`）。

## 回归测试

在项目根目录执行：

```bat
test_reg.bat
```

依次完成：构建（RelWithDebInfo）→ 单元测试（127 项，覆盖 TXT 编码/分章、Markdown、EPUB（nav 与 NCX）、PDF 解析与分句、PDF 渐进加载与整本解析结果一致（章节/文本/目录/句数/图片字节）、图片解析与加载（MD 本地图片、EPUB 内嵌/SVG 图片、PDF 嵌入图片与扫描页整页渲染、PNG 编解码）、文件关联注册项生成、最近阅读 40 条上限、语音短名/语言/性别标签）→ 界面自动化测试（111 项，用自定义查询消息驱动真实窗口，覆盖启动、四种格式、滚动、全文连续跨章滚动、字号、左右留白、侧栏、朗读状态机与全局热键消息、语音/语速/字体命令、语音列表与选中项、工具栏上一章/下一章命令、工具栏最近菜单命令、位置记忆、重新打开精确恢复文件与滚动位置、自动打开上一次文件、最近阅读、单实例转发、命令行 `--open`、真实大 PDF（首屏打开耗时与后台加载完成）、四种格式的图片显示与位图缓存）。

可选参数：`test_reg.bat -nobuild` 跳过构建；`test_reg.bat -quick` 跳过真实大 PDF 用例。

## 发布

```powershell
powershell -ExecutionPolicy Bypass -File .\发布.ps1
```

构建 RelWithDebInfo，同步 `dist\BookVoice.exe` 和 `dist\pdfium.dll` 到 `D:\syn\tools\BookVoice\`。

## 目录结构

```text
BookVoice/
├─ src/                 源码
│  ├─ main.cpp          入口：DPI 感知、COM、命令行参数、单实例与文件转发
│  ├─ app.h/.cpp        主窗口：Direct2D 界面、输入、菜单、命令、TTS 状态机、全局热键
│  ├─ document.h/.cpp   文档模型（章/块/目录/句子）与 TXT 解析、Markdown 入口、图片块
│  ├─ md_parser.cpp     Markdown 解析
│  ├─ html_parser.cpp   HTML/XHTML 解析（EPUB 正文用）
│  ├─ epub_reader.cpp   EPUB 解析（容器、OPF、nav/NCX 目录、spine）
│  ├─ pdf_reader.cpp    PDF 解析（pdfium 提取文字、嵌入图片与扫描页渲染、书签目录、段落重排）
│  ├─ image_util.h/.cpp 图片工具（WIC 解码尺寸、BGRA→PNG 编码）
│  ├─ layout.h/.cpp     单章排版（IDWriteTextLayout、图片块尺寸、命中测试、高亮矩形）
│  ├─ tts.h/.cpp        SAPI 5 朗读封装
│  ├─ config.h/.cpp     config.ini 读写（设置、最近阅读、阅读位置）
│  ├─ file_assoc.h/.cpp 文件关联注册（ProgID、打开方式候选、Capabilities、默认应用设置页）
│  ├─ resource.h        资源 ID（应用图标、欢迎页 logo）
│  └─ util.h/.cpp       UTF-8/GB18030 解码、字符串、实体解码等工具
├─ resources/           图标资源：BookVoice.ico（多尺寸应用图标）、BookVoice.png、BookVoice.rc
├─ test/                单元测试与界面自动化测试
├─ samples/             各格式测试样本（含生成脚本 gen_samples.py）
├─ 3rd/                 第三方库（pdfium、miniz）
├─ docs/                设计文档与截图
├─ build/               构建目录（不入库）
├─ dist/ release/       运行程序目录（不入库，构建时生成）
├─ CMakeLists.txt
├─ test_reg.bat         回归测试入口
└─ 发布.ps1             构建并发布
```

## 第三方库

- **pdfium**（PDF 文字与书签提取）：`3rd/pdfium/`，许可见 `3rd/pdfium/LICENSE` 与 `3rd/pdfium/LICENSES/`。
- **miniz**（EPUB 的 zip 解压）：`3rd/miniz/`，MIT 许可。

更多实现细节见 [docs/设计文档.md](docs/设计文档.md)。
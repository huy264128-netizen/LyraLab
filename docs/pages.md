# Window、Page 与 Agent

## 所有权与寻址

`GlobalContext::windows` 持有 [WindowManager](../Desktop/src/context/windowManager.hpp)。管理器拥有顶层 [Window](../Desktop/src/window/window.hpp)，每个 Window 通过 Qt 标签容器直接管理自己的 [Page](../Desktop/src/page/page.hpp)。下图中的数字分别属于窗口和页面两个独立的 ID 空间。

```text
GlobalContext
└── windows
    └── Window 1 (MainWindow)
        ├── Page 2 (Chat)
        ├── Page 4 (Web)    holder = Agent A
        └── Page 6 (Word)   holder = Agent B
```

WindowManager 保存从 PageId 到 WindowId 的反向索引和非拥有的 Agent 持有者指针。查找页面时先定位当前所属窗口，再交给窗口自己的页面表。Agent 只保存 PageId。用户切换前台标签、移动标签或将页面移到其他窗口时，Agent 的操作目标保持不变。

## 启动页与混合标签

Desktop 启动时，[MainWindow](../Desktop/src/app/mainWindow.cpp) 默认打开一个[新标签页](../Desktop/src/app/startPage.cpp)。点击 + 或按 Ctrl+T 可再次打开。选择聊天、网页或 Office 类型后，新页面占用启动页原来的标签位置，并获得自己的 PageId。其他标签的顺序、内容和持有关系保持不变。关闭最后一个标签会关闭窗口。

四种布局的 **+** 右侧都有下拉箭头，移动端选页界面也提供同一菜单。从菜单选择类型会直接新建并切换到对应标签，保留当前页面。菜单与启动页共用可用类型列表。

启用 Browser 时，可以直接在启动页输入网址，按回车打开网页。Ctrl+L 聚焦启动页或网页的地址输入框。关闭 Browser 模块的构建仍可从启动页进入聊天和 Office。

工具栏随当前页面切换。启动页显示新标签页标题，网页显示导航和地址栏，聊天显示 **Sessions** 菜单和会话标题，Office 显示文件标题。

[Desktop](../Desktop/src/main.cpp) 在创建 `QApplication` 前设置 `QT_WIDGETS_RHI=1`，由 Qt 选择合成后端，避免首次加载 WebEngine 视图时重建原生窗口。使用 Qt WebEngine 的构建在创建主窗口前调用 `QWebEngineProfile::defaultProfile()` 启动引擎，包括仅 Office 使用 WebEngine 的构建。启动时只打开设置中指定的初始页，不预先加载网页或文档。

## 设置页

在主窗口的三横线菜单中选择 **Settings**，或按 `Ctrl+,` 打开[设置页](../Desktop/src/app/settingsPage.cpp)。当前窗口已有设置页时会切换到该标签。**General** 下的修改立即保存，**Providers** 下的 API 地址和密钥需要单独保存，ChatGPT 登录在授权完成后自动生效。

**Page layout** 用四张预览卡片显示[窗口布局](#四种窗口布局)。点击卡片会立即调整当前窗口，并与工具栏菜单同步。其他偏好由 [Preferences](../Desktop/src/window/preferences.cpp) 通过 `QSettings` 保存，所有窗口共用。

| 设置 | 默认值 | 存储键 | 作用 |
| --- | --- | --- | --- |
| On startup | New tab | `window/startupPage` | 下次启动打开新标签页（`start`）或空白聊天（`chat`）。+ 和 Ctrl+T 仍打开新标签页 |
| Tab previews | 开启 | `window/tabPreviews` | 控制水平和垂直标签的悬停预览。关闭后保留标题提示和移动选页器缩略图 |
| Send messages | Enter | `chat/ctrlEnterToSend` | 开启后改用 Ctrl+Enter 发送，Enter 换行。已打开的聊天同步更新 |

### Provider 设置

在 **Settings → Providers → OpenAI** 点击 **Continue with ChatGPT**。LyraLab 在当前窗口打开普通 Web 标签，沿用应用内浏览器的登录状态。完成授权后，登录标签自动关闭；如果该标签仍在前台，则返回原设置页。手动关闭登录标签可取消授权。未启用内置浏览器的构建会禁用登录入口，不会启动系统浏览器。

登录后可在同一位置查看账号、通过 **Allow plan access** 补充套餐授权，或点击 **Sign out** 退出 LyraLab 的账号连接。退出不会清除普通浏览器的站点 Cookie。凭证存储及刷新规则见 [ChatGPT OAuth](architecture.md#oauthsign-in-with-chatgpt)。

使用 API Key 时，在 **Settings → Providers** 选择 **OpenAI**（Responses API）或 **Gemini**。两种 API 各自保留一份配置。可以使用默认地址，也可以填写实现对应协议的 Base URL。远程服务使用 HTTPS，本机回环地址还可使用 HTTP。更改地址会清空表单里的密钥。**Use default** 恢复默认地址，**Revert** 恢复上次保存的整份配置。

**Save** 会将 API Key 存入系统密钥库，重启后自动读取。清空 API Key 后点击 **Save** 可删除已保存的密钥。读取失败时，解锁系统密钥库并点击 **Retry**。保存失败会保留当前输入以便重试。选择器会等待密钥库读取完成，密钥只用于保存时的服务地址。

[ProviderSettings](../Desktop/src/app/providerSettings.hpp) 在窗口间共享配置。`QSettings` 的 `providers/responses` 和 `providers/gemini` 分组只保存 `baseUrl` 和 `hasKey`，加载时清除旧的 `modelId`。打开设置或保存 API Key 不会请求模型列表。[聊天页](#选择聊天模型)负责选择模型。

### 环境变量配置 Provider

在启动 LyraLab 的进程环境中设置 `LYRALAB_PROVIDER`。完全退出已有实例后重新启动，避免单实例转发沿用旧环境。打开 **New chat → Model**，检查地址和模型，点击 **Select** 后才绑定当前会话。打开选择器不会发请求，未选择模型的聊天仍是 **Local only**。

| `LYRALAB_PROVIDER` | 地址与密钥 | `LYRALAB_MODEL` 留空时 |
| --- | --- | --- |
| `deepseek` | 固定使用 `https://api.deepseek.com` 和 `DEEPSEEK_API_KEY`，忽略通用地址和密钥 | `deepseek-flash` |
| `responses` | 同时提供 `LYRALAB_BASE_URL` 和 `LYRALAB_API_KEY`，使用 Responses API | 手动填写 ID 或点击 **Load models** |
| `gemini` | 同时提供 `LYRALAB_BASE_URL` 和 `LYRALAB_API_KEY`，使用 Gemini API | 手动填写 ID 或点击 **Load models** |

`LYRALAB_BASE_URL` 为含版本路径的服务根地址，例如 `https://api.openai.com/v1` 或 `https://generativelanguage.googleapis.com/v1beta`。使用与设置页相同的地址限制，不附带凭证、查询参数或片段。请只向信任的服务提供对应密钥。可选的 `LYRALAB_MODEL` 预填模型 ID，选择器中可以修改。

选择器优先显示当前会话的模型。没有已选模型时，显式指定的环境连接优先于 ChatGPT 账号和设置页连接。配置错误时 **Environment** 显示提示并停用加载与选择按钮，可手动切换到其他连接。未设置或留空 `LYRALAB_PROVIDER` 时沿用原选择逻辑，单独设置密钥不会启用环境连接。环境密钥只在进程内用于对应连接，不回填设置页，不写入系统密钥库、QSettings 或会话快照。

以 Bash 启动 DeepSeek 为例。如果密钥已通过环境注入，可省略前两行。

```bash
read -rsp 'DeepSeek API key> ' DEEPSEEK_API_KEY && echo
export DEEPSEEK_API_KEY
LYRALAB_PROVIDER=deepseek LYRALAB_MODEL=deepseek-flash ./build/bin/LyraLab
unset DEEPSEEK_API_KEY
```

DeepSeek 使用[官方 Responses API](https://api-docs.deepseek.com/guides/responses_api/) 的流式 `POST /responses`。Agent 每轮回传对话历史和按 `call_id` 配对的工具结果。见[离线与线上工具测试](build.md#deepseek-工具测试)。

## Office 标签页

启动页提供四种 Office 入口。主窗口通过 [makeOfficePage](../Desktop/src/office/officeWindow.cpp) 创建选中的编辑页。每个实例有自己的 PageId、文件选择和标题。同一种格式可以同时打开多个标签。

| 页面 | 工具类型名 | 文件 |
| --- | --- | --- |
| [WordPage](../Desktop/src/office/wordPage.hpp) | `word` | DOCX |
| [SpreadsheetPage](../Desktop/src/office/spreadsheetPage.hpp) | `spreadsheet` | XLSX |
| [PresentationPage](../Desktop/src/office/presentationPage.hpp) | `presentation` | PPTX |
| [PdfPage](../Desktop/src/office/pdfPage.hpp) | `pdf` | PDF |

四个类分别继承对应的 `TypedPage`，组合使用文件选择控件。页面校验文件可读性及扩展名，标题显示文件名，URI 隐藏。只持有 Office 页的 Agent 无法使用网页工具，也无法通过 `page_set_uri` 指定本机文件。

选择文件或新建后，[OfflineEditor](../Desktop/src/office/offlineEditor.cpp) 在当前标签内加载本地 ONLYOFFICE Web 编辑器。DOCX、XLSX、PPTX 采用安装目录的空白模板，普通 PDF 使用 Qt 生成的 A4 空白页。新建不会覆盖已有文件。缺少运行资源时页内提示原因，不启动外部编辑器。

工具栏的 **Save** 和编辑器保存命令通过[离线通信桥](onlyoffice-desktop-bridge.md)写回原文件。保存期间拒绝关页。由于编辑器异步上报状态，关闭已加载的文档时会确认是否放弃未保存内容，包括从 Agent 请求关闭和关闭整个窗口。当前没有崩溃恢复，关页前请先保存。运行资源路径见[构建文档](build.md#内嵌-onlyoffice)。

## 聊天输入栏

在启动页选择 **New chat** 即可创建一个空白 [ChatPage](../Desktop/src/chat/chatPage.cpp)。空白页不分配会话，首次输入有效草稿或添加文件时由全局上下文创建会话。新聊天的输入栏居中，首次发送后移到消息列表下方。

- 上方的多行输入框随内容增高，超过八行后可滚动。默认按 Enter 发送，Shift+Enter 换行。可在[设置页](#设置页)更改发送快捷键。没有文字和附件时禁用发送。
- 下方左侧的 + 可多选本地文件，点击文件标签移除。Tools 菜单可插入代码块或引用选中文字。最右侧的上箭头与发送快捷键共用 `ReflectedChatElements::onSend`。
- 未选模型时显示 **Local only**。文字和文件引用只保留在本地视图，之后选择模型也不会把这些消息发给模型。本地聊天使用简短会话 ID 作标题，避免页面列表暴露本地消息正文。
- 选择模型后，发送文字会通过 `SessionManager::send` 提交给主 Agent。界面显示工具调用、工具结果及回复。支持流式输出的模型会逐步显示正文。已提交的 Agent 历史会随下一次请求发给当前选择的模型。
- 当前仅在本地模式下允许添加附件。已有附件时切换到模型模式会保留草稿，移除附件后才能发送。

### 选择聊天模型

点击聊天输入栏右侧的 **Model** 或当前模型名称，打开[模型选择器](../Desktop/src/chat/modelPicker.cpp)。选择 Provider 后可手动输入 Model ID，也可点击 **Load models**。未启用环境连接且已授权套餐时，空白选择器默认选中 **ChatGPT**。该选项固定使用账号授权的 OpenAI 服务地址，和 **OpenAI Responses** 的自定义地址及 API Key 相互独立。加载列表时，客户端调用 `provider.get_models(provider, global)`，只请求模型列表。选择列表中的模型会保留服务提供的能力和上下文信息。

**Select** 只为当前会话绑定模型，**Clear** 清除选择。尚未创建会话的空白聊天会暂存选择，首次创建草稿或添加附件时再应用。已绑定会话通过 `SessionManager::selectModel` 更新主 Agent，同一会话的其他标签同步显示。运行中或等待恢复的 Agent 拒绝更改模型。会话保留选择时的 Provider 实例，修改连接配置后需重新选择模型才能使用新配置。清除模型后回到本地模式。

### 会话选单与 Processing 状态

**Sessions** 从 `GlobalContext::sessions` 读取全部前台会话。选中已有会话时，当前页面通过 `ChatPage::bindSession(id)` 切换展示内容，PageId 保持不变。点击 **New chat** 在当前页创建并选择新会话。多个页面可以同时查看同一会话，消息、草稿和所选文件随会话同步。移动或关闭页面不销毁会话，重新打开聊天标签后仍可从选单找回。

[SessionManager](../Desktop/src/context/sessionManager.hpp) 按 Session ID 管理会话。页面不持有 Session 或 Agent 的所有权，展示会话也不会授予 Agent 页面操作权。主 Agent 离开空闲状态或仍有工具执行时，`sessions.status(id)` 返回 `SessionStatus::Processing`。选单按钮和处理中的会话行显示旋转圆环，悬停按钮可查看数量。页面关闭后，状态仍跟随主 Agent 更新。窗口隐藏时暂停绘制。

本地消息不会触发 Processing。主 Agent 等待模型、普通工具或取消完成时可编辑新草稿，不能重复提交。进入 `Yielding` 后允许发送新输入唤醒 Agent。提交被拒绝时保留草稿，模型请求失败时在输入栏上方显示错误。

### 聊天 TODO

- [ ] 支持向模型发送附件，异步导入资源、检查模型能力并管理资源引用。
- [ ] 增加停止生成按钮、失败重试及工具执行超时与取消机制。
- [ ] 按模型上下文窗口控制输入预算，压缩长历史、截图及大型工具结果。
- [ ] 接入会话自动保存、重启恢复和模型解析。
- [ ] 完善前台 Agent 行为指令、敏感操作的用户确认和页面授权管理。
- [ ] 提供 Dreaming 模型选择、记录开关和后台整理入口。

## 四种窗口布局

在工具栏右侧的菜单切换当前窗口的布局，所有类型的标签共用这一布局。首次使用时，Android 无论屏幕大小都默认使用普通触屏布局（`Mobile`），桌面端默认使用水平布局（`Horizontal`）。普通新窗口沿用上次选择的布局，菜单标出当前选择。切换布局不影响其他已打开的窗口。

Qt 的 `QSettings` 使用 `window/layout` 键保存最后一次选择的 `WindowLayout` 数值。配置缺失或无效时回退到当前平台的默认布局。创建、激活或关闭窗口不会改写偏好。

| `WindowLayout` | 页面切换 | 导航区 |
| --- | --- | --- |
| `Horizontal` | 顶部横排标签，支持拖动排序、关闭和新建 | 标签下方 |
| `Vertical` | 左侧列表默认只显示图标和标题，选中或悬停时显示卡片底色和关闭按钮，支持拖动排序 | 右侧内容区顶部 |
| `Mobile` | 点底部页数按钮打开选页器 | 底部两行，地址栏在按钮上方 |
| `LargeMobile` | 点顶部页数按钮打开同一选页器，无常驻侧栏 | 顶部单行，页面占满宽度 |

水平标签、垂直标签和移动端选页卡片共用页面图标。网页优先显示浏览器取得的网站图标（favicon），没有图标或读取失败时显示默认地球图标。图标随页面移动和更新，不单独请求图标服务。新建菜单仍显示页面类型的默认图标。

选页器按窗口宽度调整列数。卡片展示标题、图标和上次离开时的缩略图。尚无截图或截图失败时，显示可见 URI 的主机名或页面图标。点击卡片返回对应页面，点击卡片上的 × 关闭该页。顶部 + 在支持新建的窗口中可用。右上角 × 或 Esc 返回当前页，Android 也支持返回键。

四种布局共享同一份标签顺序。桌面主窗口的横排和竖排标签支持以下鼠标操作。

- **排序**。按住左键移过系统拖动阈值后，蓝线显示插入位置。指针越过相邻标签的中点就能换位，靠近标签栏两端可自动滚动。松手才提交，当前页和地址栏草稿保持不变。按 Esc 取消。
- **拆窗**。把标签拖离原栏，在当前窗口的内容区松手。栏外有 16 个逻辑像素的容错区。新窗口沿用原窗口布局，直接接收原页面。窗口只有一个标签时不会再拆窗。
- **合并**。拖到另一个兼容窗口的横排或竖排标签栏，在蓝线处松手。目标窗口选中移入页。源窗口移走最后一页后关闭。页面实例、PageId 和 Agent 持有关系随标签保留。

在 Wayland 下，存在其他可接收的窗口时，指针拖出原窗口边界后由系统分发拖放。此时只有放到兼容标签栏才会移动页面，放到桌面或取消拖放都保留原页。要拆窗可直接在原窗口内容区松手。

手机和大屏移动布局中，长按选页卡片后拖动排序，短按选页，长按前滑动滚动列表。触屏操作竖排标签时也使用系统长按时长。拖到列表外松手或按 Esc 取消排序。移动端选页器保持打开。

开启 **Tab previews** 后，鼠标停在水平标签或垂直列表项上时，标签下方或列表右侧会弹出页面预览。预览显示标题、允许显示的主机名和移动选页器所用的同一张缩略图。没有截图时沿用标题提示。移开鼠标、切页或切换布局会收起预览。

四种布局在切到另一页或将当前页移到其他窗口前，都只为即将隐藏的可见页面截图一次。移动布局打开选页器时也会截图，随后选页不重复截图。鼠标悬停、后台页面更新和卡片重绘均不触发截图。每个 Page 在内存中保留一张最长边不超过 512 像素的图片，随页面转移或销毁，不写入磁盘。

默认实现通过 `QWidget::grab()` 获取页面内容。原生视图可覆盖 `Page::renderThumbnail`，在 GUI 线程交付图片。Windows 使用 WebView2 的 `CapturePreview`，Android 在系统 UI 线程绘制当前 URL 对应的可见 WebView。迟到的旧请求不能覆盖更新的截图。这些预览仅用于本地选页，不向 Agent 暴露新工具。

`Window::setWindowLayout(mode)` 保存布局偏好并调整控件位置和可见性。原有 `QTabWidget` 继续持有 Page 并维护顺序，水平标签栏同步这一顺序。侧栏和选页器复用按 PageId 关联的按钮。切换布局不会重建 Page、重新导航或改变 Agent 持有关系。移动布局下用 `showPagePicker(true)` 打开选页器，`activatePage(id)` 选中页面并退出选页器。主窗口的新建按钮和 Ctrl+T 共用 `newPageAction()`。

## 窗口管理重构记录

2026-12-21，独立的 `PageManager` 已并入 `WindowManager`。Qt 会随父窗口销毁子控件，因此由 Window 统一处理标签和页面的生命周期，避免页面登记与实际窗口脱节。跨窗口请求按 PageId 路由，调用方无需缓存窗口归属或标签下标。

| 原调用或操作 | 迁移方式 |
| --- | --- |
| `global.pages.registerPage(page)` | 用 `global.windows.addWindow(...)` 接管窗口。已有页面自动纳入索引，后续通过窗口的 `addPage` 或 `createPage` 添加 |
| `global.pages.find(id)` | 通用查询用 `global.windows.findPage(id)`，Agent 执行操作前用 `global.windows.findHeldPage(id, agent)` |
| `global.pages.acquire`、`release`、`revoke`、`releaseAll`、`typesFor` | 改用 `global.windows` 上的同名方法 |
| 跨窗口转移标签 | 调用 `global.windows.movePage(id, targetWindowId)`。先关闭再创建会分配新 ID，并结束原页面的 CDP 请求 |

窗口直接析构时，须在反射成员销毁前断开标签容器及页面到窗口的信号连接。否则 Qt 随后销毁子控件时，`destroyed` 回调可能访问已经释放的页面表。

`window_lifecycle` 验证启动页、工具栏和关窗清理，`agent_state` 验证持有关系与直接销毁，`browser_navigation` 和 `browser_cdp` 验证页面转移、目标窗口拒绝转移以及旧 CDP 句柄继续可用。Windows 和 Android 尚未实机验证。

## 窗口与页面操作

所有操作都在 GUI 线程执行。用 `addWindow` 交出独立顶层窗口的所有权。管理器会索引其已有标签，并跟踪窗口中新建和关闭的页面。创建和显示是两个独立操作。

```cpp
using namespace lyra::desktop;
auto &windows = global.windows;
const auto source = windows.addWindow(
    std::make_unique<MainWindow>(global));
windows.activateWindow(source);
const auto id = windows.createPage(source, PageType::Web);
const auto target = windows.addWindow(
    std::make_unique<MainWindow>(global));
if (id && windows.movePage(id, target))
  windows.activatePage(id);
```

| WindowManager 操作 | 行为 |
| --- | --- |
| `createWindow()` | 创建空的通用 Window。用该窗口的 `addPage(std::unique_ptr<Page>)` 加入页面 |
| `windowIds()` | 按窗口 ID 升序列出尚未关闭的窗口 |
| `addWindow`、`findWindow` | 接管窗口并返回 WindowId，按 ID 取得借用指针 |
| `activateWindow`、`closeWindow` | 显示并激活窗口，或请求关闭窗口和其中的页面 |
| `createPage(windowId, type)` | 委托目标窗口的 `makePage` 工厂。MainWindow 可在同一窗口创建 Start、Settings、Chat、四种 Office 页以及启用的 Web 页。通用 Window 默认没有类型工厂 |
| `windowOf`、`findPage` | 通过 PageId 查询所属窗口或页面。失效 ID 返回空指针 |
| `activatePage` | 在所属窗口选中标签并激活窗口 |
| `movePage` | 先检查目标是否接受该页，再转移同一个 QWidget 并更新索引。持有关系和已有 CDP 句柄保留 |
| `movePageAt(id, target, index)` | 跨窗时按目标窗口从 0 开始的下标插入，负数或越界时追加。同窗调用与 `movePage` 一样只激活页面 |
| `closePage` | 委托窗口移除标签、清理索引和持有关系，通知页面结束未完成操作，再由 Qt 延迟销毁控件 |

创建失败返回 0。窗口拒绝的页面类型不会从源窗口移除。移走或关闭最后一个页面会关闭源窗口。关闭后查询立即失效，无须等待 Qt 处理延迟删除事件。Session 结束时只释放 Agent 持有的操作权，用户窗口和页面继续存在。

用户关闭标签和管理器发起的关闭都进入 `Window::closePage`，通过 `ReflectedWindowElements` 分发。窗口子类可以覆盖 `makePage`、`acceptsPage` 和 `pageAttached`。转移时会断开页面到旧窗口的信号连接，并在目标窗口重新绑定。Window 提供通用地址栏，浏览器模块负责网页导航和 CDP。

## 页面类型与实例身份

`lyra::desktop::Page` 是带有 Qt 元对象的抽象 QWidget。具体视图继承 `TypedPage<Type>`，在编译期绑定 `PageType`。当前内置枚举为 `Start`、`Settings`、`Chat`、`Web`、`Word`、`Spreadsheet`、`Presentation` 和 `Pdf`。

已知具体类型时直接使用 `ChatPage::type`。通用容器可用 `qobject_cast<lyra::desktop::Page *>(widget)` 取得基类指针，调用 `pageType()` 读取相同的类型。现有 `browser::Page` 继承 `TypedPage<PageType::Web>`，Linux 与 Windows 共用该类型。

`pageId()` 返回运行期的 `PageId`。所有类型共用从 1 开始的递增整数序列，构造时在 GUI 线程分配。两个网页的类型相同，ID 各自独立。移动标签、跨窗口移动和网页导航都保留 ID。销毁页面后，本次运行不复用该 ID。

## 页面标题与 URI

页面类型由 `TypedPage<Type>` 固定，URI 模式在构造时确定。用户只能编辑允许修改的 URI。提交地址不会切换页面类型、创建新页面或改变 Agent 的持有关系。

`pageTitle()` 返回页面的显示标题。页面通过 Qt 的 `setWindowTitle()` 更新标题，窗口自动同步对应标签。标题为空时优先使用可见 URI 的主机名，最后回退到“New tab”。`pageUri()` 返回当前 `QUrl`，`pageUriMode()` 返回以下模式。

| PageUriMode | 地址栏行为 | 用户提交 |
| --- | --- | --- |
| `Editable` | 显示并允许编辑，例如 Web 页 | 由页面校验并处理 |
| `ReadOnly` | 显示并允许复制 | 拒绝 |
| `Hidden` | 清空并隐藏 URI，在同一位置显示页面标题，默认模式 | 拒绝 |

只读 URI 和页面标题前显示当前页面的类型图标，与可编辑地址栏使用相同的圆角和高度，底色和文字颜色采用主题的次要色。可编辑地址栏不预留图标空间，清空按钮只在可编辑时启用。

窗口通过 `requestPageUri(value)` 提交用户输入。只有可编辑页面接受有效的 `QUrl`，具体页面可覆盖 `applyPageUri()` 校验并执行操作。浏览器地址栏将裸域名补全为 HTTPS，Web 页只接受不带用户信息的 HTTP(S) 地址。页面自身可用受保护的 `updatePageUri()` 回写重定向或历史导航结果，值变化时发出 `pageUriChanged()`，不会再次发起导航。后台页更新不会覆盖前台地址栏。

## 持有关系

每个 Agent 用 `std::vector<PageId> usingPages` 记录自己持有的页面，通过 `heldPageIds()` 只读访问。一个 Agent 可以持有多个页面，一个页面最多有一个 Agent 持有。窗口管理器同步维护两侧记录。持有期间即使 Agent 在等待模型或工具，页面仍处于占用状态。

| 操作 | 约束和结果 |
| --- | --- |
| `acquire(id, agent)` | 空闲时建立双向记录，同一 Agent 重复请求幂等。其他 Agent 或另一 GlobalContext 中的 Agent 会被拒绝 |
| `holder(id)` | 返回当前持有者，空闲或未知页面返回空指针 |
| `findHeldPage(id, agent)` | 仅在该 Agent 当前持有目标页面时返回页面指针 |
| `release(id, agent)` | 仅持有者可以释放 |
| `revoke(id)` | 强制解除持有关系 |
| `releaseAll(agent)` | Session 销毁 Agent 前逐一调用 |

窗口管理 API 也供用户使用。实现 Agent 工具时，先用 `context.global().windows.findHeldPage(id, context.agent)` 验证当前操作权，再检查具体页面类型。异步任务实际执行前应重新解析 ID。

## 每轮推理的页面类型掩码

`PageTypeMask` 使用 `QFlags<PageType>`。每个 `PageType` 占独立一位，`Chat` 为 `0b01`，`Web` 为 `0b10`。新增类型时选择未使用的单个位值。WindowManager 在持有关系改变时维护每个 Agent 的实时掩码和各类型的持有数量。获取页面时设置对应位，最后一个同类页面释放或关闭时才清除该位。重复获取和跨窗移动保留计数。每次 `startModelRound()` 只通过 `windows.typesFor(agent)` 复制一次已算好的掩码。

`agent.pageTypeMask()` 在推理和工具批次期间返回该轮固定的掩码，空闲时返回实时值。两种状态下 `is_show()` 都只做常数时间的位检查，无须遍历页面。Session 快照不保存页面持有关系或掩码。

```cpp
using namespace lyra::desktop;
bool showWeb(const Agent &agent) {
  return agent.hasPageType(PageType::Web);
}
bool showChatAndWeb(const Agent &agent) {
  return agent.pageTypeMask().testFlags(PageType::Chat | PageType::Web);
}
```

持有权在当前轮次内也可能改变。后续接入动作队列时还需处理用户收回操作权后的排队动作。

## 页面管理工具

[页面管理工具](../Desktop/src/tool/pageTools.hpp) 由 `lyra::pageTools()` 生成并合入前台 `chatTools()`。后台 `dreamTools()` 不包含这组工具。

**前台 Agent 从首轮起即可列出和锁定页面**。调用 `get_page_infos({})` 获取所有窗口的页面信息，然后用 `get_page({"page_id":2})` 锁定目标页。已知 ID 时可直接锁定。锁定不切换标签，成功时返回 `holder: "self"`。同一 Agent 重复锁定仍成功，其他 Agent 持有的页面、登录授权页和已经关闭的页面均无法锁定。

Agent 每轮按持有的页面类型决定可用工具，锁定网页后从下一轮开始可使用网页工具。操作时再次核对实时持有关系。持有关系可跨轮次和请求保留，使用 `page_release` 主动释放。失去最后一页后，页面管理工具中仅保留下面两项新入口。原有七项工具仍需至少持有一页。

| 工具 | JSON 参数示例 | 行为 |
| --- | --- | --- |
| `get_page_infos` | `{}` | 获取全部页面信息，返回 `pages` 数组，不改变持有状态 |
| `get_page` | `{"page_id":2}` | 直接锁定并返回该页信息，允许后续操作 |
| `page_list` | `{}` | 按窗口 ID 和标签顺序列出当前 GlobalContext 中的全部页面，返回 `pages` 数组 |
| `page_info` | `{"page_id":2}` | 查看单页信息，无须持有目标页 |
| `page_create` | `{"type":"web","window_id":1}` | 在指定窗口创建并持有新页。`window_id` 可省略 |
| `page_acquire` | `{"page_id":2}` | 获取空闲页，重复获取自己持有的页面仍成功 |
| `page_release` | `{"page_id":2}` | 释放自己持有的页面，保留标签 |
| `page_close` | `{"page_id":2}` | 关闭自己持有的页面，自动清除持有关系 |
| `page_set_uri` | `{"page_id":2,"uri":"https://example.org/"}` | 仅对自己持有的可编辑页面调用 `requestPageUri()`，成功表示页面已接受请求，网页加载可能尚未完成 |

页面信息包含 `page_id`、`window_id`、`title`、`type`、`uri_mode` 和 `holder`。持有状态为 `self`、`free` 或 `other`。模式为 `editable` 或 `read_only` 时返回 `uri`，模式为 `hidden` 时省略该字段。创建、获取和修改 URI 成功后均返回页面信息。

创建时支持 `web`、`chat`、`word`、`spreadsheet`、`presentation` 和 `pdf`，实际能否创建取决于窗口工厂。指定窗口不支持该类型时直接返回错误。省略窗口时按 ID 顺序尝试已有窗口，均不支持时通过 `GlobalContext::makePageWindow` 打开一个带初始页的新窗口。Desktop 创建带指定初始页的 MainWindow。`page_list` 和 `page_info` 将设置页标为 `settings`，启动页标为 `start`。用户从启动页选择页面后，原启动页的 ID 失效。

## 浏览器操作

启动页或网页地址栏可输入 HTTP(S) 地址、裸域名或 `? 关键词`。只有显式以问号开头的搜索才提交给 DuckDuckGo。网页工具继续只接受 HTTP(S) 导航。地址栏从本机历史和收藏中补全，不请求在线联想词。

在网页导航栏打开 **Browser menu**。找不到某项时请检查当前后端是否提供对应能力。

| 操作 | 使用方法 |
| --- | --- |
| 查找、缩放 | Ctrl+F、F3、Shift+F3，Ctrl++、Ctrl+-、Ctrl+0。普通网页按主机保存 50% 至 300% 的缩放值。Linux 查找显示匹配序号和数量 |
| 历史和收藏 | Ctrl+H 查看历史，Ctrl+D 添加收藏。两个列表均支持筛选、打开与删除。收藏导入导出使用 UTF-8 文本，每行一个 HTTP(S) 地址 |
| 标签 | 复制、固定、取消固定、关闭其他未固定网页。固定标签移动到首位，关闭按钮和 Ctrl+W 需要先取消固定。Ctrl+Shift+T 可在原窗口重新打开最近关闭的普通网页 |
| 保存与恢复 | **Save web tabs** 保存当前窗口的普通网页地址、固定标志和选中页，Linux 同时记录滚动位置。重启后在网页菜单选择 **Restore saved tabs** 追加打开。**Forget saved tabs** 删除记录。不会重放 POST、恢复未提交的表单或自动登录 |
| 隔离与数据清理 | Windows、Linux 的 **New isolated tab** 使用独立浏览器配置，由该页打开的子页沿用同一配置。清除数据会影响共享配置的其他标签。Linux 清除 Cookie、缓存、访问链接记录及支持重置的权限，WebView2 使用配置的浏览数据清理接口，Qt WebView 仅清除 Cookie |
| 媒体、打印与调试 | 桌面端提供静音、网页全屏、打印、页面源码和开发者工具。Linux 可直接保存 PDF。WebView2 打印和音频操作取决于本机运行时版本 |
| 用户接管 | **Take control of page** 暂停该页的网页工具动作并取消队列，**Resume page tools** 允许新动作。**Cancel page actions** 仅取消本次队列。已发给页面的操作不能回滚，页面管理和持有关系独立处理 |

历史最多保存 500 个地址。历史和保存的标签去掉查询与片段，手动收藏保留完整地址。重新打开的最近 25 个地址仅保留在原窗口内存中。授权页和隔离页不写入这些列表。保存操作使用 QSettings，网页路径本身仍可能包含个人信息。

桌面端使用原生新窗口请求保留 POST、空窗后续导航和 opener 关系。只接收用户触发的新窗口。Linux 支持后台标签，下载时选择保存路径，可查看进度、取消或在完成后确认打开。站点权限、文件选择、脚本对话框交由用户处理。网页请求关闭时 Linux 调用 Chromium 的 RequestClose，Windows 和 Qt WebView 使用主文档的关闭事件探测，后两者对跨源子框架的覆盖有限。渲染异常后可通过刷新重试。

## 网页工具

启用 Browser 时，前台 `chatTools()` 在 Windows 和 Linux 使用 [`lyra::webTools()`](../Desktop/src/tool/webTools.hpp)，在 Android 使用 [`lyra::webViewTools()`](#android-webview-工具)。未启用的工厂返回空向量。所有网页工具共享 `agent.hasPageType(PageType::Web)` 可见性条件。持有任意数量的 Web 页都只暴露一组工具。关闭 Browser 构建选项后该组为空。Linux 使用前需按[构建文档](build.md#desktop-浏览器模块)配置本机 CDP 端口，Windows 直接使用 WebView2。

每个调用都需要正整数 `page_id`。下表只列 Windows 和 Linux 的 CDP 工具及额外参数。工具在 GUI 线程上通过 `findHeldPage` 取得目标网页，绑定该页的 `cdpChannel()` 并调用反射后的 `CdpTools`。用户切换标签或跨窗移动不改变目标。工具不能指定外部调试端点或任意 CDP 命令。

| 工具 | 额外参数与用途 |
| --- | --- |
| `web_navigate`、`web_reload`、`web_stop_loading` | 导航传 `url`，仅支持 HTTP(S)。刷新可传布尔值 `ignore_cache` |
| `web_get_navigation_history`、`web_navigate_to_history_entry` | 读取历史，再用 `entry_id` 跳转 |
| `web_get_layout_metrics`、`web_screenshot` | 读取布局和视口尺寸，或截取 PNG 图片 |
| `web_get_document`、`web_get_accessibility_tree` | 读取文档根节点或完整无障碍树 |
| `web_query_selector`、`web_query_selector_all` | 用 `node_id` 和 CSS `selector` 查找一个或多个节点 |
| `web_get_outer_html`、`web_get_box_model`、`web_focus`、`web_scroll_into_view` | 用 `node_id` 读取 HTML、获取盒模型、聚焦或滚动至可见区域 |
| `web_move_mouse`、`web_click`、`web_scroll` | `x`、`y` 为视口内 CSS 像素坐标，滚轮另传 `delta_x` 和 `delta_y` |
| `web_insert_text`、`web_press_key` | 向当前焦点插入 `text`，或按下并释放 `key`（如 `Enter`） |
| `web_state` | 返回 URL、标题、加载状态、错误、文档代次 `document`、暂停状态、自动化配置以及最近 64 项事件。传 `after` 只读较新的序号。弹窗事件携带新 `page_id`，不会自动转移持有关系 |
| `web_wait` | `condition` 支持 `ready`、`stable`、`url`、`present`、`absent`、`visible`、`hidden`、`enabled`、`text`。按条件提供 `url`、`selector` 和 `text`。默认 5000 ms，`timeout_ms` 最多 30000。stable 检查已加载且标记和高度连续 400 ms 未变 |
| `web_snapshot` | 返回最多 150 个可见交互目标、编号、CSS 路径、名称和矩形。可传 `selector` 限定范围。同一授权、文档和范围下 `changes:true` 返回变化项和已移除的编号。编号按快照顺序分配 |
| `web_extract` | `action` 为 `read`、`links` 或 `table`，`selector` 可选。最多 16000 个文本代码单元、100 条链接或 100 行 × 30 列 |
| `web_element` | `selector` 加 `action`。支持 `click`、`submit`、`fill`、`select`、`check`。填写和下拉选项使用 `text`，勾选用布尔 `checked`。传快照的 `document` 可拒绝过期操作。拒绝密码框，允许用空字符串清空 |
| `web_pointer` | 传 `x`、`y` 与 `action`，支持 `click`、`double_click`、`down`、`up`、`move`、`drag`、`tap`、`long_press`、`swipe`。拖动和滑动另传 `end_x`、`end_y`。鼠标可选 `button` 为 left、right、middle |
| `web_keyboard` | `key` 可用 Enter、Backspace、Ctrl+a、Shift+Tab 等。`action` 可为 press、down、up。按住时间 `duration_ms` 为 0 至 5000。分开发送按下和释放时须配对 |
| `web_capture` | 默认整页。可改传 `selector`、文档 CSS 像素矩形 `x,y,width,height` 或 `annotate:true` 标注视口。裁剪区域每边最多 16384，总面积最多 3200 万 CSS 像素 |
| `web_upload` | 指定文件输入框的 `node_id` 和已导入资源的 `resource_id`。用户在本机确认选定文件和目标后才发出操作，拒绝直接传文件系统路径 |

固定脚本工具支持用 `iframe >>> #field` 或 `#host >>> button` 进入同源框架或开放的 Shadow DOM。脚本返回属于不可信网页内容。DOM 点击与真实用户手势有区别。需要浏览器级输入时可以使用坐标操作。导航响应只表示命令已被接受，应核实预期网址和目标再执行依赖动作。

工具通过普通异步回调完成。成功时返回 CDP 的 JSON 结果对象，截图则以共享资源库中的 PNG 附件返回。例如调用 `web_get_document({"page_id":2})`，再用结果中的 `root.nodeId` 作为 `web_query_selector` 的 `node_id`。导航后重新读取文档。相互依赖的操作应等上一步完成后再发起。

每次持有对应独立的授权。工具在排队命令发出前和交付结果前复查授权。释放、撤销、关闭或 Session 销毁都会令原授权失效，重新获取同一页也不能恢复旧请求。已经发给浏览器的操作可能已生效，失效授权的迟到响应仅返回错误。

### Android WebView 工具

[`tools::webview`](../Desktop/src/tool/android/webViewTools.hpp) 独立注册，工具名以 `webview_` 开头。每次调用须传入自己持有的正整数 `page_id`。工具在该页执行固定操作，无须开启调试服务。

| 工具 | 额外参数与用途 |
| --- | --- |
| `webview_state` | 读取 `url`、`title`、`loading`、`ready`、`can_go_back` 和 `can_go_forward` |
| `webview_navigate` | 传入 HTTP(S) 地址 `url`。返回 `accepted` 只表示已提交导航 |
| `webview_back`、`webview_forward`、`webview_reload`、`webview_stop` | 后退、前进、刷新、停止加载 |
| `webview_read` | 可选 CSS `selector`，读取首个匹配元素或页面正文。最多 16000 个 UTF-16 代码单元，返回 `truncated` |
| `webview_query` | 传入 CSS `selector`，返回总数和前 50 项的标签、ID、文本、标签说明、链接和视口矩形 |
| `webview_click` | 对首个匹配 `selector` 的元素调用 DOM 点击，依赖用户手势的操作可能无效 |
| `webview_fill` | 用 `text` 替换首个匹配 `selector` 的普通文本输入框或多行文本框，派发 input 和 change。允许清空，拒绝密码框和只读框 |
| `webview_scroll` | 传入 CSS 像素增量 `delta_x` 和 `delta_y`，返回视口滚动位置 |
| `webview_snapshot`、`webview_extract`、`webview_element` | 与桌面版的完整快照、正文/链接/表格及元素操作共用固定脚本。没有增量快照与 document 参数 |
| `webview_wait` | 加载完成后等待 `stable` 或某个 `selector` 满足 present、absent、visible、hidden、enabled，最长 10 秒 |
| `webview_screenshot` | 仅 Android 注册。只截取当前可见的目标 WebView，切换、遮蔽或多视图无法区分时拒绝，最长边 2048 像素 |

导航后先查询 `webview_state`，等 `ready` 为真再读取或操作。例子为 `webview_query({"page_id":2,"selector":"input"})`，再调用 `webview_fill({"page_id":2,"selector":"#name","text":"小明"})`。动态页面仍需确认目标元素已经出现。

同一页的脚本按提交顺序执行，执行前和返回时复查原授权。加载新文档、关页或正在执行的脚本超时（10 秒）会结束该页待处理的脚本请求。已派发的点击可能已引起导航，重试前先核对页面状态。工具只接受固定参数，不提供任意脚本、CDP 节点、完整无障碍树、真实触摸或后台截图。网页脚本与工具脚本共享页面环境，返回内容应视为不可信网页数据。不同标签可能共享 Cookie。

## Controller 与调度规划

每种 Page 可通过 Controller 提供观察、动作和事件接口。Qt 控件保持原生类型，视图通过反射后的 Elements 分发交互，业务操作通过 MaoTL 代理调用。工具以普通函数适配这些操作，插件可在业务入口挂钩。

| 页面 | 操作领域 |
| --- | --- |
| ChatPage | 消息、历史、附件和生成控制 |
| WebPage | 导航、DOM、输入、无障碍树和截图 |
| WordPage、SpreadsheetPage、PresentationPage、PdfPage | 文档、选区、编辑和保存 |

桌面端 [WebController](../Desktop/src/browser/cdp/controller.hpp) 为每个网页维护独立动作队列，复用原生导航和现有 CdpTools、CdpChannel。网页状态读取不占队列，普通动作在所有子命令完成后交给下一项。取消通过序号使旧回调失效。Linux 使用 Qt WebEngine 和 WebSocket，Windows 使用 WebView2 和 COM。CDP 留在网页实现内部。

Page 是并发调度边界。不同 Page 可以独立执行，同一 Page 上相互干扰的动作串行执行。例如一次填写包含定位、聚焦和输入，其他输入动作不能插入其中。各条 CDP 命令仍按请求 ID 匹配响应。事件分发独立于动作排队，以便动作等待导航或文档变化。

## 后续工作

1. 在模型上下文中加入持有页面摘要。
2. 为 ChatPage 接入历史恢复和用户接管界面，区分聊天页展示的 Session 与操作该页的 Agent。
3. 扩展插件页面注册，完善平台原生能力差异的设备验收。

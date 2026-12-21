# 项目架构

LyraLab 是基于 Qt 6、C++26 和 MaoTL 的桌面 Agent 实验项目。桌面界面与后台能力通过两个独立进程组织，共用协议库。

## 模块职责

| 模块 | CMake 目标 | 职责 |
| --- | --- | --- |
| `General` | `General` | 静态库，提供通用编译期信息、消息编码与协议处理 |
| `Desktop` | `Desktop` | Qt Widgets 桌面应用，管理窗口和页面 |
| `Desktop/src/page` | `Page` | Desktop 内部静态库，定义主视图基类、编译期类型和运行期实例 ID |
| `Desktop/src/window` | `Window` | Desktop 内部静态库，负责标签和页面生命周期 |
| `Desktop/src/browser` | `Browser` | Desktop 内部对象库，提供可复用的多标签浏览器窗口 |
| `Helper` | `Helper` | Qt Core 控制台应用，通过标准流接收请求并返回响应 |
| `tests` | `stdio_test`、`reflection_test` | 独立测试程序 |

```mermaid
flowchart TD
    Desktop --> General
    Helper --> General
    Desktop --> Widgets[Qt6::Widgets]
    Desktop --> Window
    Window --> Page
    Window --> MaoTL
    Page --> Widgets
    Browser --> Window
    Desktop --> Browser
    Browser --> Widgets
    Browser --> MaoTL
    General --> Core[Qt6::Core]
    General --> MaoTL[MaoTL::MaoTL]
    Desktop <-->|stdio / MaoTL RPC| Helper
```

Desktop 的构建依赖 Helper，保证两个可执行文件同时生成。General 公开链接 Qt Core 与 MaoTL，使用它的目标也继承相应的依赖与编译选项。

## 窗口与页面

`GlobalContext::windows` 是反射后的 WindowManager，管理顶层窗口和 PageId 到 WindowId 的索引。Window 拥有标签页，页面创建、选择和关闭都经由 WindowElements 反射代理。管理器按 ID 将请求交给所属窗口。跨窗移动保留原页面及其 Agent 持有关系。前台 Agent 可通过[页面管理工具](pages.md#页面管理工具) `get_page_infos` 列页、`get_page` 锁定页面。没有兼容窗口时，Desktop 通过 `GlobalContext::makePageWindow` 提供新窗口及其初始页。

## 浏览器窗口

Desktop 默认在 MainWindow 中混排网页、聊天和 Office 标签。主窗口和独立的 `browser::BrowserWindow` 复用 `BrowserNavigation`，后者仍支持传入初始 URL 列表。启用 Browser 时，前台 Agent 可以通过 `page_create` 创建网页，通过[网页工具](pages.md#网页工具)操作持有的页面。Windows/Linux 使用 CDP，Android 使用独立的 [WebView 工具集](pages.md#android-webview-工具)。所有操作在 Desktop 内完成。

地址栏和标签页操作通过 `ReflectedBrowserElements` 分发。输入裸域名时默认使用 HTTPS，仅接受 HTTP(S) 地址。每个标签通过继承 `TypedPage<PageType::Web>` 的 `browser::Page` 适配器维护 URL、标题、加载和历史状态。Linux 使用 `QWebEngineView`，Windows 使用 WebView2，数据目录位于应用本地数据目录的 `browser/webview2/`。Windows 后端在首次导航时异步初始化，回调通过 `QPointer` 检查标签是否仍在。

Android 构建启用 Browser 后，每个 [WebViewPage](../Desktop/src/browser/android/webViewPage.cpp) 通过窗口容器持有一个 QWebView。工具通过 `ReflectedWebViewElements::execute` 分发页面操作。Android 不编译下方的 CDP 接口。

[浏览器菜单](../Desktop/src/browser/navigationMenu.cpp) 通过反射后的 BrowserElements 分发操作。各后端通过 Page 的能力查询决定可用项。桌面网页工具由每个标签的 WebController 串行调度，在出队、发命令和交付结果时检查原授权。直接使用 CdpTools 的底层调用仍可并发，接口调用方自己处理依赖。详见[网页工具](pages.md#网页工具)。

### CDP 公共接口

[`CdpTools`](../Desktop/src/browser/cdp/tools.hpp) 是 MaoTL 反射别名。调用 `BrowserWindow::currentCdp()` 获取当前标签的可复制句柄。切换标签后原句柄仍指向原页面。关闭标签会立即结束未完成请求，旧句柄不会改为操作其他页面。

| 实现 | 公共方法 |
| --- | --- |
| [页面](../Desktop/src/browser/cdp/page.cpp) | `navigate`、`reload`、`stopLoading`、`getNavigationHistory`、`navigateToHistoryEntry`、`getLayoutMetrics`、`captureScreenshot` |
| [DOM 与无障碍树](../Desktop/src/browser/cdp/dom.cpp) | `getDocument`、`querySelector`、`querySelectorAll`、`getOuterHTML`、`getBoxModel`、`focus`、`scrollIntoView`、`getAccessibilityTree` |
| [输入](../Desktop/src/browser/cdp/input.cpp) | `moveMouse`、`click`、`scroll`、`insertText`、`pressKey`、`keyboard`、`gesture` |
| [固定页面动作](../Desktop/src/browser/cdp/actions.cpp) | `inspectPage`、`capture`、`setFiles` |

在 GUI 线程调用。字符串入参用 UTF-8，回调类型为 `void(CdpResult)`。成功时返回 CDP 的 `result` 对象，失败时返回 UTF-8 错误信息。参数错误、已关闭标签或后端不可用时可能同步回调。示例查询主文档中的链接。

```cpp
using namespace lyra::desktop::browser;
auto cdp = window.currentCdp();
cdp.getDocument([cdp](CdpResult doc) mutable {
  if (!doc) {
    qWarning() << doc.error();
    return;
  }
  const int root = doc->value("root").toObject().value("nodeId").toInt();
  cdp.querySelectorAll(root, "a[href]", [](CdpResult links) {
    if (links)
      qDebug() << links->value("nodeIds");
    else
      qWarning() << links.error();
  });
});
```

`navigate` 成功表示导航请求已提交。页面切换后需重新获取 DOM 节点 ID。`captureScreenshot` 的 `data` 为 Base64 编码的 PNG。鼠标坐标以视口左上角为原点，单位为 CSS 像素。`click` 和 `pressKey` 依次发送按下与释放，只向调用方回调一次。

[`CdpChannel`](../Desktop/src/browser/cdp/channel.cpp) 按标签管理初始化队列、请求 ID 和超时。每条协议命令从提交起限时 10 秒，迟到或重复的响应会被丢弃。[Windows](../Desktop/src/browser/win/cdp.cpp) 通过 WebView2 原生 [CallDevToolsProtocolMethod](https://learn.microsoft.com/en-us/microsoft-edge/webview2/reference/win32/icorewebview2#calldevtoolsprotocolmethod) 调用。[Linux](../Desktop/src/browser/linux/cdp.cpp) 使用 [QWebEnginePage::devToolsId](https://doc.qt.io/qt-6/qwebenginepage.html#devToolsId) 连接当前页面的本机 WebSocket，启用方式见[构建文档](build.md#desktop-浏览器模块)。

## 源码布局

```text
LyraLab/
├── cmake/
│   ├── Packaging.cmake
│   └── toolchains/
│       └── android.cmake
├── General/
│   ├── include/
│   │   ├── GenericDefines.hpp
│   │   └── LyraLab/
│   │       └── protocol.hpp
│   ├── src/
│   └── CMakeLists.txt
├── Desktop/
│   ├── android/
│   │   └── AndroidManifest.xml
│   ├── src/
│   │   ├── main.cpp
│   │   ├── context/
│   │   ├── window/
│   │   ├── page/
│   │   ├── browser/
│   │   │   ├── cdp/
│   │   │   ├── linux/
│   │   │   └── win/
│   │   ├── app/
│   │   │   ├── mainWindow.hpp
│   │   │   └── mainWindow.cpp
│   │   └── helper/
│   │       ├── helperLocator.hpp
│   │       ├── win/
│   │       │   └── helperLocator.cpp
│   │       ├── linux/
│   │       │   └── helperLocator.cpp
│   │       └── android/
│   │           └── helperLocator.cpp
│   └── CMakeLists.txt
├── Helper/
│   ├── src/
│   │   ├── main.cpp
│   │   └── io/
│   │       ├── stdio.hpp
│   │       ├── win/
│   │       │   └── stdioPlatform.cpp
│   │       ├── linux/
│   │       │   └── stdioPlatform.cpp
│   │       └── android/
│   │           └── stdioPlatform.cpp
│   └── CMakeLists.txt
├── tests/
├── docs/
├── CMakeLists.txt
└── AGENTS.md
```

各模块的实现文件和私有头文件存放于自身的 `src/`。`Helper/src/` 和 `Desktop/src/` 按功能拆分子目录，并将平台专属实现置于 `win/`、`linux/`、`android/` 中。General 的公开业务接口放在 `include/LyraLab/` 并使用 `lyra` 命名空间。通用编译期环境信息由 `include/GenericDefines.hpp` 提供，使用 `platform` 命名空间。

## 当前运行流程

### 桌面端重复启动

Windows 和 Linux 的 [Desktop 入口](../Desktop/src/main.cpp) 在初始化 WebEngine 和 GlobalContext 之前通过 [LaunchServer](../Desktop/src/app/launchServer.cpp) 检测已有实例。监听名由固定的应用标识和用户主目录的摘要组成，与可执行文件位置、版本和工作目录无关。Android 沿用 Activity 的启动流程。

首次启动时，Desktop 建立本地监听，创建 GlobalContext，由 WindowManager 接管并显示 MainWindow。打开窗口时不启动 Helper，也不发送 ping。Linux 使用抽象 Unix 域套接字，进程异常退出后无需清理文件。Windows 使用限制当前用户访问的命名管道。启动检测不使用额外的锁，Windows 上两个进程同时首次启动时仍可能各自建立监听。

每次重复启动建立一个 QLocalSocket 连接。连接本身表示一次激活请求，不传递参数。主窗口就绪后，主实例逐个处理积压和后续请求，恢复并请求激活初始窗口。若该窗口已关闭，则选择仍然打开的最小窗口 ID。每次处理后返回一个字节，`1` 表示已请求激活，`0` 表示没有可激活的窗口。后续进程等待确认最多 10 秒，失败或超时以非零状态退出。窗口是否获得焦点由桌面系统决定。

### Helper RPC

调用方使用 `AsyncRpcProcess` 时，通信流程如下。

1. Desktop 通过平台实现 `lyra::desktop::helperExecutablePath()` 定位 Helper：Linux 下为同目录的 `LyraLabHelper`，Windows 下为 `LyraLabHelper.exe`，Android 下优先使用 `nativeLibraryDir` 中的 `libLyraLabHelper.so`（若存在）以符合 Android 10+ W^X 可执行限制。
2. 调用方将 RPC 请求交给 MaoTL Sender。Linux 下使用自行创建的匿名管道、非阻塞 `writev` 和 `read` 传输请求及响应，由 QSocketNotifier 驱动 I/O，QProcess 管理 Helper 生命周期。Windows 和 Android 继续通过 QProcess 的 I/O 接口读写。
3. Helper 通过 `lyra::helper` 平台 I/O 接口读取并填充 MaoTL Reader，取出完整 Packet 并调用 RPC 分发。已准备好的响应由 Sender 排列后批量写入标准输出（Linux 与 Android 使用 `writev`）。
4. 异步客户端关联响应 ID，完成对应 QFuture。单个请求默认在 3 秒后超时。
5. 客户端退出时关闭 Helper 的输入通道，等待其退出，必要时终止进程。

当前 Helper 支持普通权限启动与按需提权启动，仅实现 `ping`。插件与模型功能尚未接入。

### 提权启动机制

调用方可以通过 `lyra::desktop::helperLaunchSpec(bool elevated)` 构造启动参数，并经 `AsyncRpcProcess::reconfigure()` 切换并重启 Helper 子进程，继续复用原有的 stdio MaoTL 二进制 RPC：

- **Linux**：若当前已是 `root`（`geteuid() == 0`）则直接启动 `LyraLabHelper`；否则通过 `pkexec <LyraLabHelper>` 弹出 Polkit 授权框，保留继承的 `stdin`/`stdout` 管道。
- **Windows**：若当前进程已提权（`TokenElevation`）则直接启动；否则以 `LyraLabHelper.exe --elevate` 启动本地桥接进程，由其创建一对唯一命名管道并通过 `ShellExecuteExW("runas")` 拉起提权后的 `LyraLabHelper.exe --pipe-in ... --pipe-out ...`，在 `stdin`/`stdout` 与命名管道之间透明转发字节流。
- **Android**：暂留空占位（返回未实现提示），后续按 Android 权限模型单独处理。

更多实现细节见[构建与工具链](build.md)、[标准流协议](protocol.md)、[跨平台开发](platform.md)和[开发约定](development.md)。


## Agent 模型流式接口（设计）

运行时上下文遵循单一引用链 `ToolContext -> Agent -> session -> GlobalContext`。`Desktop/src/context/globalContext.hpp` 定义跨会话共享服务容器 `lyra::GlobalContext`（持有 `desktop::ResourceManager`、`QNetworkAccessManager`、`desktop::AuthenticationManager`、`desktop::WindowManager`、`desktop::SessionManager` 和唯一的 `desktop::DreamJob`）。`Desktop/src/session/session.hpp` 中的 `lyra::session` 在构造时绑定 `GlobalContext &`、分配非空持久化 `QUuid`（可通过 `sessionId()` 读取，恢复时可显式传入）、持有会话级状态 `lyra::SessionContext`（含 UTF-8 `workingDirectory`、`projectId` 及 `injectMemory`、`recordRuns` 开关）并创建唯一的 Main Agent，可通过构造参数传入其工具集合，默认使用空工具集合。通过 `mainAgent()` 访问主 Agent，通过 `createAgent(std::vector<tool>)` 创建子 Agent。`agents()` 按创建顺序返回全部 Agent，其中首个始终为 Main Agent。Session 负责所有 Agent 的生命周期并保持自身地址稳定。为保持可前置声明，`session` 内部保存 `ReflectedSession` 并将业务方法转发至其 MaoTL 代理。每个 Agent 在构造时永久绑定所属 `session &`（通过 `owningSession()` 访问），并独立持有非空持久化 `agentId()`（`QUuid`）、工具集合、`History`、`ContextBuilder` 和可选 `ModelSpec`；`setModel()` 切换模型时保留原有历史，模型所引用的 Provider 由外部管理。新增 Agent 不会使已有 Agent 的地址失效。`Agent`、`History` 和 `ContextBuilder` 是对应实现类的 MaoTL 反射别名，业务接口通过方法代理分发。Agent 的只读历史访问使用 `historyView()`。

```mermaid
flowchart TD
    GlobalContext --> DreamJob
    DreamJob --> MemoryStore
    DreamJob --> RecordQueue
    GlobalContext --> SessionManager
    SessionManager --> Session
    Session --> SessionContext
    Session --> AgentA[Main Agent]
    Session --> AgentB[Sub Agent]
    AgentA --> HistoryA[History A]
    AgentA --> ContextBuilderA[ContextBuilder A]
    AgentB --> HistoryB[History B]
    AgentB --> ContextBuilderB[ContextBuilder B]
```

`GlobalContext::sessions` 统一拥有前台聊天会话。使用 `global.sessions.createSession()` 创建会话，或将 `SessionStore::resume()` 返回的对象移交给 `global.sessions.addSession(std::move(restored))`。管理器拒绝空指针、其他上下文的会话及重复 ID。通过 `global.sessions.runtime(id)` 借用原会话。会话和窗口各自独立，关闭最后一个视图也不会取消 Agent 的任务。上下文退出时，SessionManager 先于 WindowManager 析构，以便各 Session 释放页面持有关系。聊天草稿、本地消息和文件引用保存在内存中，不写入 Agent 快照。选中模型后，`SessionManager::send` 将文字提交给主 Agent。多个视图共享会话临时流式正文，收到历史更新时改用 Agent 已提交的消息。

`agent/history.hpp` 中的 `History` 以 `RestoredInput` 保存有序消息，并保证同一历史中每条消息的 `messageId` 非空且唯一：通过 `append()` 追加持久化消息时，若 `messageId` 为空或与既有消息重复则自动分配新的 `QUuid`（复用同一消息对象再次输入时会生成独立的出现记录）；通过 `appendMessage()` 和 `appendOutput()` 分别追加 `LLMMessage` 和 `LLMOutput` 并保留其原有 `messageId`。三个方法分别提供独立的 hook 入口。构造时可传入已恢复的 `RestoredInput`（校验消息 ID 非空且无重复）。`storedInput()` 提供持久化所需的数据；`toLLMInput(resources)` 利用共享资源库构造模型输入。History 不负责文件读写或资源引用计数。

History 用 UUID 集合检查重复消息，并缓存不含本地资源的消息转换结果。`LLMMessage::items` 使用隐式共享的 `QList<LLMInputItem>`，修改某次请求时才分离对应消息的内容。含本地资源的消息每轮重新解析，切换资源库或删除附件后仍能发现失效引用。

`agent/contextBuilder.hpp` 定义只读借用视图 `ContextSource`（携带 `currentSession`、`sessionId`、`agentId`、当前 `AgentRound`、`History`、`ResourceManager` 与 `PinnedMemoryContext`）及 `ContextBuilder = maotl::reflectable<ContextBuilderImpl, "ContextBuilder">`。每次启动模型轮次时，Agent 通过 `ContextBuilder::buildContext(source, options, tools)` 组装当次 `LLMRequest`，并在续接轮次（`roundId > 1`）将首轮的强制工具选择（`requiredTool` 或 `ToolChoice::Required`）恢复为 `ToolChoice::Auto`。若本次运行的 `PinnedMemoryContext` 非空，`ContextBuilder` 会将 `<memory_context>` 参考数据块作为一条临时的 `Role::Developer` 消息插入到现有 `System`/`Developer` 指令之后、用户对话之前，绝不修改持久化的 `History`。通过替换或拦截 `buildContext`，扩展逻辑可按会话与 Agent 身份动态注入请求级上下文。

### 长期记忆存储（MemoryStore）

`global.dream` 内部管理跨会话共享的 `MemoryStore`，支持内存和文件两种模式。通过 `global.dream.memory()` 或 `ToolContext::memory()` 获取只读 `MemoryView`。写操作统一经 Dream 的异步入口提交。前台 Agent 通过 `chatTools()` 检索、读取、追加笔记或遗忘可见记忆。每次 Run 开始时固定自动注入的快照、待整理笔记与屏蔽集合，后续模型轮次复用这份上下文。详见 [记忆层级与数据流](dreaming.md#数据流)、[作用域与注入](dreaming.md#前台如何使用记忆)和[持久化与恢复](dreaming.md#持久化与恢复)。

### Dreaming 批量整理

每个 GlobalContext 固定拥有一个执行器 `global.dream`，所有会话共享它。宿主调用一次 `global.startDreaming(model)` 启用后台整理。前台和其他生产者通过 [Dream 的并发入口](dreaming.md#跨线程提交记忆) 提交经历、笔记、遗忘和回滚请求。专用工作线程串行处理写入、后台 Agent、草稿、发布和队列确认。实际 Provider 与网络对象仍由全局上下文所在的线程调用。回滚会触发旧批次取消和队列重放。一条成功入队的 Run 或一条新笔记即可唤醒常驻 `DreamJob`。后台 Agent 在独立 `DreamWorkspace` 中分批整理 Wiki，全部页面成功后发布新快照和消费进度，再确认队列。当前桌面示例尚未启动该服务。

接入示例、批次生命周期、失败重试、隐私边界和 TODO 见 [Dreaming 与跨会话记忆](dreaming.md)。工具参数见 [Dream 工具](development.md#dream-工具)。

### Agent 推理状态机

`agent/agentState.hpp` 定义 `AgentState` 和 `AgentEvent`，两者均使用 `std::variant`。`Agent::dispatch(AgentEvent)` 是统一的事件入口，支持 MaoTL hook。Agent 拥有原生 Qt `AgentNotifications` 对象作为线程上下文，通过它发送 `stateChanged`、`historyChanged`、`asyncTasksChanged`、正文与推理增量及运行结束信号。Provider 和 Tool 的返回事件均投递至 Agent 所属线程后再处理，事件分发过程中产生的重入事件暂存至当前事件处理完成。业务调用可以通过 `notifications()` 获取信号对象，并在调用 `submit()` 前建立 Qt 连接。

```cpp
auto &agent = currentSession.mainAgent();
agent.setModel(model);
agent.submit(AgentInput{{Role::User, {{std::string("Hello")}}}, {}});
```

每个 Agent 在构造时绑定所属 `session &`（并由此访问 `GlobalContext` 与 `ResourceManager`）。每次新运行分配 `runId`，同一运行内每次调用模型分配 `roundId`，并由 `ContextBuilder::buildContext()` 构造当轮 `LLMRequest`。Agent 持有本次运行的生成参数。模型支持流式输出时调用 `generate_stream()`，连接信号后启动，否则通过 `QFutureWatcher` 等待 `generate()`。用户与模型、工具之间的所有返回事件按当前状态和相应 ID 过滤，迟到的模型事件和前台工具结果不会进入新的轮次。

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> WaitingModel: 用户输入
    WaitingModel --> WaitingTools: 模型工具批次
    WaitingTools --> Yielding: wait 或 yield 等待异步任务
    Yielding --> WaitingTools: 等待完成，前台仍有待办
    Yielding --> WaitingModel: 后台结果或用户输入，批次完成
    WaitingTools --> WaitingModel: 批次完成
    WaitingModel --> Idle: 模型结束或失败
    WaitingModel --> Cancelling: 取消
    WaitingTools --> Cancelling: 取消
    Yielding --> Cancelling: 取消
    Cancelling --> Idle: 当前运行的工具全部结束
```

| 状态 | 事件与行为 |
| --- | --- |
| `Idle` | 接受新 User 消息，追加 History 并启动模型；已有后台任务可以继续运行 |
| `WaitingModel` | 校验轮次，转发模型增量；最终输出成功后按原始顺序追加 Assistant 消息，决定结束或处理工具批次 |
| `WaitingTools` | 等待普通工具的一个或多个结果；异步工具立即提供任务确认 |
| `Yielding` | 通过 wait 等待指定异步任务，或通过 yield 等待任意异步任务；也接受新的用户消息和同批次的普通工具结果 |
| `Cancelling` | 停止模型请求，补齐当前工具协议结果，等待当前运行中已启动的工具回调结束 |

#### 工具批次与异步任务

普通工具使用统一的 `ToolFunction` 回调签名，可以同步完成或使用 Qt 异步 I/O 等方式稍后回传结果。Agent 在 `WaitingTools` 等待这些结果。工具设计者通过 `lyra::async<&implementation>` 模板包装同一个普通工具，即可将实际执行与 Agent 推理分离。Agent 登记 handle 后，包装器将真实工具调用排入所属 Qt 线程的事件队列，在后续事件循环中经由反射接口启动执行。这样 Agent 可以立即进入下一轮推理，同时工具仍能在所属线程访问 Session 及 Qt 对象。耗时的同步计算仍应交给线程池，避免阻塞 Qt 事件循环。

每轮开始时，Agent 从 GlobalContext 的 WindowManager 获取持有页面的[类型掩码](pages.md#每轮推理的页面类型掩码)，供该轮所有可见性判断共用。Agent 通过反射代理 `tool.is_show(agent)` 筛选工具。ContextBuilder 完成后，Agent 记录实际请求中的工具名称。本轮分发只接受该集合中的名称，隐藏或未知的调用返回错误结果，保留原调用 ID 和顺序。下一轮重新筛选。Session 快照仍记录完整注册目录，恢复时从提供的工具目录取得可见性函数。见[工具可见性](development.md#工具可见性)。

**Feature  ·  工具遮蔽与生成偏好**

工具遮蔽用于节省模型上下文。`toolChoice` 和 `requiredTool` 是发给 Provider 的生成偏好。设置 `ToolChoice::None` 后，如果模型仍请求本轮已列出的工具，Agent 允许执行。实际资源权限仍由工具检查。

只有 `FinishReason::ToolCall` 且调用完整时才能启动工具。遇到其他终止原因或超出限制时，Agent 为已有的合法调用补齐对应的错误结果。`GenerationOptions::maxToolRounds` 默认每次 Run 最多 64 批，包括 `wait` 和 `yield`，设为 0 可禁止执行。一个批次中的多个调用只计一轮。

Agent 创建完整的 `ToolBatch`（创建时即分配稳定的批次 `messageId`）后启动本轮各工具，使用 `ToolResultEmitter` 将完成事件返回状态机。未知工具产生关联原始调用 ID 的错误结果。所有普通工具和控制工具结果齐备后，Agent 按 ToolCall 原始顺序以该批次 `messageId` 构造一条 `Role::Tool` 消息写入 History（保证等待期间多次保存快照与最终提交历史对应同一条消息 ID），再通过 `ContextBuilder` 重建下一轮请求。若工具返回的本地资源没有导入共享资源库，转换失败会被记录为该调用的错误结果，其他调用仍然正常提交。

异步工具在调度时登记唯一任务 ID 作为 handle，即刻向原始 ToolCall 回传 `{"status":"started","task_id":"task-…","tool":"…"}`。真实 `ToolResult` 由 `AsyncToolTask` 暂存，完成时按到达顺序加入待消费队列。后台任务可跨模型轮次及已正常结束的用户运行存在；它们的内存状态属于单个 Agent。后台任务完成时校验任务 ID、原始轮次和原始调用 ID。`asyncTasks()` 可用于观察尚未消费的任务，`activeToolCount()` 包含排队或执行中的普通及异步工具。Session 快照支持保存主 Agent 的待消费结果及中断状态。

#### Wait、Yield 与用户输入

`wait` 和 `yield` 为保留名称的 Agent 内置控制工具。有可见的异步工具或未消费任务时参与模型的工具定义。调用 `wait({"id":"task-…"})` 等待并消费指定 handle 的结果，目标仍在执行时进入 `Yielding`，已完成时立即返回。其他任务完成不会解除等待，已消费或未知的 handle 返回 `unknown_task` 错误，参数无效返回 `invalid_arguments` 错误。`yield` 只接受空 JSON 对象，参数无效时返回 `invalid_arguments`，不等待也不消费结果。调用 `yield({})` 尝试消费最早完成的异步任务，有任务正在运行且还没有结果时进入 `Yielding`，没有待消费或正在运行的任务时立即返回 `no_pending_tasks`。每个任务结果只消费一次。同一批次的控制工具按调用顺序尝试消费结果。成功消费时，控制工具对应 ToolResult 的首个文本项保存完成状态、任务 ID、原始工具名称及原始调用 ID，其余项保存工具正文与附件。原始异步 ToolCall 已经有任务确认结果，实际完成内容由 wait 或 yield 的 ToolCall ID 关联。

`submit()` 在 `Idle` 和 `Yielding` 接受用户消息。在 `Yielding` 中获得新用户输入时，待处理的 wait 和 yield 返回 `{"status":"user_input"}`，后台任务继续运行并可供后续 wait 或 yield 消费。若同一批次还有前台工具未完成，Agent 回到 `WaitingTools` 并暂存用户消息。批次结果提交之后，追加新 User 消息，再以当前运行的模型和生成参数启动下一轮推理。该顺序保证现有 Provider 在新用户消息前能够找到全部 ToolCall 的对应结果。

#### 终止与生命周期

模型正常结束时，Agent 回到 `Idle` 并发送 `finished` 信号。模型失败会发送 `failed` 并保留历史中已经提交的消息。取消当前运行时，Agent 取消或脱离模型请求，将尚未完成且已经记录的工具调用补充为错误结果，丢弃本次运行未消费的后台结果，进入 `Cancelling` 等待该运行中仍在执行的工具回调。之前正常结束的运行所启动的后台任务继续属于 Agent。现有 Tool 接口尚无物理取消令牌及独立执行超时，Session 和 Provider 必须按各自异步接口的生命周期要求保持有效，Session 在实际工具仍在访问它时需要继续存活。

### Session 文件快照与恢复

`session/sessionStore.hpp` 提供 `lyra::SessionStore` 反射类型，构造时绑定 `GlobalContext &`，使用版本化 JSON（当前写入 `version: 2`）保存 `session_id` 及主 Agent 的 `AgentSnapshot`（含 `agent_id` 与每条历史消息的 `message_id`）。加载 v2 快照时严格校验三层 UUID 存在、格式合法且历史消息 ID 无重复；加载旧版 `version: 1` 快照时无需改写原文件，按规范化文件路径与原始字节内容通过 UUID v5 确定性派生 `sessionId`、`agentId` 及各条消息的 `messageId`，保证升级保存前后重复打开所得标识一致。保存时校验目标 `session` 属于同一个 `GlobalContext`；Session 恢复时保留原 `sessionId` 和主 Agent 的 `agentId`，子 Agent 由后续运行按需建立。

- 会话保存 `working_directory`、`project_id`、`inject_memory` 和 `record_runs`。缺少字段的旧文件使用空目录、空项目标识和默认开启的两个开关。未完成的 Run 通过 `run_settings` 另存启动时的作用域、开关、已执行工具批次数及上限。恢复后可收紧上限，不能增加原有预算。
- `history` 保存顺序完整的 `RestoredInput`，包含现有 Reasoning、ToolCall 和 ToolResult 数据。
- `model` 保存 `provider_id` 和 `model_id`；实际 Provider 对象与模型能力由应用提供的 `ModelResolver` 重新解析。需给 Provider 的配置设置稳定的 `providerId`，或者在手工构造的 `ModelSpec` 中设置该值。API Key 和运行时指针不写入快照。
- `tools` 保存主 Agent 使用的工具名称、顺序及是否使用 `async` 包装，加载时通过工具目录重新获得实际函数实现。兼容旧版快照的 `execution_mode` 字段。
- `ready_tasks` 保存未消费的已完成后台结果，保持完成顺序；仍在执行的后台任务变为可消费的 `interrupted` 错误结果，保留原始任务和调用 ID，并附加在已完成结果之后。恢复过程不会重启工具。
- `resume_pending` 表示保存时主 Agent 尚有未完成的推理运行。活跃工具批次在快照副本中补齐未完成 ToolCall 的中断结果，并保留已经接受的用户唤醒消息。保存操作不修改正在运行的 Agent。

```cpp
lyra::SessionStore store(global);
store.save(path, currentSession);

auto restored = store.resume(path, toolCatalog, resolveModel);
auto &main = restored->mainAgent();
if (main.resumePending())
  main.resume(GenerationOptions{});
```

`resolveModel` 的类型为 `std::function<std::optional<ModelSpec>(const SavedModel &)>`，应用根据保存的 Provider ID 和 Model ID 返回当前可用的 `ModelSpec`。缺失的工具、模型或资源会导致恢复失败。恢复后的主 Agent 初始状态为 `Idle`；可通过 `submit()` 开始新的用户轮次，或者在 `resumePending()` 为真时通过 `resume()` 使用已有 History 继续模型推理。续接使用调用方提供的生成参数，不追加重复的 User 消息。

每个 Session 文件通过 `QLockFile` 协调访问，并由 `QSaveFile` 原子提交。文件持有 History 和待消费结果中每次资源 UUID 引用对应的计数，覆盖保存时先增加新引用再提交文件，提交成功后释放已移除的引用。恢复的 Session 拥有一份独立的资源引用，直至 Session 销毁；删除快照时使用 `SessionStore::remove()` 释放文件自身的引用。资源元数据与快照为独立文件，异常进程终止可能留下额外引用，保留资源数据供后续处理。

`Desktop/src/agent/agentTypes.hpp` 是统一的类型入口，各类型按职责拆分至 `agent/types/` 下的 `persistentId.hpp`、`providerContext.hpp`、`requestTypes.hpp`、`outputTypes.hpp`、`toolTypes.hpp`、`reasoningTypes.hpp`、`restoredMessage.hpp`、`displayMessage.hpp`、`errorTypes.hpp`、`modelTypes.hpp`、`streamTypes.hpp` 和 `providerTypes.hpp`。

三种调用均接收 `LLMRequest`，其中包含消息历史、生成参数和工具定义。`LLMInputItem` 支持文本、`RefusalContent`、本地资源（`ResourceInput`，含可选 `ImageDetail` 与已上传文件缓存）、远端已上传文件（`UploadedFile`）、外部 URL 资源（`RemoteResource`）、`ReasoningContent`、`ToolCall`（含可选不透明 `ProviderContext`）和多模态 `ToolResult`（`content` 支持文本与附件并可携带工具名 `name`）。消息项、消息与工具定义均支持可选请求级 `CacheControl` 提示（不持久化）。

生成参数支持可选推理强度（`reasoningEffort`）、推理 Token 预算（`reasoningBudgetTokens`）、推理摘要级别、输出 Token 上限、工具选择、并行工具调用开关（`parallelToolCalls`）、结构化响应格式（含 `name`/`description`/`strict`）、停止序列（`stopSequences`）、缓存路由键（`promptCacheKey`）及单次请求超时覆盖（`timeout`）。`ToolDefinition` 支持 `strict` 开关。指定 `requiredTool` 时要求调用该名称的工具，Provider 应验证工具存在及请求参数是否与模型能力兼容。JSON Schema 与工具参数使用 UTF-8 JSON。

`LLMOutput` 包含正文、推理内容列表、工具调用、可选 Token 用量以及结束原因。`items` 保存正文、拒绝内容、推理项和工具调用的生成顺序，用于转换为持久化 Assistant 消息。消息历史使用 `ToolCall` 和 `ToolResult` 保存工具调用与执行结果，通过调用 ID 关联。非流式请求失败时以携带 `LLMError` 的 `LLMException` 完成 future；错误包含类别、消息及可选 HTTP 状态码与 Provider 错误码。

### Tool 执行接口

`tool/tool_define.hpp` 定义异步工具函数签名。第一个参数 `ToolCall` 是模型产生的单次工具调用，包含调用 ID、工具名称、JSON 参数和可选的 Provider 状态。第二个参数为结果回调，第三个参数为 `tool/toolContext.hpp` 定义的单次调用上下文 `ToolContext &`。

```cpp
using ToolOutputCallback = std::function<void(desktop::ToolResult)>;
using ToolFunction = void(desktop::ToolCall, ToolOutputCallback, ToolContext &);
```

`ToolContext` 携带调用方 `agent`（`desktop::Agent &`）、`round`（`AgentRound`）、触发该工具调用的 Assistant `messageId`（`QUuid`）以及异步工具对应的可选 `taskId`，并提供 `agentId()`、`currentSession()`、`sessionId()`、`sessionContext()`、`global()` 与 `resources()` 访问器沿引用链向上取得所属层级状态。由于 `tool_define.hpp` 只需前置声明 `struct ToolContext`，无需在工具定义头文件中引入完整的 `Agent` 或 `session` 定义。

输入和回调使用值传递，工具可以立即完成，也可以将两者移动至异步任务中稍后完成。工具通过回调提交 `ToolResult`，其内容支持文本与附件。`tool::execute_tool()` 负责关联原始调用 ID 和工具名称，每次执行只接受第一个完成结果。缺少工具实现或产生结果前的同步异常时，通过 `isError` 回传失败。工具的异步任务应自行捕获执行异常并通过结果回调报告。

`tool/toolResultEmitter.hpp` 中的 `ToolResultEmitter` 将回调转换为 Qt 原生 `finished(ToolResult)` 信号。接收方先连接信号，再提交工具调用：

```cpp
QObject::connect(&emitter, &lyra::ToolResultEmitter::finished, receiver,
                 onToolFinished);
lyra::ToolContext context{currentAgent};
registeredTool.execute_tool(call, emitter.callback(), context);
```

回调可以在工作线程执行，Emitter 会将结果投递到自身所属 Qt 线程；Emitter 销毁后的回调将安全丢弃。Agent 为每次工具调用创建独立的 Emitter，连接发起者自己的 `AgentNotifications`，捕获 Agent 实例和原始轮次作为结果路由上下文。普通完成事件通过 `AgentRound` 与 `ToolResult.callId` 校验，异步完成事件还通过 `taskId` 校验。调用方负责保证异步工具访问 `ToolContext` 所引用的对象期间 `Agent`、`session` 和 `GlobalContext` 有效。Agent 推理循环负责跟踪工具执行、取消和等待结果，再将工具消息写入相应 History 并续接模型请求。自动注册使用 `ToolMeta` 注解和 C++26 反射，可以发现符合上述签名的函数以及 `async` 包装器常量。例如在 `namespace tools::chat` 中注册前台异步工具：

```cpp
[[=lyra::ToolIgnore{}]]
void fetch(lyra::desktop::ToolCall input, lyra::ToolOutputCallback output,
           lyra::ToolContext &context);

[[=lyra::ToolMeta{.name = "fetch"}]]
inline constexpr auto fetchAsync = lyra::async<&fetch>;
```

手工注册时可以直接使用 `.tool_function = lyra::async<&fetch>`。`ToolIgnore` 避免普通实现也被自动注册；如有需要，可以为普通实现和异步包装器分别设置不同的工具名称。项目内置工具优先使用静态反射注册，具体的源码组织、`ToolMeta` 注解、普通工具及 async 包装器示例和测试要求见 [Agent Tool 开发](development.md#agent-tool-开发)。

### Provider 分发与生命周期

[Provider](../Desktop/src/agent/types/providerTypes.hpp) 是普通结构体。每个实例有稳定 ID、名称、协议标识、协议自定义的 `std::vector<std::string> data`、可选模型元数据和五个函数指针。调用直接传入实例和所属的 `GlobalContext &`，无需虚接口或 MaoTL 动态反射。内置协议共用 `global.network`，通过 `global.authentication` 绑定端点与认证信息。只有上下文内的认证标识进入 `data`，API Key、Token 和网络对象留在公共服务中。请求、模型切换和生命周期管理在上下文所属 Qt 线程上执行。

```cpp
const auto &provider = model.Provider;
auto output = provider.generate(provider, model, request, global);
auto *stream = provider.generate_stream(provider, model, request, parent, global);
```

`ModelSpec::Provider` 是借用的 `const Provider &`。从模型列表取出的描述和手动创建的描述都要求实例地址稳定。桌面工厂用 `ownProvider` 创建托管实例。模型选择器在查询期间持有所有者句柄，选中后由 `ChatSession` 持有。Agent 绑定模型时通过 `ProviderUse` 使 `usingRef` 加一，空闲期间保持绑定，切换、清空或销毁 Agent 时释放。恢复快照走同一绑定路径。临时复制模型描述不会改变计数。

托管实例最后一个所有者释放时设置 `shouldDelete`，拒绝新绑定。既有 Agent 仍可完成推理，最后一个使用者释放后回收实例。栈上的 Provider 由调用方保证存活，直至所有引用它的模型、请求及 Agent 结束使用。快照只持久化 Provider ID 与模型 ID。

- `generate` 返回 `QFuture<LLMOutput>`。仅有流式实现时，默认收集流的最终输出。两种生成函数均未提供时报告 `UnsupportedCapability`。
- `generate_stream` 创建流式输出会话。仅有普通生成实现时，默认在结果就绪后一次发送正文及完整结果。
- `generate_duplex` 默认将 `appendInput` 追加的片段缓冲为一条新 User 消息，在 `start()` 和 `finishInput()` 均调用后发起推理。需要边输入边输出的协议可以替换此函数。
- `get_models` 默认使用 `Provider::models`，内置协议会查询远程列表并应用元数据覆盖。
- `upload` 返回 `QFuture<ResourceInput>`。原生上传保留本地资源和 `uploaded` 远端缓存，模拟上传只保留本地资源，发送消息时按目标协议的大小与类型限制内联。

两种流式调用均返回尚未启动的 `LLMStream`（QObject）。调用方先连接信号，再调用 `start()`。会话由传入的 Qt parent 持有；未指定 parent 时由调用方负责销毁。会话必须在所属线程调用其方法，跨线程调用使用 queued connection。销毁会话时 Provider 应中止底层任务并释放资源。

`textDelta` 和 `reasoningDelta` 分别传递按生成顺序产生的 UTF-8 正文和推理增量，后者通过 `ReasoningTextKind` 区分摘要与服务端公开的推理文本。工具调用通过 `toolCallStarted`、`toolCallDelta`（按调用 ID 关联）和 `toolCallFinished` 分发，`usageUpdated` 提供当前累计用量。每次会话只发送一次终止信号，正常完成发送带完整 `LLMOutput` 的 `finished`，失败发送带 `LLMError` 的 `failed`，取消发送 `canceled`。终止后停止发送增量。`cancel()` 中止整个会话；`finishInput()` 仅关闭输入方向，输出仍可继续。只有双向会话支持 `appendInput` 和 `finishInput`，输入结束后不能继续追加。Provider 应通过 `failed` 报告无效的输入操作或不支持的流式模式。

`ModelSpec::Capabilities::streaming` 表示支持流式输出，`streaming_input` 表示支持增量输入。只有原生双向流才应声明两项能力，缓冲模拟无需设置增量输入能力。模型还声明工具、结构化输出等能力及支持的推理强度。资源项通过共享只读指针保持附件在异步调用期间的生命周期。Provider 在创建会话时应保存后续处理所需的模型与输入数据。


### Responses API Provider

`Desktop/src/agent/providers/responsesAPIProvider.hpp` 提供工厂 `makeResponsesProvider`，通过配置指定服务名称、Base URL（包含 API 版本路径）、API Key 和超时。Provider 使用 Qt Network，调用方应在 Provider 所在线程执行其方法，并保持 Provider 在模型列表和非流式请求使用期间存活。

```cpp
auto openai = makeResponsesProvider(global, {
    .name = "OpenAI",
    .baseUrl = "https://api.openai.com/v1",
    .authentication = ApiKeyAuth{apiKey},
    .providerId = "openai-main",
});
```

普通生成使用 JSON 请求，流式生成解析 SSE 事件，文件上传使用 `/files` 的 multipart 请求并在 `ResourceInput::uploaded` 中缓存带作用域的 `UploadedFile`。消息内及工具结果中的本地图片和文档在未匹配已有 `UploadedFile` 缓存时使用 Base64 内联输入，单个附件上限为 50 MiB；匹配当前 Provider 的 `UploadedFile` 直接以 `file_id` 发送，外部 `RemoteResource` 以 `image_url`/`file_url` 发送。仅包含文本的 `ToolResult` 发送为字符串 `output`，包含附件时发送为 `output` 内容数组。模型发现通过 `/models` 获取 ID，详细能力和 Token 上限由可选的 `Provider::models` 元数据补充。Responses API 不支持的请求参数（如 `reasoningBudgetTokens`、`stopSequences`）会以 `UnsupportedCapability` 拒绝。服务返回的错误映射到通用错误类型。

该实现使用 HTTP Responses API，双向输入采用缓冲模拟，音视频暂未实现。模型能力未知时保持默认值。测试使用本地 HTTP 模拟服务，无需真实 API Key。

#### OAuth（Sign in with ChatGPT）

`auth/authentication.hpp` 定义 `Authentication = std::variant<ApiKeyAuth, OAuthAuth>`。工厂的 `authentication` 默认值为无密钥的 `ApiKeyAuth{}`。OAuth 认证通过 `OAuthTokenSource` 在每次模型列表请求和推理请求前获取有效 Bearer Token，并检查 Token 的资源地址与 Provider 的 Base URL 一致。

`auth/chatGPTOAuth.hpp` 的 `ChatGPTOAuth` 实现动态客户端注册、OAuth 2.0 授权码 + PKCE 及 OIDC 身份验证。每个账号的注册文件由 `QLockFile` 独占，使用 `QSaveFile` 原子替换，Unix 下限制为仅所有者可读写。文件保留 Client ID、账号标识、邮箱和密钥库标记。同一安装共用一个 host ID 文件。

[CredentialStore](../Desktop/src/auth/credentialStore.hpp) 通过 QtKeychain 异步访问系统密钥库，禁用明文回退。API Key 按配置路径和 Provider 分开存储，同时核对完整 Base URL。ChatGPT 按注册文件路径区分账号，持久化刷新令牌、授权范围和对应的客户端及账号标识。Access Token 和 ID Token 仅在内存中使用。首次读取旧版凭证时，密钥库写入成功后才清除文件中的令牌。若迁移失败，原文件保留以便重试。调用方通过 `restored()` 等待异步恢复完成。

重启后的首次请求会使用刷新令牌获取访问令牌。同一账号只执行一次并发刷新，新的刷新令牌存入密钥库后再通知所有等待者。退出时即使远端吊销失败也会尝试删除本地令牌，保留客户端注册。`signOut()` 返回值表示服务端吊销是否得到确认，本地删除失败则以异常报告。

应用在 Qt 线程上调用 `beginLogin()`，在当前窗口的 Web 标签打开授权 URL，通过返回的 Future 处理完成或错误。`cancelLogin()` 取消当前登录。`isSignedIn()` 检查是否持有刷新凭证，不能用退出后仍保留的账号名判断。已保存的有效凭证可以直接使用。用户未授予套餐权限时 `hasPlanPermission()` 返回 false，用户主动授权时可调用 `beginLogin(true)`。登录实例与 Provider 应在同一 Qt 线程使用。

```cpp
auto auth = std::make_shared<ChatGPTOAuth>(ChatGPTOAuth::Config{
    configDirectory + "/oauth-account.json",
    configDirectory + "/oauth-host.json",
});
// 在 auth->restored() 成功完成后，需要重新登录时调用。
auto attempt = auth->beginLogin();
// 在新建的授权标签中导航，沿用当前窗口的 BrowserNavigation。
browser->submit(attempt.authorizationUrl.toString(QUrl::FullyEncoded));
// 将 attempt.completion 绑定到 QFutureWatcher<QString>，
// 登录完成且 hasPlanPermission() 为 true 后再使用 Provider。
auto openai = makeResponsesProvider(global, {
    .name = "ChatGPT",
    .baseUrl = "https://api.openai.com/v1",
    .authentication = OAuthAuth{auth},
    .providerId = "chatgpt-account", // 应用为每个注册分配独立稳定 ID
});
```

OAuth 模式通过 `GET /v1/models` 获取账号可见模型，解析 `models` 数组的 `slug`、`display_name` 与 `visibility`，支持用 `Provider::models` 补充模型能力。该模式一律使用 `stream: true`、`store: false`，包括通过 `generate()` 调用的情况。System 消息转换为 Developer 消息；套餐模式拒绝 `maxOutputTokens`，并使用内联附件模拟上传。模型目录、推理及额度错误协议见 [OpenAI 官方文档](https://developers.openai.com/siwc/token-sharing-open-source/models-and-inference) 和 [预览限制](https://developers.openai.com/siwc/token-sharing-open-source/preview-limitations)。

[ChatGPTAccount](../Desktop/src/app/chatGPTAccount.cpp) 在进程内共享一个账号，使用 `QStandardPaths::AppConfigLocation` 下的 `oauth-account.json` 和 `oauth-host.json`。设置页和聊天模型选择器监听状态变化，账号模式固定使用 Token 的资源地址并用 `chatgpt-account` 区别于 API Key 模式。关闭授权标签会取消等待，回调完成时按标签身份关闭授权页。授权标签使用普通 Web 页和同一浏览器会话，在添加到窗口之前标记为授权页。窗口地址栏和页面工具省略查询及片段，禁用缩略图和 Agent 持有，防止泄漏授权参数。OAuth 测试使用本地回调及模拟服务，不需要线上账号。

### Gemini API Provider

`Desktop/src/agent/providers/geminiAPIProvider.hpp` 提供工厂 `makeGeminiProvider`，默认 Base URL 为 `https://generativelanguage.googleapis.com/v1beta`，通过 `x-goog-api-key` 请求头鉴权。

```cpp
auto google = makeGeminiProvider(global, {
    .name = "Google",
    .authentication = ApiKeyAuth{apiKey},
    .providerId = "google-main",
});
```

普通生成调用 `models/<id>:generateContent`，流式生成调用 `models/<id>:streamGenerateContent?alt=sse` 解析 SSE 增量块，模型发现调用 `/models` 并自动提取 `displayName`、Token 上限与思考能力（可由 `Provider::models` 覆盖），文件上传通过 `/upload/<version>/files?uploadType=multipart` 的 `multipart/related` 请求在 `ResourceInput::uploaded` 中缓存带作用域的 `UploadedFile`。

Gemini 只有明确返回 `STOP` 才会把完整调用交给 Agent 执行。流式思考文本按分片追加，等到分段、签名或流结束时再构造完整思考项。

消息中的 `System`/`Developer` 文本汇总至 `systemInstruction`，`Tool` 结果与相邻用户轮次按 Gemini 要求合并为 `user` 轮次；工具结果优先使用 `ToolResult::name`，未显式设置时按 `callId` 从前置 `ToolCall` 自动反查，并支持通过 `functionResponse.parts` 传递多模态附件。本地图片、音频、视频与文档在未匹配已有 `UploadedFile` 时使用 Base64 `inlineData`（上限 20 MiB），匹配当前 Provider 的 `UploadedFile` 与外部 `RemoteResource` 发送 `fileData`。思考项与带 `thoughtSignature` 的工具调用通过 `ProviderContext` 仅在协议、端点与模型一致时原样回放。支持 `reasoningEffort`（映射到 `thinkingLevel` / `thinkingBudget: 0`）、`reasoningBudgetTokens`、`stopSequences`、结构化 JSON Schema 输出及 `cachedContents/` 缓存引用；HTTP REST 实现采用缓冲方式模拟双向输入，暂不支持禁用并行工具调用。测试使用本地 HTTP 模拟服务，无需真实 API Key。

### 持久化消息类型

`agent/types/restoredMessage.hpp` 定义 `RestoredResource`、`RestoredToolResultItem`、`RestoredToolResult`、`RestoredMessageItem`、`RestoredMessage` 和 `RestoredInput`，并由 `agentTypes.hpp` 统一导出。类型保存原有消息角色、文本、拒绝内容、推理内容、远端/已上传资源、工具调用（含可选 `ProviderContext`）及多模态工具结果。本地资源项只持久化资源库 UUID（以及可选 `detail` 和 `uploaded` 缓存），加载时由 `ResourceManager` 恢复为可直接交给 Provider 的 `ResourceInput`。`ResourceManager` 是资源管理服务的反射别名，`types::resource` 的公开值类型操作通过其内部 `ReflectedResource` 分发。

消息的 JSON 采用显式类型标签，并通过 `persistentId.hpp` 保存无花括号格式的本地持久化 `message_id`（`LLMMessage`、`LLMOutput`、`RestoredMessage` 与 `DisplayMessage` 转换期间保持同一 `messageId`，但本地 `messageId` 不会发往模型 Provider 请求体）：

```json
{
  "message_id": "6ba7b810-9dad-11d1-80b4-00c04fd430c8",
  "role": "user",
  "items": [
    {"type": "text", "text": "请阅读这个文件"},
    {"type": "resource", "id": "550e8400-e29b-41d4-a716-446655440000"}
  ]
}
```

`RestoredInput::toJson()` 和 `fromJson()` 分别生成和解析有序消息数组，并校验历史内消息 ID 非空且不重复。工具调用保存 `id`、`name`、`arguments` 及可选 `context`，工具结果保存 `call_id`、可选 `name`、有序多模态 `content` 数组及 `is_error`（同时兼容解析旧版纯文本 `output` 字段）。解析时校验角色、类型标签、必需字段及 UUID 格式。

`toLLMMessage()`、`toLLMInput()` 从资源库解析 UUID（包括多模态工具结果内的本地资源）；如果资源缺失则报告错误。反向转换使用 `ResourceManager::resourceId()` 识别同一资源库中已导入的资源，新资源应先调用 `importResource()`。序列化、反序列化和运行时转换均不修改引用计数；`resourceIds()` 按出现顺序返回消息项与工具结果中的全部 UUID，包括重复引用，由 `SessionStore` 在快照创建、更新、恢复和删除时管理计数。


### 推理内容

`ReasoningContent` 在运行时消息、模型输出与持久化消息中统一使用。它包含三个独立的可选字段：

- `summary`：服务端生成的可展示推理摘要。
- `text`：服务端接口主动提供的可展示推理文本。
- `context`：协议相关的状态数据，含协议标识、服务端点、模型 ID 和原始状态 payload，仅用于回放。它可以包含加密推理数据，不能作为显示文本。

模型是否支持推理与是否公开推理文本或摘要是不同的能力，由 `ModelSpec::Capabilities::reasoning`、`reasoning_summary` 和 `reasoning_text` 分别声明。没有公开文本的模型仍可返回 Token 用量或状态数据，甚至完全不返回推理项。Responses API 的 `GenerationOptions::reasoningSummary` 只有显式设置时才发送摘要参数；支持的等级由具体模型决定。`Config::requestEncryptedReasoning` 控制有推理请求参数时是否显式请求 `reasoning.encrypted_content`，可在兼容服务不支持该参数时关闭。

Responses API Provider 读取返回的摘要和公开推理文本，并在返回有效推理 ID 及加密数据或公开推理文本时保存完整推理 item。通过 `RestoredMessage::fromLLMOutput()` 保持返回项的顺序，再持久化为 JSON 中的 `reasoning` 项。下一次构造请求只在协议、服务端点和模型 ID 一致时回放原始状态项。其他服务或模型只保留历史显示内容，不接收该状态。完整的服务端上下文续接仍依赖具体服务所支持的模型及原始历史。


### 显示消息类型

`agent/types/displayMessage.hpp` 定义 `DisplayRefusalContent`、`DisplayRemoteResource`、`DisplayToolResultItem`、`DisplayToolResult`、`DisplayMessageItem`、`DisplayMessage` 和 `DisplayMessageList`，供 Qt 界面使用。消息 `messageId`、角色、资源 UUID、远端附件标签和消息项顺序与持久化消息一致；正文、拒绝内容、推理摘要、公开推理文本、工具名称、参数及多模态结果都转换为 `QString`，列表通过 `using DisplayMessageList = QList<DisplayMessage>` 定义。显示类型仅包含可展示内容，Provider 的不透明上下文（推理与工具调用状态）保留在持久化消息内。

`DisplayMessage::fromRestoredMessage()`、`DisplayMessage::fromLLMOutput()` 和 `toDisplayMessageList()` 构造显示层数据。转换在内存中完成，不读取资源文件，也不改变持久化引用计数。


### 消息渲染控件

`Desktop/src/gui/messageListWidget.hpp` 中的 `MessageListWidget` 是可纵向滚动的 Qt Widgets 控件。调用 `setMessages(const DisplayMessageList *)` 绑定或替换列表，传入空指针清空视图；调用 `refresh()` 会立即对比列表，按消息 ID 和行顺序复用未改变的控件，并保留同一工具调用的展开状态。流式更新可用 `scheduleRefresh()` 将约 16 毫秒内的请求合并为一次刷新。控件不持有列表所有权，调用方负责保证其在绑定期间有效，并在 GUI 线程调用相关方法。

用户消息卡片靠右，Assistant 回复在左侧直接显示正文和附件，隐藏 User、Assistant 的角色标题。System、Developer 消息保留卡片。工具调用与后续相同调用 ID 的执行结果合并为一个独立卡片，按调用出现的位置显示并标记 Pending、Completed 或 Error，默认收起，展开后查看参数和结果。缺少匹配调用的工具结果使用独立工具卡片。可展示推理内容按消息项顺序在独立的可展开区域显示，纯加密状态没有界面内容。普通内容若被推理项分隔，则分别渲染以保持消息顺序。文本采用 Qt PlainText 渲染，避免将模型输出当作 HTML 执行。该组件可以嵌入后续聊天视图。


### Markdown 和 Mermaid 渲染

`gui/MarkdownWidget` 使用 md4qt 从 Assistant 正文和可展示的推理内容生成 Qt 富文本，支持常用标题、列表、强调、表格和代码块。用户消息、工具参数与工具结果保留普通文本显示。原始 HTML 按文本展示，来自模型消息的外部图片或本地路径不会自动加载；网页链接由用户点击时打开。

md4qt 的 HTML visitor 识别语言标签为 `mermaid` 的围栏代码块。Merman 经 Rust 静态库桥接在后台线程生成有资源及执行时间限制的 SVG，采用 `PresentationProfile::MermanModern`（Neo 现代几何、紧凑折线转角与边标签内距）、基于当前 Qt 调色板与字体动态生成的语义 `HostTheme`（覆盖节点、子图、序列图参与者、批注及多系列图表配色）和精简作用域 CSS（细腻描边、虚线子图边框与圆角连接线），再使用 usvg 解析样式并将文字转换为矢量路径，避免 QtSvg 对复杂 CSS 的兼容性问题。Qt 保留规范化后的 SVG 数据，并通过 QSvgRenderer 按消息区域宽度和设备像素比绘制 QTextDocument 所需的图片资源。生成过程中暂时显示原始代码，解析或渲染失败时保留代码并显示失败提示。每张 Mermaid SVG 使用透明画布、更舒展的留白与柔和圆角细边框卡片，边框与配色均随应用有效 Qt 调色板（含明暗主题与强调色）动态同步，运行时调色板改变时重新生成图形。消息区域宽度变化时，从 SVG 重新绘制图片以保持清晰。Markdown 子控件自适应文本高度，纵向滚动由外层消息列表负责。

交互式演示可运行 `./build/bin/message_list_widget_test --demo`。

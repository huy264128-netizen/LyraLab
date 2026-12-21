# 开发约定

## 代码组织与风格

- 使用根目录的 [.clang-format](../.clang-format)，基于 LLVM 风格，默认两空格缩进、80 列宽度、大括号同行。
- 类型使用 `PascalCase`，函数、变量使用 `lowerCamelCase`。
- Qt 接口优先使用适合的 Qt 类型。
- **字符串约定**：界面显示相关文本使用 `QString`，其余场景（业务逻辑、内部数据、协议与 RPC 载荷等）统一使用 UTF-8 编码的 `std::string`，在显示边界处使用 `QString::fromUtf8` / `toUtf8` 进行转换。
- 实现和私有头文件放在各模块的 `src/`，General 对外业务头文件放在 `include/LyraLab/` 并使用 `lyra` 命名空间。
- 编译期环境信息统一维护于 `GenericDefines.hpp` 的 `platform` 命名空间。
- 平台相关实现优先采用[平台目录约定](platform.md)，局部差异使用条件编译。
- CMake 目标和依赖保持明确，测试入口单独注册。

使用以下命令格式化单个文件。

```sh
clang-format -i General/src/protocol.cpp
```

以下命令用于检查格式。

```sh
clang-format --dry-run --Werror General/src/protocol.cpp
```

## MaoTL 反射类型

MaoTL 反射是全项目的扩展机制。设计可扩展组件时，优先为业务操作提供可安装 hook 的反射入口，使插件可以在调用方代码保持一致的情况下扩展行为。需要通过 `maotl::reflectable` 使用的类或结构体，在原始声明之后统一定义具名 `using` 别名，作为实际使用的业务类型。对象声明、成员、参数、返回类型和容器均使用该别名，正常业务调用通过生成的方法代理进行。已有显式反射名称应继续保留。可 hook 的业务方法直接声明在原始类型上，使用独立的方法名和显式参数。

```cpp
struct ServiceImpl {
  void start();
};

using Service = maotl::reflectable<ServiceImpl, "Service">;
```

需要保持虚接口、公开值类型构造方式或相互依赖的反射类型需要前置声明时，可用薄封装保留原有接口，内部仅保存具名反射实例，并将公开业务方法转发至代理。例如 `types::resource` 保持现有值类型构造方式，`session` 保持 `ToolFunction` 所需的前置声明能力。仅包含数据的记录、Qt 原生对象与内部 RAII 辅助类型保持各自原生类型。

[Provider](architecture.md#provider-分发与生命周期) 通过普通函数指针分发。扩展协议时在工厂中填写字符串数据区和所需操作，至少实现普通生成或流式生成之一。其余操作可沿用公共模拟实现。模型描述借用实例，使用期间保持实例地址稳定。网络和认证统一从调用方传入的 `GlobalContext` 获取。

## Qt Views 与 MaoTL 反射

Qt Widgets View 的业务控件引用和可安装 hook 的槽函数统一定义在一个普通结构体中（例如 `MainWindowElements`、`ChatElements`），并遵循以下边界：

- **Qt 内部成员走 Qt 原生机制**：不逐个用 `maotl::reflectable<QPushButton>` 包装 Qt 内置控件；控件的创建、父子对象树所有权、布局、原生信号以及 Qt 基类/内置方法（如 `setEnabled`、`show`、`setText`）均直接使用 Qt 原生类型。
- **业务视图元素与槽函数走 `reflectable`**：在 `XxxElements` 声明后定义 `ReflectedXxxElements` 别名，View 成员变量保存 `ReflectedXxxElements reflected{};`，不在类成员中额外保留裸引用 `ui`，避免外部或成员函数无意绕过 hook。

```cpp
struct ChatElements {
  QLabel *statusLabel = nullptr;
  QPushButton *sendButton = nullptr;

  void onSend();
  void onReplyFinished();
};

using ReflectedChatElements = maotl::reflectable<ChatElements>;

class ChatView : public QWidget {
  ReflectedChatElements reflected{};
};
```

### 布局与初始化

仅在构造函数或布局函数内局部通过 `wrapped_object()` 提取原对象，用于创建控件、设置属性并加入 `QLayout`。Qt 父对象负责子控件生命周期：固定控件保存非拥有裸指针 `T *`，可能独立销毁的控件使用 `QPointer<T>`。若 `Elements` 中保存了 View 持有的其他 `QObject` 成员指针，这些成员必须声明在 `reflected` 之前以保证安全析构顺序。

```cpp
auto &ui = reflected.wrapped_object();
auto *layout = new QVBoxLayout(this);
ui.statusLabel = new QLabel(this);
ui.sendButton = new QPushButton(QStringLiteral("Send"), this);
layout->addWidget(ui.statusLabel);
layout->addWidget(ui.sendButton);
```

### 信号与槽连接

- **信号**：一律使用 Qt 原生信号指针（例如 `&QPushButton::clicked`）。
- **槽**：凡是由 `reflectable` 生成的业务槽方法，一律通过 `reflected` 连接，并**必须传入接收者上下文 `this`**（防止对象销毁后悬空回调）。
  - 信号与槽参数列表不同（如 `clicked(bool)` 连接无参槽）或需要裁剪/转换参数时，使用 lambda 转发：
    ```cpp
    connect(ui.sendButton, &QPushButton::clicked, this, [this] {
      reflected.onSend();
    });
    ```
  - 信号与槽参数签名完全一致时，也可以直接传入 `reflected` 生成的方法代理对象（内部每次调用都会原子读取 `method_slot::current`，初始化后安装的 hook 同样生效）：
    ```cpp
    connect(&watcher, &QFutureWatcher<std::string>::finished, this,
            reflected.onReplyFinished);
    ```
- **不要对 `reflected.xxx` 取成员函数指针**：`reflected.xxx` 是 `reflected_method_proxy` 数据成员，不是普通成员函数。
- **绕过 hook 的显式路径**：仅在明确需要跳过 hook 时，通过 `reflected.wrapped_object().onSend()` 直接调用原实现。

### 可 hook 槽函数约束

`maotl::reflectable<T>` 只为 `T` 自身声明的、无重载的成员函数生成代理成员，且不保留默认参数。因此需要支持 hook 的槽函数应满足：

- 直接定义在 `XxxElements` 上（不依赖继承方法）；
- 不存在同名重载；
- 不依赖默认参数。

[`Desktop/src/app/mainWindow.hpp`](../Desktop/src/app/mainWindow.hpp) 与 [`Desktop/src/app/mainWindow.cpp`](../Desktop/src/app/mainWindow.cpp) 是该规范的参考实现；[`tests/reflection.cpp`](../tests/reflection.cpp) 验证通过 MaoTL 反射查找并调用静态方法的基本能力。

## Agent Tool 开发

### 静态反射注册

内置工具按命名空间分组。让 [tools.hpp](../Desktop/src/tool/tools.hpp) 能看到带注解的声明，[tool_reg.cpp](../Desktop/src/tool/tool_reg.cpp) 会通过 C++26 静态反射收集各组的直接成员。新增工具只需放入对应组，普通函数和 `lyra::async` 包装器使用相同的分组规则。

| 命名空间 | `lyra::chatTools()` | `lyra::dreamTools()` |
| --- | --- | --- |
| `tools::memory`（`memoryTools()`，检索和读取） | 是 | 是 |
| `tools::memoryNotes`（`memoryNoteTools()`，记录和遗忘） | 是 | 否 |
| `tools::page`（`pageTools()`，[页面管理](pages.md#页面管理工具)） | `get_page_infos` 和 `get_page` 始终可见，其余需持有至少一页 | 否 |
| `tools::web`（`webTools()`，[CDP 网页工具](pages.md#网页工具)） | Windows/Linux 构建 Browser 且持有至少一个 Web 页时可见 | 否 |
| `tools::webview`（`webViewTools()`，[WebView 工具](pages.md#android-webview-工具)） | Android 构建 Browser 且持有至少一个 Web 页时可见 | 否 |
| `tools::memoryEdit`（Wiki 草稿） | 否 | 是 |
| `tools::record`（本批经历与笔记） | 否 | 是 |
| `tools::shared` | 是 | 是 |
| `tools::chat` | 是 | 否 |
| `tools::dream` | 否 | 是 |
| `tools` 的直接成员 | 是 | 否 |

`lyra::mergeTools(...)` 按参数顺序合并一个或多个 `std::vector<lyra::tool>`，保留每个集合的内部顺序。预定义集合、插件返回值和反射生成的集合可以自由组合。合并时按常量引用接收各组，先按总数预留结果向量的容量，再逐个拷贝构造工具。每个 MaoTL 代理绑定到新对象，源集合可以继续复用或销毁。空集合不贡献条目。合并时保留同名项，Agent 构造时统一拒绝重复、空名称和保留名称。默认构造会话仍使用空工具集。

```cpp
auto makeTools(const std::vector<lyra::tool> &preset,
               const std::vector<lyra::tool> &pluginTools) {
  return lyra::mergeTools(preset, lyra::memoryTools(), pluginTools);
}
```

`chatTools()` 和 `dreamTools()` 都调用 `mergeTools()`。每次调用都生成独立向量，直接传给 `session` 或 `createAgent` 即可。

要给其他 Agent 组合工具，在调用位置包含 `tool/tools.hpp` 和自定义命名空间的工具声明。例如定义 `namespace tools::review` 后可以直接使用以下写法。

```cpp
lyra::session chat(global, lyra::chatTools());
auto &reviewer = chat.createAgent(
    lyra::toolsFrom<^^tools::memory, ^^tools::review>());
```

`toolsFrom` 在编译期筛选成员并统计工具数量，构造向量前一次性预留容量。它仅扫描显式指定的命名空间，不递归扫描子命名空间。未实例化的函数模板和签名不匹配的函数不会注册。

`ToolMeta` 注解用于提供模型可见的工具名称（`name`）、说明（`description`）和 JSON 参数 Schema（`schema`）。每个注册项最多有一个 `ToolMeta`，省略名称时使用该 C++ 声明的标识符，默认 Schema 为 `{}`。通过 `ToolIgnore` 注解排除签名符合要求的辅助函数。

```cpp
namespace tools::chat {
[[=lyra::ToolMeta{
    .name = "echo",
    .description = "Return the JSON arguments unchanged",
    .schema = R"({"type":"object"})",
}]] inline void echo(lyra::desktop::ToolCall input,
                     lyra::ToolOutputCallback output, lyra::ToolContext &) {
  output({.content = {{std::move(input.arguments)}}});
}

[[=lyra::ToolMeta{
    .name = "echo_async",
    .description = "Return the JSON arguments unchanged",
    .schema = R"({"type":"object"})",
}]] inline constexpr auto echoAsync = lyra::async<&echo>;
}
```

上述代码自动注册 `echo` 和 `echo_async` 两个名称，共用 `echo` 函数实现。若只希望暴露异步工具，将原函数的 `ToolMeta` 换为 `[[=lyra::ToolIgnore{}]]`，并保留包装器的 `ToolMeta`。普通函数和包装器的元数据分别读取。`wait` 和 `yield` 是 Agent 保留的控制工具名称，业务工具应使用其他名称。

`lyra::tool` 是 `maotl::reflectable<tool_define, "tool">`，实际执行走 `tool::execute_tool()` 方法代理，确保 MaoTL hook 生效。如需在运行时添加工具，可调用 `auto tools = lyra::chatTools();`，向该局部向量追加工具后通过 `chat.createAgent(std::move(tools))` 转移所有权。其他 Agent 的工具集保持不变。

### 工具可见性

`ToolMeta::visibility` 和手工构造的 `tool_define::visibility` 接受签名为 `bool(const lyra::desktop::Agent &)` 的函数指针，默认值为 `nullptr`，表示始终可见。普通工具与异步包装器分别设置条件。例如只在当前会话指定项目时展示项目工具。

```cpp
#include "tool/toolContext.hpp"

namespace tools::chat {
inline bool hasProject(const lyra::desktop::Agent &agent) {
  return !agent.owningSessionView().context().projectId.empty();
}

[[=lyra::ToolMeta{
    .name = "project_info",
    .description = "Read the current project information",
    .visibility = &hasProject
}]]
void projectInfo(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                 lyra::ToolContext &);
}
```

Agent 在所属线程通过 `tool.is_show(agent)` 代理调用谓词。保持判断只读、快速、无副作用，避免在其中执行 I/O。每轮按请求中的工具名分发，生成回复期间的条件变化在下一轮生效。执行时仍须检查当前资源和操作权限，直接调用 `execute_tool()` 不会触发可见性判断。

`agent.tools()` 返回完整注册目录，`agent.toolDefinitions()` 根据调用时的状态筛选。可见的异步工具或未消费任务都会使 `wait` 和 `yield` 可用。可见性条件与 Session 快照分开保存，恢复时由宿主提供原有工具实现及谓词。

页面相关工具可用 `agent.hasPageType(PageType::Web)` 判断单个类型，或用 `agent.pageTypeMask().testFlags(PageType::Chat | PageType::Web)` 要求同时持有两种页面。掩码按模型轮次固定，执行前通过 `context.global().windows.findHeldPage(id, context.agent)` 取得当前仍持有的页面。见[每轮推理的页面类型掩码](pages.md#每轮推理的页面类型掩码)。

### 前台记忆工具

`context.memory()` 返回只读的 `const MemoryView &`。记忆库和经历队列由 Dream 内部管理。新增工具通过 `context.global().dream` 提交写入。

记忆工具统一使用 `notes/<seq>`、`pages/<id>` 和 `@core`，兼容 `note-<seq>` 和裸页面 ID。页面与旧笔记重名时必须用 `pages/` 指定页面。当前所有记忆均为 `global`，旧作用域字段仅作兼容校验。关闭 `injectMemory` 仅关闭自动注入，如需停用显式记忆工具，请在组装工具目录时移除对应分组。

`memory_remember` 和 `memory_forget` 通过 [Dream 的并发入口](dreaming.md#跨线程提交记忆) 异步写入。完成回调使用发起 Agent 的通知对象作为 Qt 上下文。跨线程提交前复制来源、访问参数和正文，避免保留 `ToolContext &`。

### Dream 工具

后台 Agent 和工具在 Dream 专用工作线程运行。共享工具也可能在这条线程执行。涉及 UI、鉴权和网络的操作必须交回对应对象的所属线程。

[工具声明](../Desktop/src/tool/dreamTools.hpp) 通过 `dreamTools()` 组合。工作副本工具需要当前后台 Session 的有效批次。若没有工作副本，编辑操作返回错误。共享的 `memory_read`、`memory_search` 在后台读取草稿，前台读取正式库。`memory_search` 从同一个 `MemorySearchResult` 返回版本号与命中结果，避免读取时发生版本切换。模型没有发布、回滚或推进游标的工具。

| 工具 | 行为 |
| --- | --- |
| `record_list`、`record_read` | 按批内 `index` 查看对话记录和消息。`record_read` 与推理页共用 `dreamMessage()`，只返回经过筛选的消息内容。该下标与当前推理页的 `source` 分开计数。 |
| `inbox_list` | 返回本批的显式笔记及其草稿 `page_id`。 |
| `memory_list` | 分页列出草稿 ID、标题和作用域。以上分页工具接受 `offset`、`limit`，默认 20 条，上限 50 条。 |
| `memory_create` | 提供 `title`、`content`、`source` 和可选的 `kind`。C++ 从推理页来源获取证据。 |
| `memory_update` | 按 `id` 修改标题、正文、置顶状态或用 `source` 补充证据。特殊页 `@core` 只接受正文更新。 |
| `memory_delete` | 删除指定草稿页。可传 `merge_into`，先由模型把需要保留的内容写到目标页，C++ 再合并元数据和链接，并在 `merged_ids` 中保留全部被合并页面的 ID，供遗忘和回滚时过滤。 |

通过 `memory_store` 测试验证批内可见性、前后台隔离、两种输入交错、重试以及目录持久化。

### 普通工具与 async 包装器

两种注册方式使用同一个函数签名。

```cpp
using ToolOutputCallback = std::function<void(desktop::ToolResult)>;
using ToolFunction = void(desktop::ToolCall, ToolOutputCallback, ToolContext &);
```

| 注册形式 | Agent 行为 |
| --- | --- |
| 普通函数 | 进入 `WaitingTools`，收到工具回调后才能继续当前推理 |
| `lyra::async<&implementation>` | 分配 handle，向原始 ToolCall 返回 `{"status":"started","task_id":"task-…","tool":"…"}`，工具实际执行由 Qt 事件队列调度，当前批次结果齐备后立即进入 `WaitingModel` |

普通工具本身也能通过 Qt 异步 I/O 或线程池稍后完成，`async` 包装器决定 Agent 是否等待真实结果才继续推理。包装器在所属 Qt 线程排队执行，因此耗时的同步计算及阻塞 I/O 应由工具实现显式交给线程池或其他合适的执行机制。`ToolContext` 提供调用方 `agent`、所属 `currentSession()`、`sessionContext()`、`global()`、`resources()` 以及当次调用的 `round`、`messageId` 和可选 `taskId`。访问 Session、Agent 及具有 Qt 线程亲和性的对象时，要在其所属线程执行。保证工具访问的 `Agent`、`Session` 与 `GlobalContext` 在真实任务完成前有效。

工具实现负责解析并校验 `ToolCall.arguments` 中的 UTF-8 JSON，构造 `ToolResult` 并通过 `ToolOutputCallback` 返回。每条成功或失败路径均应完成一次回调；错误设置 `isError`，异步任务内部自行捕获异常。`execute_tool()` 自动关联原始调用 ID 和名称、过滤重复回调，并报告完成回调前的同步异常。`ToolResultEmitter` 负责线程间的结果传递，Agent 状态、历史记录和任务队列统一由反射入口 `Agent::dispatch()` 更新。工具返回本地附件前需先将资源导入共享资源库。

工具结果的发起者由回调路由上下文维护。每次调用拥有独立的 `ToolResultEmitter`，它由发起调用的 Agent 的 `AgentNotifications` 持有，连接时捕获该 Agent 实例和原始 `AgentRound`。`ToolResult` 内包含 `callId` 和工具名称，普通工具完成事件另携带 `runId`、`roundId`，异步工具完成事件还携带 `taskId`。各 Agent 在自己的状态机内验证这些标识，过滤迟到、重复或不匹配的结果。工具只需通过收到的 callback 返回结果，保留该调用的回调路由可确保同一 Session 内多个 Agent 的结果各自送达。

### 异步任务消费

| 调用 | 语义 |
| --- | --- |
| `wait({"id":"task-…"})` | 等待并消费指定任务的结果；指定任务完成后返回，其他任务完成不解除等待 |
| `yield({})` | 只接受空 JSON 对象，参数无效时返回 `invalid_arguments` 并保留任务。等待并消费最早完成的任务；没有待消费或正在执行的任务时返回 `no_pending_tasks` |

`task_id` 是所属 Agent 的不透明 handle。已消费或未知的 handle 返回 `unknown_task`，非法 wait 参数返回 `invalid_arguments`。已完成的任务立即返回，等待执行中的任务时进入 `Yielding`。结果只消费一次，首个文本项携带 `status`、`task_id`、原始工具名 `tool` 及原始调用 ID `call_id`，后续内容为实际工具正文及附件。用户输入可打断 wait 或 yield 并返回 `user_input`，任务继续执行。

任务可以跨推理轮次及正常结束的运行存在。Session 快照保存未消费结果和任务 ID，未完成的任务恢复为 `interrupted` 错误结果。完整状态机、History 协议及恢复细节见[项目架构](architecture.md#agent-推理状态机)。

修改工具注册或异步任务的实现后，运行以下回归测试，并在提交前执行完整测试流程。

```sh
ctest --test-dir build -R 'tool_registry|agent_state|session_resume' --output-on-failure
```

## QString 序列化

General 的 [serde.hpp](../General/include/LyraLab/serde.hpp) 提供 MaoTL serde 对 QString 的显式特化。引入该头文件并链接 General 后，可以直接调用：

```cpp
auto data = maotl::packer(QStringLiteral("中文"));
auto [text, offset] = maotl::unpacker<QString>(data);
```

它同样支持结构体中的 QString 成员、`std::vector<QString>` 和 RPC 参数或返回值。引入 `LyraLab/protocol.hpp` 时会自动引入该适配。

格式使用原生端序的 uint64_t 长度前缀和 UTF-16 code unit 序列（每个 2 字节）。长度表示 UTF-16 code unit 的数量；0 表示非 null 的空字符串，UINT64_MAX 表示 null QString，均无后续载荷。直接复制 UTF-16 避免增添 UTF-8 转换开销，并保留嵌入的空字符、代理项和 BOM。解包在分配前检查剩余字节数及 QString 最大容量。

## 提交与验证

在 `tests/` 中增加独立测试程序时，将其注册到 `tests/CMakeLists.txt`，为 CTest 选择描述性的名称，失败时通过非零退出码报告结果。

提交前运行[构建与工具链](build.md)中的构建和测试流程。协议处理及反射改动需要相应回归覆盖。涉及 Helper 或 General 时验证关闭 Desktop 的构建方式。

提交摘要应简短、使用祈使语气并聚焦单一改动。Pull Request 描述行为变化、验证命令和依赖改动，关联对应 issue。桌面界面变更附带截图。生成的构建文件、编译数据库与本地 CMake preset 不提交到仓库。

协作开发的完整约定见仓库根目录的 [AGENTS.md](../AGENTS.md)。

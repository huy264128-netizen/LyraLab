# Dreaming 与跨会话记忆

Dreaming 让后台 Agent 回顾已完成的对话和前台主动记录的笔记，整理一份带来源的 Wiki，供后续 Run 注入和检索。本文记录 LyraLab 当前的实现、故障边界和[待办事项](#todo)。模型推理、工具批次和会话恢复的通用规则见 [Agent 状态机](architecture.md#agent-推理状态机)。

**启用后，一条成功入队的 Run 或一条新笔记就能触发整理。** 后台没有最低条数或空闲时间要求。多条输入可能合成一个批次，一个批次也可能请求模型多次。当前桌面入口只创建记忆目录，尚未配置整理模型或启动 Dreaming。

## 数据流

```mermaid
flowchart TD
    Chat["前台 Agent"] -->|提交经历、笔记或遗忘请求| Inbox["global.dream 工作线程"]
    Inbox -->|submitRecord| Queue["RecordQueue"]
    Inbox -->|submitNote| Notes["待整理笔记"]
    Inbox -->|submitForget| Store
    Queue -->|available| Job["常驻 DreamJob"]
    Notes -->|noteAppended| Job
    Job -->|固定输入并分页| Draft["本批 DreamWorkspace"]
    Store["MemoryStore 已发布版本"] -->|复制快照| Draft
    Worker["后台 Session 与 Agent"] <-->|读取经历、编辑草稿| Draft
    Worker <-->|异步请求与最终结果| Provider["全局上下文线程上的 Provider"]
    Draft -->|全部页成功| Publish["校验并发布新版本"]
    Publish -->|快照与两条消费进度| Store
    Publish -->|发布成功后确认批次| Queue
    Store -->|核心记忆与置顶页| Builder["ContextBuilder"]
    Notes -->|可见的近期笔记| Builder
    Builder -->|临时请求上下文| Chat
    Chat -->|按需搜索或读取| Store
```

| 层级 | 内容 | 用途 |
| --- | --- | --- |
| L0 经历 | `ToRecord`，一次成功 Run 的消息片段 | 回看用户输入、模型回复、工具调用和结果 |
| L1 笔记 | `MemoryNote`，按 `seq` 追加 | 显式记录后立即可查，等待后台整理 |
| L2 Wiki | `MemoryEntry`，带作用域、标签、证据和关联的 Markdown 页面 | 检索主题、合并重复内容、追溯来源 |
| L3 核心记忆 | `MEMORY.md` 正文和自动导航 | 与可见的置顶页、近期笔记一起注入模型请求 |

[SessionStore](architecture.md#session-文件快照与恢复) 保存恢复运行所需的主 Agent 状态。Dreaming 直接从正常完成的 Run 收集经历，不扫描会话快照。这样，保存快照时为未完成工具补出的中断结果不会因为保存动作本身进入整理队列。

## 接入与生命周期

在 Qt 事件循环所属线程创建 [GlobalContext](../Desktop/src/context/globalContext.hpp)。下面的片段假定宿主已准备好两个目录、两个 `ModelSpec` 以及 UTF-8 字符串 `workspace` 和 `projectId`。宿主在运行期间保留 `global` 和 `chat`。

```cpp
#include "session/session.hpp"
#include "tool/tool_define.hpp"

lyra::GlobalContext global{
    lyra::desktop::ResourceManager{resourceDirectory},
    memoryDirectory};
global.startDreaming(dreamModel);

lyra::session chat(global, lyra::chatTools());
chat.context().workingDirectory = workspace;
chat.context().projectId = projectId;
chat.mainAgent().setModel(chatModel);
```

- 一个 `GlobalContext` 持有共享资源库和唯一的 [DreamJob](../Desktop/src/dream/dreamJob.cpp)。记忆库是 DreamJob 的私有成员。启动后，工作线程会创建并管理对话队列。所有 Session 和 Agent 共享同一个 `global.dream`。它随 GlobalContext 创建，初始处于未启动状态。调用 `global.startDreaming(model)` 后才绑定模型、建立后台 Session 和队列并检查积压。重复启动会抛出异常。用 `global.dream.started()` 和 `global.dream.busy()` 分别判断是否已启动、是否正在整理。
- 前台和后台可使用不同模型。宿主负责让 Provider 在使用它的 Session 和 DreamJob 销毁前保持有效。停止外部提交并销毁前台 Session 后，在创建线程销毁 GlobalContext。析构会等已入队的写操作完成，销毁后台 Agent，退出并回收工作线程。未完成的推理会取消，已写入日志的输入可在下次启动时恢复。
- 未启动 Dreaming 时，普通 Run 不会进入队列。显式笔记仍可写入、检索并在以后启动时处理。`GlobalContext` 的第二个参数是记忆目录。省略或传入空路径时记忆只驻留内存，传入非空目录启用持久化。默认目录由 `MemoryStoreImpl::defaultDirectory()` 返回，位于 `AppLocalDataLocation/Memory`。
- `SessionContext::recordRuns` 控制自动记录，`injectMemory` 控制自动注入，两者默认开启。关闭其中一个不会关闭另一个，也不会移除记忆工具。需要完全隔离的 Session 应同时关闭两项并选择不含记忆工具的工具集。
- 后台 Session 自身关闭这两项，避免记录自己的整理结果。只有当前批次存活时，`SessionContext::dreamWorkspace` 才借用对应的草稿。

## 跨线程提交记忆

创建 GlobalContext 时会同步打开记忆库。首次提交笔记、遗忘、回滚或启动整理时，`global.dream` 创建一条专用 `QThread`。后台 Session、Agent、草稿、重试计时器都在这条线程上创建和使用。对话日志恢复、记忆写入、快照发布、队列确认和回滚在工作线程串行执行。调用 `startDreaming` 的线程会等待日志恢复与初始化完成。模型推理期间，工作线程仍能接收写入。

[DreamProvider](../Desktop/src/dream/dreamProvider.cpp) 把请求异步交给创建 GlobalContext 的线程。实际 Provider、网络、鉴权和流式请求都在该线程运行。后台 Agent 只接收最终结果。扩展 Dream 工具时，避免跨线程直接访问窗口、网络对象或前台 Session。

| 并发入口 | 完成结果 | 条件 |
| --- | --- | --- |
| `global.dream.submitNote(note)` | `QFuture<MemoryNote>` 返回带序号的笔记 | 可在绑定模型前调用，需要有效的来源证据 |
| `global.dream.submitRecord(record)` | `QFuture<void>` 确认经历入队 | 启动后可用，经历需要有效的 Session、Agent 和消息 ID |
| `global.dream.submitForget(id, access)` | `QFuture<bool>` 返回是否匹配 | 可在绑定模型前调用，传入调用方的访问上下文副本 |
| `global.dream.rollback(revision)` | `QFuture<std::uint64_t>` 返回恢复的版本号 | 需要持久化目录，重放在恢复后继续 |

提交参数按值传递。不同线程可同时提交，写入顺序以工作线程实际处理顺序为准。Future 成功表示相应存储操作已完成，模型可能仍在整理。写入异常通过 Future 返回。UI 在线程所属的 QObject 上接收完成通知，避免阻塞等待。依赖前一次提交的读取应在提交成功后发起。宿主在提交和回调期间须保持全局上下文有效。

`memory_remember` 和 `memory_forget` 会等写入完成后再向发起 Agent 回报结果。普通前台 Run 则在提交经历后继续结束，写入失败会记录警告。只有 Dream 能访问这份记忆库的写接口和对话队列，生产者统一通过上表入口提交。

## 一次触发如何完成

### 1. 收集输入

[Agent::finishRun](../Desktop/src/agent/agent.cpp) 在 Dream 已启动、Run 启动和结束时都允许记录、历史起点有效且完成原因为 `Completed` 时，复制从本次用户输入到最终回复的消息。主 Agent 和子 Agent 各自记录。失败、取消或因长度限制终止的 Run 不自动入队。恢复未完成的 Run 时使用快照中的 `run_history_start`，旧快照缺少起点时跳过该次记录。

入队前先校验 Session 和 Agent UUID、非空消息列表以及列表内每个消息 UUID 的有效性和唯一性。校验失败通过 Future 返回异常，不分配序号、不写日志、不唤醒 Dream。日志恢复遇到这些错误也会报错。

每条经历携带递增的 `sequence`、`sessionId`、`agentId`、带 `messageId` 的消息及 Run 开始时的工作目录。异步工具启动确认只表示已派发。实际结果经 `wait` 或 `yield` 消费后，才会出现在相应 Run 的历史中。后台任务完成本身不会单独生成一条经历。

显式笔记走独立路径。`memory_remember` 通过 [ToolContext](../Desktop/src/tool/toolContext.hpp) 记录发起调用的 Session、Agent 和触发工具的 Assistant 消息 UUID。写入 `notes/inbox.jsonl` 后即可唤醒后台，无需等前台 Run 结束。因此一次聊天里的笔记和最终对话可能分两批处理。

### 2. 固定批次

[RecordQueue](../Desktop/src/dream/recordQueue.cpp) 使用 `pending` 和 `active` 两个缓冲区。生产者只追加到 `pending`，从空变为非空时在锁外发出 `available`。只有 DreamJob 调用 `acquire()` 和 `commit()`。当 `active` 为空时，队列交换两个缓冲区，随后可在不持有队列锁的情况下读取批次，借用的引用只在提交前有效。

`available`、`noteAppended`、启动检查及重试计时器都进入 `pump()`。已有工作副本或正处于退避期时直接返回。没有经历和待处理笔记时不发起请求。有输入时固定当前快照、未消费笔记与屏蔽集合，再建立 [DreamWorkspace](../Desktop/src/dream/dreamWorkspace.cpp)。整理期间到达的新数据留待后续处理，发布成功后主动再检查一次队列。

例如，第一条经历正在整理时又来了第二、三条。第一批成功后仅把对话游标推进到 1，随后第二、三条可一起进入下一批。即使处理中收到过多次通知，也不会并行启动第二个整理任务。

### 3. 构造草稿与模型输入

每批从已发布快照复制草稿，移除自动目录，先把显式笔记转成页面，保留类型、标签、证据及来源笔记编号，默认置顶。标题经空白规范化、大小写折叠后相同且正文完全一致时，复用原页面并合并元数据。语义近似的内容仍需模型判断。

后台按经历在前、笔记在后的顺序分页。模型声明上下文窗口时，取窗口数值的一半并限制在 512 到 32,768 之间，未知时取 16,384。这里按 **UTF-8 字节** 切分输入片段，保持字符完整，未精确计算整份请求的 Token 数。长记录可跨页，每页结束后调用 `resetContext()` 清空后台 Agent 的短期历史，保留本批草稿。

模型收到的页面是 JSON 字符串数组。`source` 是**当前推理页从 0 开始的片段下标**，与 `record_list` 的批内记录下标、日志序号和笔记编号分别使用。经历生成的条目以该 Run 最后一条消息为证据，统一归入全局记忆。笔记保留原始证据。

### 4. 整理 Wiki

[工具目录](../Desktop/src/tool/tool_reg.cpp) 通过 C++26 反射组合。调用仍遵循 `ToolContext → Agent → session → GlobalContext`。具体参数及分页约定见 [Dream 工具](development.md#dream-工具)。

| 调用方 | 工具 | 操作范围 |
| --- | --- | --- |
| 前后台共用 | `memory_search`、`memory_read` | 前台查正式库与待整理笔记，后台查本批草稿与固定输入 |
| 仅前台 | `memory_remember`、`memory_forget` | 追加笔记或屏蔽可见内容 |
| 仅后台 | `record_list`、`record_read`、`inbox_list` | 查看本批经历和笔记 |
| 仅后台 | `memory_list`、`memory_create`、`memory_update`、`memory_delete` | 列出、创建、编辑、删除或合并草稿页 |

支持工具的模型使用 `dreamTools()`。无工具模型直接用 JSON 提取经验。两条路径都要求每页以 `Completed` 结束并返回带 `entries` 数组的 JSON 对象。模型支持结构化输出时请求 `JsonObject`。例如，下面的结果从本页第一个片段提取一条 `Experience`。

```json
{"entries":[{"source":0,"title":"构建排查","content":"切换编译器后检查 CMake 缓存。"}]}
```

已通过工具写入的条目不用重复返回。`{"entries":[]}` 表示无需追加，已有草稿编辑和预先转换的笔记仍可发布。无效来源、空标题或空正文会使该页的最终结果校验失败。

合并时先用 `memory_update` 把需要保留的正文写入目标页，再用 `memory_delete` 的 `merge_into` 合并页面。C++ 转移证据、标签、来源编号和关联，将源页面 ID 及其曾经合并的页面 ID 一并记入目标页的 `merged_ids`，重定向 `[[pages/id]]` 和旧式 `[[id]]` 链接。直接删除会移除指向该页的链接。特殊页 `@core` 只允许编辑正文。[Wiki 索引](../Desktop/src/memory/wiki.hpp) 自动补充有效关联，并在 `<!-- LyraLab:wiki-index -->` 后生成最多 4096 字节的用户级目录。

### 5. 发布与确认

1. 全部页面成功后，`DreamWorkspace::finish()` 生成候选快照。仅处理笔记时不推进对话游标，反之亦然。
2. DreamJob 在专用工作线程调用 [MemoryStore::publishDream()](../Desktop/src/memory/memoryStore.cpp)。存储层校验条目、证据和基础快照，在状态锁外暂存版本目录。未变化的正文优先硬链接到上一版，失败时单独写入。
3. 提交时重新检查快照和屏蔽状态。持久化模式安装版本目录，再通过 `QSaveFile` 切换 `current.json`。版本与两条进度一起生效。前台通过共享只读快照访问已发布版本，模型没有直接发布、回滚或推进进度的工具。
4. 发布成功后立即以批次末尾序号调用 `commit()`，释放工作副本，重置退避时间并再次调用 `pump()`。发布前不会确认队列。

## 前台如何使用记忆

通过 `global.dream.memory()` 或工具内的 `context.memory()` 借用 [MemoryView](../Desktop/src/memory/memoryStore.hpp)。只读视图提供 `activeSnapshot()`、`pinContext()`、`readEntry()`、`readNote()` 和 `search()`。视图的生命周期受 GlobalContext 限制。需要跨越该生命周期时，保留返回的只读快照或数据副本。

[Agent::startRun()](../Desktop/src/agent/agent.cpp) 在新运行或恢复运行时固定 `PinnedMemoryContext`。同一 Run 后续轮次沿用这份自动注入内容。恢复会重新读取当时可用的记忆版本。显式检索工具读取调用时的正式库，可能早于下一次自动注入看到更新。

[ContextBuilder](../Desktop/src/agent/contextBuilder.hpp) 在已有 System 和 Developer 消息之后、对话之前插入一条临时 Developer 消息。内容依次包含核心记忆、可见置顶页和近期未整理笔记。内层正文最多 200 行、25,600 字节，截断时提示按需检索。没有内容时不插入。注入内容不写回 History，不进入下一批经历。

**当前所有记忆均为全局共享。** 新笔记、自动提取的页面和读取的旧版本统一使用 `global`，内部沿用 `MemoryScope::User`，作用域 ID 为空。不同项目、目录、Agent 的会话可以读取、注入和遗忘同一份记忆。旧客户端提供的合法 `scope`、`scope_id` 参数只做兼容校验。工作目录仍作为经历元数据保留。

工具返回的笔记 ID 为 `notes/1`，页面 ID 为 `pages/build`，核心页仍用 `@core`。兼容旧式 `note-1` 与裸页面 ID。读取和遗忘时，`note-1` 始终指笔记，若页面同名则使用 `pages/note-1`。Wiki 链接只指页面，支持新旧两种形式。

页面类型包括偏好、事实、经验、流程、决策和关系。`memory_search` 支持关键词、种类和标签过滤，对条目和笔记分别返回评分最高的结果。默认各 10 条，上限各 50 条。返回的 `revision` 与搜索命中取自同一份快照，后台草稿返回其基础版本号。仅追加或屏蔽笔记不会递增版本号。需要只查已发布条目时传入 `include_inbox: false`。

## 持久化与恢复

```text
Memory/
├── .memory.lock             # MemoryStore 文件操作锁
├── current.json             # 当前版本指针与两条消费进度
├── records.jsonl            # 成功 Run 的明文日志
├── notes/inbox.jsonl        # 显式笔记日志
├── muted.json               # 屏蔽的条目 ID 和笔记编号
└── versions/
    └── rev-000001/
        ├── MEMORY.md        # 核心正文与导航
        ├── snapshot.json    # 该版本的消费进度
        ├── manifest.json    # 元数据、来源证据和关联
        └── pages/<id>.md    # UTF-8 Markdown 正文
```

一个目录只供一个 GlobalContext 写入。当前文件锁只覆盖单次操作。两个独立实例共用目录仍可能分配重复序号。首次打开旧库时会将根目录的 `inbox.jsonl` 移入 `notes/`。若新旧日志同时存在则报错，不覆盖任何一份。旧版本中 `entries/<id>.md` 仍可读取，新版本写入 `pages/<id>.md`。版本目录按只读处理，原地修改硬链接文件可能同时改变旧版本。正常发布保留最近 8 个版本。页面 ID 须匹配 `[A-Za-z0-9_-]{1,128}`。

- `record_watermark` 对应 `records.jsonl` 的 `sequence`，`watermark` 对应 `notes/inbox.jsonl` 的 `seq`。启动时分别恢复高于各自进度的输入。已发布但尚未在内存确认的批次可通过持久化进度跳过。
- [日志读写](../Desktop/src/memory/journal.hpp) 以换行标记一条完整记录。启动时从文件末尾分块读到消费位置，截掉未写完的尾行。读取范围内损坏的完整行或非递增序号会报错。内存仅保留待处理笔记，回滚或读取更早的笔记时可重读日志。
- 打开、重新加载和回滚时，非零版本必须有可读的 `MEMORY.md`、`manifest.json` 和清单引用的每个正文文件。当前格式还要求 `snapshot.json`。正常打开和重新加载时，版本的消费进度须与 `current.json` 一致。已有版本目录却缺少当前指针也会报错。校验失败保留原快照和当前指针。
- 若损坏的当前版本阻止启动，可在构造 `GlobalContext` 时传入第三个参数 `recoveryRevision`，例如 `lyra::GlobalContext global{lyra::desktop::ResourceManager{resourceDirectory}, memoryDirectory, 3};`。指定版本通过校验后会持久切换 `current.json`，下次正常启动应省略该参数。版本 0 表示从空快照重新处理日志。
- 异步回滚使用 `global.dream.rollback(revision)`，同步兼容入口 `global.rollbackMemory(revision)` 会等待回滚完成。两者仅支持持久化模式。它切换正式快照并恢复对应进度和待处理笔记，版本 0 表示空库。采用 `entries/` 的旧版本缺少快照元数据时，运行中回滚沿用原笔记进度，对话进度回到 0。回滚成功后，已启动的 DreamJob 中止旧批次并丢弃迟到结果，随后按目标进度重读对话日志，包含期间新增的记录，自动继续整理。
- `memory_forget` 可屏蔽可见页面或未处理笔记。遗忘页面会一并屏蔽已知的 `source_notes` 和 `merged_ids`，清理导航和引用。回滚后仍应用屏蔽集。例如 A 合入 B、B 再合入 C，遗忘 C 后回滚也不会恢复 A 或 B。切换到包含已屏蔽来源的合并版本时，整个合并页都会隐藏。旧版本没有记录的合并关系无法追溯。
- 遗忘命中当前 Dream 批次固定的页面或笔记时，会取消旧推理、丢弃草稿和迟到的结果，保留未确认的经历，用仍可见的输入重新整理。仅遗忘批次固定后新增的笔记不会中断当前批次。已发给模型的内容无法撤回，前台 Run 已固定的注入内容保持不变。

## 可靠性与隐私边界

**单条输入足以唤醒，不保证每条输入只执行一次模型推理，也不保证一定生成新记忆。** 空结果可以合法推进进度。判断成功应查看已发布快照的相应游标，单独观察 `busy() == false` 无法区分空闲与等待重试。

| 情况 | 当前行为 |
| --- | --- |
| 重复通知或整理期间新增输入 | 一个 GlobalContext 同时只整理一个批次，成功后再检查积压 |
| 模型失败、取消、最终 JSON 无效或发布冲突 | 丢弃草稿，保留未确认经历，重建工作副本后重试。延迟从 1 秒翻倍，最高 60 秒 |
| 持续鉴权失败或某批数据反复失败 | 没有自动隔离或总次数上限，后续经历可能被阻塞 |
| 前台经历写入失败 | 撤销本次入队，Agent 记录警告并正常结束。该次经历可能缺失 |
| 进程重启或突然断电 | 持久化模式可恢复已写入且未消费的完整记录。日志只调用 `flush()`，没有断电持久性保证 |

磁盘原始记录和模型可见数据有不同边界。`records.jsonl` 保存序列化消息和工具载荷，附件为引用。推理页和 `record_read` 统一经过 [dreamMessage()](../Desktop/src/dream/recordQueue.cpp)，移除推理项、附件和 Provider 私有状态，工具参数改为 `{}`，每个工具结果最多保留 4096 字节 UTF-8 文本并在截断处加省略号。**正文、拒绝文本、工具结果和笔记仍可能含敏感内容，配置远程模型时这些内容可能离开本机。**

当前没有项目间记忆隔离。不同会话共用记忆库时，既有项目记忆也可能随其他会话发送给模型。记忆块提示模型将其视作背景资料，工具权限仍由宿主控制。已消费的日志和旧版本仍可能留在磁盘，屏蔽条目不等于擦除原文或阻止模型从其他经历再次提取同一事实。

## 验证与排查

```sh
cmake --build build
ctest --test-dir build --output-on-failure -R '^(record_queue|memory_store|tool_registry|agent_state|session_resume)$'
```

- [record_queue](../tests/record_queue.cpp) 检查无效输入拒绝、双缓冲、日志恢复和模型可见字段。[memory_store](../tests/memory_store.cpp) 使用模拟 Provider 验证多线程提交、退出前完成写入、流式请求、单条触发、仅笔记触发、批间隔离、失败重试、跨页发布、Wiki 编辑、跨页遗忘、合并后回滚、搜索版本一致性和损坏版本恢复。
- [tool_registry](../tests/tool_registry.cpp)、[agent_state](../tests/agent_state.cpp) 和 [session_resume](../tests/session_resume.cpp) 覆盖角色工具、运行边界与快照恢复。模拟测试不验证真实模型的事实提取质量。
- 未触发时先确认 `startDreaming()` 已执行、Qt 事件循环在运行、`recordRuns` 开启且 Run 正常结束。再对比日志末尾编号与两个游标，检查写入警告、Provider 错误和退避状态。能查到页面但没有注入时，检查置顶状态、正文预算和当前 Run 固定的版本。

## TODO

以下为后续建议，按优先顺序排列。当前单条触发路径可以独立使用。

### 可靠性与数据控制

- [ ] 评估记忆目录的生命周期独占锁，覆盖同一进程创建多个 GlobalContext 和多个进程共用目录的情况。
- [ ] 为入队失败提供可观察的错误和补写路径。用磁盘满、只读目录和进程中断测试验证不会静默跳过输入。
- [ ] 区分临时错误与永久错误，增加重试预算、暂停、人工重试和问题批次隔离。验证坏批次不会长期阻塞后续记录。
- [ ] 覆盖发布目录就绪、切换指针、确认队列之间的崩溃窗口。评估断电同步策略。
- [ ] 增加原始日志保留期限、压缩与彻底删除流程。验证遗忘后重启、回滚和重新整理时不会从保留的来源恢复已删除内容。
- [ ] 恢复工作区、项目和 Agent 的记忆隔离，明确旧全局记忆的迁移规则，在发送模型请求前增加敏感数据过滤和按作用域拆批。验证私有工作区信息不会写入其他作用域或全局核心记忆。

### 桌面接入与调度

- [ ] 在桌面应用中接入持久化 GlobalContext、前台 Session 和整理模型配置，提供记录开关、远程发送说明及手动整理入口。
- [ ] 在现有事件唤醒机制上增加可选的空闲整理、定时整理、批量阈值、前台优先和每日 Token 预算。保留立即触发模式。
- [ ] 展示待处理数量、两条进度、最近失败原因、用量与版本差异。支持查看来源、审核冲突和回滚，明确区分逻辑遗忘与彻底删除。

### 记忆质量与扩展

- [ ] 让自动提取的证据指向实际支持结论的消息，区分用户纠正、临时要求与长期偏好。为冲突、过期信息和重复提取建立评测集。
- [ ] 评估关键词、关联链接与向量检索的召回率及成本，再决定是否加入语义索引或并行分析。保留单一发布入口。
- [ ] 验证从重复成功经历提取 `Procedure` 的质量。候选 Skill 经过测试与权限审核后再启用。

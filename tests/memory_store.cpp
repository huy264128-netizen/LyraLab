#include "agent/types/providerTypes.hpp"
#include "memory/memoryStore.hpp"
#include "tool/toolContext.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPromise>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>

using namespace lyra;
using namespace lyra::desktop;

namespace {

template <class T>
concept HasRecords = requires(T &owner) { owner.records; };
template <class T>
concept HasStore = requires(T &owner) { owner.memory; };
template <class T>
concept CanWriteNote = requires(T &view) { view.appendNote(MemoryNote{}); };
static_assert(!HasRecords<GlobalContext> && !HasStore<GlobalContext>);
static_assert(std::same_as<decltype(std::declval<ToolContext &>().memory()),
                           const MemoryView &>);
static_assert(!CanWriteNote<MemoryView> &&
              !std::is_copy_constructible_v<MemoryStore>);

void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

template <typename Predicate> void waitFor(Predicate ready) {
  QElapsedTimer timer;
  timer.start();
  while (!ready() && timer.elapsed() < 3000) {
    QCoreApplication::processEvents();
    QThread::msleep(1);
  }
  check(ready(), "Timed out waiting for agent");
}

struct TestProvider final : Provider {
  TestProvider() {
    generate = [](const Provider &self, const ModelSpec &,
                  const LLMRequest &request, lyra::GlobalContext &) {
      return static_cast<const TestProvider &>(self).onGenerate(request);
    };
  }

  QFuture<LLMOutput> onGenerate(const LLMRequest &request) const {
    check(QThread::currentThread() == QCoreApplication::instance()->thread(),
          "Provider invoked outside its owner thread");
    check(!promise, "Overlapping model requests");
    requests.push_back(request);
    promise = std::make_unique<QPromise<LLMOutput>>();
    promise->start();
    return promise->future();
  }

  void finish(LLMOutput output) {
    check(static_cast<bool>(promise), "No pending model request");
    promise->addResult(std::move(output));
    promise->finish();
    promise.reset();
  }

  mutable std::vector<LLMRequest> requests;
  mutable std::unique_ptr<QPromise<LLMOutput>> promise;
};

LLMOutput toolOutput(std::vector<ToolCall> calls) {
  LLMOutput output;
  output.toolCalls = calls;
  for (auto &call : calls)
    output.items.emplace_back(std::move(call));
  output.finishReason = FinishReason::ToolCall;
  return output;
}

LLMOutput answer(std::string text) {
  LLMOutput output;
  output.text = std::move(text);
  output.items.emplace_back(output.text);
  output.finishReason = FinishReason::Completed;
  return output;
}

QString jsonCompact(const QJsonObject &obj) {
  return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

QJsonObject parseResultJson(const RestoredToolResult &result) {
  return QJsonDocument::fromJson(
             QByteArray::fromStdString(
                 std::get<std::string>(result.content.front().data)))
      .object();
}

void testPureFilePersistenceAndSwap(const QString &memoryDir) {
  MemoryStore store(memoryDir);
  check(store.activeSnapshot()->revision == 0 &&
            store.activeSnapshot()->watermark == 0 &&
            store.activeSnapshot()->entries.empty(),
        "Fresh MemoryStore must start empty");
  check(store.pinContext("/workspace").formatInjectedContext().empty(),
        "Empty store must inject nothing");

  // Reject path-traversal and invalid entry IDs.
  for (const char *badId : {"", "../escape", "a/b", "has space"}) {
    MemorySnapshot bad = store.cloneSnapshot();
    bad.entries.push_back({.id = badId, .title = "Bad", .content = "Bad"});
    bool rejected = false;
    try {
      store.publishSnapshot(std::move(bad));
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    check(rejected, "Invalid memory ID should be rejected");
  }

  const MemoryEvidence ev{QUuid::createUuid(), QUuid::createUuid(),
                          QUuid::createUuid()};
  MemorySnapshot working = store.cloneSnapshot();
  working.recordWatermark = 7;
  working.coreMemory = "Prefer concise C++26 answers.";
  working.upsertEntry({.id = "build-gcc16",
                       .kind = MemoryKind::Procedure,
                       .scope = MemoryScope::Workspace,
                       .scopeId = "/workspace",
                       .title = "Build with GCC 16",
                       .content = "Use cmake -S . -B build -G Ninja.",
                       .tags = {"cmake", "gcc16"},
                       .related = {},
                       .evidence = {ev},
                       .createdAt = 100,
                       .updatedAt = 100,
                       .importance = 0.9,
                       .confidence = 0.95,
                       .pinned = true});
  working.upsertEntry({.id = "other-ws",
                       .kind = MemoryKind::Fact,
                       .scope = MemoryScope::Workspace,
                       .scopeId = "/other",
                       .title = "Other workspace note",
                       .content = "Shared across workspaces.",
                       .tags = {"workspace"},
                       .evidence = {ev},
                       .pinned = true});
  const auto rev1 = store.publishSnapshot(std::move(working));
  check(rev1 == 1, "First published snapshot should be rev 1");

  const QDir root(memoryDir);
  check(QFileInfo::exists(root.filePath("current.json")) &&
            QFileInfo::exists(root.filePath("versions/rev-000001/MEMORY.md")) &&
            QFileInfo::exists(
                root.filePath("versions/rev-000001/manifest.json")) &&
            QFileInfo::exists(
                root.filePath("versions/rev-000001/pages/build-gcc16.md")),
        "Pure-file snapshot layout missing expected files");

  // Pin RCU view on rev 1 before appending note and publishing rev 2.
  const auto pinnedRev1 = store.pinContext("/workspace");
  const auto injectedRev1 = pinnedRev1.formatInjectedContext();
  check(injectedRev1.find("Prefer concise C++26 answers.") !=
                std::string::npos &&
            injectedRev1.find("Build with GCC 16") != std::string::npos &&
            injectedRev1.contains("Other workspace note"),
        "Pinned context should include all global entries");

  const auto note1 =
      store.appendNote(MemoryNote{.kind = MemoryKind::Preference,
                                  .scope = MemoryScope::User,
                                  .title = "中文交流",
                                  .content = "默认使用中文回复。",
                                  .tags = {"language", "zh"},
                                  .evidence = ev});
  check(note1.seq == 1 && QFileInfo::exists(root.filePath("notes/inbox.jsonl")),
        "Appended note should persist to inbox.jsonl");

  // Publishing rev 2 with watermark still 0 keeps note 1 visible in inbox.
  MemorySnapshot working2 = store.cloneSnapshot();
  working2.recordWatermark = 23;
  auto competing = working2;
  working2.coreMemory = "Updated core memory v2.";
  working2.upsertEntry({.id = "build-gcc16",
                        .kind = MemoryKind::Procedure,
                        .scope = MemoryScope::Workspace,
                        .scopeId = "/workspace",
                        .title = "Build with GCC 16 v2",
                        .content = "Run ctest after ninja build.",
                        .tags = {"cmake", "ctest"},
                        .evidence = {ev},
                        .importance = 0.9,
                        .confidence = 1.0,
                        .pinned = true});
  const auto rev2 = store.publishIfCurrent(std::move(working2));
  check(rev2 == 2, "Second published snapshot should be rev 2");
  bool staleRejected = false;
  try {
    store.publishIfCurrent(std::move(competing));
  } catch (const std::runtime_error &) {
    staleRejected = true;
  }
  check(staleRejected && store.activeSnapshot()->revision == rev2 &&
            !QFileInfo::exists(root.filePath("versions/rev-000003")),
        "Conditional publication must reject stale revisions without writing");

  // Older pinned context remains frozen on rev 1 without note 1.
  check(pinnedRev1.snapshot->revision == 1 &&
            pinnedRev1.snapshot->coreMemory == "Prefer concise C++26 answers.",
        "RCU pinned context mutated after atomic swap");
  const auto pinnedRev2 = store.pinContext("/workspace");
  check(pinnedRev2.snapshot->revision == 2 &&
            pinnedRev2.pendingNotes.size() == 1 &&
            pinnedRev2.pendingNotes.front().seq == 1,
        "Foreground note above watermark must remain visible after swap");

  // Chinese search should find note 1.
  const auto zhSearch = store.search(MemoryQuery{.text = "中文 ctest"});
  check(zhSearch.entries.size() == 1 &&
            zhSearch.entries.front().entry.id == "build-gcc16" &&
            zhSearch.notes.size() == 1 && zhSearch.notes.front().note.seq == 1,
        "Case-folded Unicode/CJK search failed");

  // Reload into a fresh MemoryStore instance.
  MemoryStore reloaded(memoryDir);
  check(reloaded.activeSnapshot()->revision == 2 &&
            reloaded.activeSnapshot()->entries.size() == 2 &&
            reloaded.activeSnapshot()->recordWatermark == 23 &&
            reloaded.pendingNotes(0).size() == 1 &&
            reloaded.readEntry("build-gcc16")->title == "Build with GCC 16 v2",
        "Reloaded MemoryStore lost persisted state");

  // Advance watermark past note 1 so inbox item is consumed.
  MemorySnapshot consumed = reloaded.cloneSnapshot();
  consumed.watermark = 1;
  const auto rev3 = reloaded.publishSnapshot(std::move(consumed));
  check(rev3 == 3 && reloaded.pendingNotes(1).empty() &&
            !reloaded.readNote(1).has_value(),
        "Consumed note should no longer appear as pending");

  // Forget + anti-resurrection from stale working copy.
  MemorySnapshot staleCopy = reloaded.cloneSnapshot();
  check(reloaded.forget("build-gcc16") &&
            !reloaded.readEntry("build-gcc16").has_value() &&
            QFileInfo::exists(root.filePath("muted.json")),
        "Forgotten entry must disappear immediately and persist muted.json");
  const auto rev4 = reloaded.publishSnapshot(std::move(staleCopy));
  check(rev4 == 4 && !reloaded.readEntry("build-gcc16").has_value() &&
            !reloaded.activeSnapshot()->findEntry("build-gcc16"),
        "Forgotten entry resurrected from stale snapshot");

  // Rollback to rev 1 and publish again without revision collision.
  const auto rolled = reloaded.rollbackToRevision(rev1);
  check(rolled == rev1 &&
            reloaded.activeSnapshot()->coreMemory ==
                "Prefer concise C++26 answers." &&
            !reloaded.readEntry("build-gcc16").has_value(),
        "Rollback should restore rev 1 while keeping muted filter");
  check(reloaded.activeSnapshot()->watermark == 0 &&
            reloaded.activeSnapshot()->recordWatermark == 7 &&
            reloaded.readNote(1),
        "Rollback must make notes consumed by later revisions pending again");
  reloaded.reload();
  check(reloaded.readNote(1).has_value() &&
            reloaded.activeSnapshot()->recordWatermark == 7,
        "Rollback lost the restored watermark on reload");
  MemorySnapshot afterRollback = reloaded.cloneSnapshot();
  afterRollback.coreMemory = "Post-rollback rev.";
  const auto rev5 = reloaded.publishSnapshot(std::move(afterRollback));
  check(rev5 == 5, "Revision after rollback must remain strictly monotonic");

  // Forget persists across reload.
  MemoryStore afterForgetReload(memoryDir);
  check(!afterForgetReload.readEntry("build-gcc16").has_value() &&
            afterForgetReload.activeSnapshot()->revision == 5,
        "Muted state or active revision lost across reload");

  // Budget truncation (200 lines / 25 KiB).
  MemorySnapshot big = afterForgetReload.cloneSnapshot();
  big.coreMemory.clear();
  for (int i = 0; i < 260; ++i)
    big.coreMemory += "Line " + std::to_string(i) + "\n";
  afterForgetReload.publishSnapshot(std::move(big));
  const auto truncated =
      afterForgetReload.pinContext("/workspace").formatInjectedContext();
  auto checkBudget = [](const std::string &context) {
    constexpr std::string_view start = "\n<memory_context>\n";
    const auto begin = context.find(start);
    const auto end = context.rfind("\n</memory_context>");
    check(begin != std::string::npos && end != std::string::npos &&
              end > begin + start.size(),
          "Missing memory block");
    const auto body = std::string_view(context).substr(
        begin + start.size(), end - begin - start.size());
    check(body.contains("truncated") && body.size() <= 25600 &&
              std::ranges::count(body, '\n') < 200 &&
              QByteArrayView(body.data(), body.size()).isValidUtf8(),
          "Truncated memory must fit the line and UTF-8 byte budgets");
  };
  checkBudget(truncated);
  auto longLine = afterForgetReload.cloneSnapshot();
  longLine.coreMemory.clear();
  for (int i = 0; i < 9000; ++i)
    longLine.coreMemory += "字";
  afterForgetReload.publishSnapshot(std::move(longLine));
  const auto utf8Context =
      afterForgetReload.pinContext("/workspace").formatInjectedContext();
  checkBudget(utf8Context);
  check(utf8Context.contains("字"),
        "Truncation discarded the entire long line");
}

void testReflectionHook() {
  MemoryStore store;
  const MemoryEvidence ev{QUuid::createUuid(), QUuid::createUuid(),
                          QUuid::createUuid()};
  store.appendNote(MemoryNote{
      .title = "Hook test", .content = "Verify hook dispatch", .evidence = ev});

  using SearchFn =
      MemorySearchResult(const MemoryStoreImpl &, const MemoryQuery &);
  static bool hookCalled = false;
  check(MemoryStore::reflection_info.replace_method<SearchFn>(
            "search",
            +[](const MemoryStoreImpl &impl, const MemoryQuery &query) {
              hookCalled = true;
              return impl.search(query);
            }),
        "Unable to install MemoryStore::search hook");
  const auto res = store.search(MemoryQuery{.text = "Hook"});
  check(MemoryStore::reflection_info.restore_method<SearchFn>("search") &&
            hookCalled && res.notes.size() == 1,
        "MemoryStore::search did not dispatch through MaoTL hook");
}

void testTopK() {
  MemoryStore store;
  MemorySnapshot data;
  auto uid = QUuid::createUuid();
  for (int i = 0; i < 100; ++i) {
    data.entries.push_back({.id = "item" + std::to_string(i),
                            .title = "match",
                            .content = "old",
                            .updatedAt = i / 2});
    store.appendNote(MemoryNote{
        .title = "match", .content = "note", .evidence = {uid, uid, uid}});
  }
  store.publishSnapshot(std::move(data));
  auto best = store.search(MemoryQuery{.text = "MATCH", .limit = 2});
  check(best.entries.size() == 2 && best.entries[0].entry.id == "item98" &&
            best.entries[1].entry.id == "item99" && best.notes.size() == 2 &&
            best.notes[0].note.seq == 100 && best.notes[1].note.seq == 99,
        "Top K order or size changed");
  auto updated = store.cloneSnapshot();
  updated.entries[98].content = "new";
  store.publishSnapshot(std::move(updated));
  check(store.search(MemoryQuery{.text = "new"}).entries.size() == 1 &&
            store.search(MemoryQuery{.limit = 0}).entries.empty(),
        "Stale search index");
  auto consumed = store.cloneSnapshot();
  consumed.watermark = 100;
  consumed.entries.front().sourceNotes = {101};
  bool rejected = false;
  try {
    store.publishSnapshot(consumed);
  } catch (const std::invalid_argument &) {
    rejected = true;
  }
  check(rejected, "Accepted a reference to a future source note");
  consumed.entries.front().sourceNotes = {1};
  store.publishSnapshot(std::move(consumed));
  check(store.pendingNotes(0).empty(),
        "In-memory store retained consumed notes");
}
void testGlobalMemoryAndRecovery(const QDir &root) {
  auto directory = root.filePath("recovery");
  QFile file(QDir(directory).filePath("notes/inbox.jsonl"));
  {
    MemoryStore store(directory);
    MemorySnapshot snap;
    auto add = [&](std::string id, MemoryScope scope, std::string owner) {
      snap.entries.push_back({.id = id,
                              .scope = scope,
                              .scopeId = owner,
                              .title = id,
                              .content = "private",
                              .pinned = true});
    };
    add("note-1", MemoryScope::User, "");
    add("foreign", MemoryScope::Workspace, "/B");
    add("mine", MemoryScope::Workspace, "/A");
    add("agent", MemoryScope::Agent, "agent-owner");
    add("project", MemoryScope::Project, "p");
    add("wrongProject", MemoryScope::Project, "q");
    add("wrongAgent", MemoryScope::Agent, "other");
    store.publishSnapshot(std::move(snap));
    auto changed = store.cloneSnapshot();
    changed.entries.at(1).content = "new";
    store.publishIfCurrent(changed);
    auto path = [&](int rev, const QString &id) {
      return QFileInfo(QDir(directory).filePath(
                           QStringLiteral("versions/rev-%1/pages/%2.md")
                               .arg(rev, 6, 10, QLatin1Char('0'))
                               .arg(id)))
          .filesystemFilePath();
    };
    std::error_code ec;
    auto probe = root.filePath("link-test");
    std::filesystem::create_hard_link(
        path(1, "mine"), QFileInfo(probe).filesystemFilePath(), ec);
    if (!ec)
      check(std::filesystem::equivalent(path(1, "mine"), path(2, "mine")),
            "Unmodified body rewritten");
    check(
        !std::filesystem::equivalent(path(1, "foreign"), path(2, "foreign")) &&
            store.readEntry("foreign")->content == "new",
        "Edited page reused old inode");
    store.rollbackToRevision(1);
    check(store.readEntry("foreign")->content == "private",
          "Revision body mutated");
    auto pin = store.pinContext("");
    const auto visible = pin.formatInjectedContext();
    check(visible.contains("[pages/agent]") &&
              visible.contains("[pages/project]") &&
              visible.contains("[pages/mine]") &&
              visible.contains("[pages/wrongProject]") &&
              visible.contains("[pages/foreign]") &&
              visible.contains("[pages/note-1]"),
          "Global injection omitted a legacy scope");
    check(!store.forget("note-1"), "Forgot nonexistent note");
    QFile legacyMuted(QDir(directory).filePath("muted.json"));
    check(legacyMuted.open(QIODevice::WriteOnly) &&
              legacyMuted.write(R"({"note_seqs":["1"]})") > 0,
          "Cannot create a legacy future mute");
    legacyMuted.close();
  }
  auto invoke = [](ToolContext &ctx, std::string name, std::string args) {
    auto &tools = ctx.agent.tools();
    auto found = std::ranges::find_if(
        tools, [&](auto &t) { return t.wrapped_object().tool == name; });
    check(found != tools.end(), "Missing memory tool");
    std::optional<ToolResult> result;
    auto tool = *found;
    tool.execute_tool(
        ToolCall{"id", name, args},
        ToolOutputCallback{[&](ToolResult r) { result = std::move(r); }}, ctx);
    waitFor([&] { return result.has_value(); });
    return std::move(*result);
  };
  MemoryNote note;
  {
    GlobalContext global{ResourceManager{root.filePath("res")}, directory};
    const auto &store = global.dream.memory();
    session chat(global, chatTools(), QUuid::createUuid(),
                 SessionContext{.workingDirectory = "/A", .projectId = "p"});
    ToolContext ctx{chat.mainAgent()};
    check(!invoke(ctx, "memory_read", R"({"id":"foreign"})").isError,
          "Legacy bare page ID not readable");
    // Force the revision to change precisely between tool entry and search.
    using Search =
        MemorySearchResult(const MemoryStoreImpl &, const MemoryQuery &);
    static GlobalContext *owner;
    owner = &global;
    check(MemoryStore::reflection_info.replace_method<Search>(
              "search",
              +[](const MemoryStoreImpl &store, const MemoryQuery &query) {
                owner->rollbackMemory(2);
                auto hits = store.search(query);
                owner->rollbackMemory(1);
                return hits;
              }),
          "Cannot install revision change hook");
    auto result = invoke(ctx, "memory_search", "{}");
    check(MemoryStore::reflection_info.restore_method<Search>("search"),
          "Cannot restore search");
    owner = nullptr;
    const auto &json = std::get<std::string>(result.content.front().data);
    check(!result.isError && json.contains(R"("revision":"2")") &&
              json.contains(R"("preview":"new")") &&
              json.contains("pages/foreign") && json.contains("pages/mine") &&
              json.contains("pages/note-1"),
          "Search returned mismatched revision, preview or qualified page IDs");
    note =
        global.dream
            .submitNote(MemoryNote{.title = "test",
                                   .content = "recover",
                                   .evidence = {ctx.sessionId(), ctx.agentId(),
                                                QUuid::createUuid()}})
            .result();
    check(store.readNote(1).has_value(), "A future note was muted");
    auto readText = [&](const std::string &args) {
      auto r = invoke(ctx, "memory_read", args);
      check(!r.isError, "Cannot read qualified memory ID");
      return std::get<std::string>(r.content.front().data);
    };
    check(readText(R"({"id":"notes/1"})").contains("recover") &&
              readText(R"({"id":"note-1"})").contains("notes/1") &&
              readText(R"({"id":"pages/note-1"})").contains("private"),
          "Page and note IDs collided");
    check(!invoke(ctx, "memory_forget", R"({"id":"pages/note-1"})").isError &&
              !store.readEntry("note-1") && store.readNote(1),
          "Page forget also hid the note");
    check(invoke(ctx, "memory_read", R"({"id":"pages/../mine"})").isError &&
              invoke(ctx, "memory_forget", R"({"id":"notes/01"})").isError,
          "Malformed ID accepted");
  }
  {
    const auto oldPath = QDir(directory).filePath("inbox.jsonl");
    check(QFile::rename(file.fileName(), oldPath), "Cannot stage legacy inbox");
    MemoryStore store(directory);
    check(store.readNote(1) && file.exists() && !QFileInfo::exists(oldPath) &&
              !store.readEntry("pages/note-1"),
          "Legacy inbox migration failed");
    const auto size = file.size();
    check(file.open(QIODevice::Append) && file.write("{broken") == 7,
          "Cannot simulate torn inbox");
    file.close();
    store.reload();
    check(file.size() == size && store.readNote(1),
          "Lost intact record during recovery");
    auto original = store.cloneSnapshot();
    auto advanced = original;
    advanced.watermark = note.seq;
    store.publishSnapshot(std::move(advanced));
    check(!store.readNote(note.seq) && store.pendingNotes(0).size() == 1,
          "Cannot reload consumed notes from journal");
    store.publishSnapshot(std::move(original));
    check(store.readNote(note.seq).has_value(),
          "Moving the watermark back lost notes");
    RecordBatch records;
    DreamWorkspace draft(
        DreamWorkspaceImpl::Init{store.pinContext(""), records});
    auto id = draft.notePages().front();
    store.publishDream(draft.finish(), draft.input());
    store.reload();
    check(store.forget(id), "Cannot forget staged page");
    store.rollbackToRevision(1);
    store.reload();
    check(!store.readNote(note.seq) &&
              store.pinContext("").pendingNotes.empty(),
          "Rollback resurrected forgotten note");
  }
  {
    GlobalContext global{ResourceManager{root.filePath("res")}, directory};
    const auto &store = global.dream.memory();
    session chat(global, chatTools(), QUuid::createUuid(),
                 SessionContext{.workingDirectory = "/A", .projectId = "p"});
    ToolContext ctx{chat.mainAgent()};
    check(
        !invoke(ctx, "memory_remember",
                R"({"title":"scoped","content":"private","scope":"workspace"})")
             .isError,
        "Cannot record workspace note");
    chat.context().workingDirectory = "/B";
    auto read = invoke(ctx, "memory_read", R"({"id":"note-2"})");
    auto search = invoke(ctx, "memory_search", R"({"query":"scoped"})");
    auto forget = invoke(ctx, "memory_forget", R"({"id":"note-2"})");
    check(!read.isError && !search.isError && !forget.isError &&
              std::get<std::string>(search.content.front().data)
                  .contains("notes/2") &&
              !store.readNote(2),
          "Another workspace could not access a global note");
  }
  check(file.open(QIODevice::Append) && file.write("broken\n") == 7,
        "Cannot simulate corrupt inbox");
  file.close();
  bool rejected = false;
  try {
    MemoryStore corrupt(directory);
  } catch (const std::exception &) {
    rejected = true;
  }
  check(rejected, "Corrupt committed inbox record ignored");
}

void testAgentAndToolsIntegration(const QString &resourceDir,
                                  const QString &memoryDir) {
  {
    MemorySnapshot initial;
    initial.coreMemory = "Core that should be skipped when injectMemory=false.";
    MemoryStore{memoryDir}.publishSnapshot(std::move(initial));
  }
  GlobalContext global{ResourceManager{resourceDir}, memoryDir};
  global.rollbackMemory(0);
  TestProvider provider;
  ModelSpec model{"test-model", QStringLiteral("Test"), provider};
  model.capabilities.tools = true;

  // Session 1 records a note, searches it, reads it, and verifies pinned
  // context stays stable across rounds without mutating History.
  session firstSession(global, chatTools(), QUuid::createUuid(),
                       SessionContext{.workingDirectory = "/repo"});
  auto &firstAgent = firstSession.mainAgent();
  firstAgent.setModel(model);

  check(firstAgent.submit(
            AgentInput{{Role::User, {{std::string("Remember build")}}}, {}}),
        "First session submit rejected");
  check(provider.requests.size() == 1 &&
            provider.requests.back().input.messages.size() == 1,
        "Empty MemoryStore should not inject a developer message");
  // Changes during a run must not retarget queued tools or subsequent rounds.
  firstSession.context().workingDirectory = "/another-repo";

  provider.finish(
      toolOutput({{"c1", "memory_remember",
                   jsonCompact({{"title", "Use Ninja"},
                                {"content", "Always build LyraLab with Ninja."},
                                {"kind", "preference"},
                                {"scope", "workspace"},
                                {"tags", QJsonArray{"build", "ninja"}}})
                       .toStdString()}}));
  waitFor([&] { return provider.requests.size() == 2; });
  const auto assistantMsgId =
      firstAgent.historyView().storedInput().messages[1].messageId;
  const auto rememberRes = parseResultJson(std::get<RestoredToolResult>(
      firstAgent.historyView().storedInput().messages[2].items[0].data));
  check(rememberRes.value("status") == "recorded" &&
            rememberRes.value("note_id") == "notes/1",
        "memory_remember returned unexpected payload");

  // Mid-run ContextBuilder must stay pinned to the initial empty snapshot.
  check(provider.requests.back().input.messages.size() == 3 &&
            std::ranges::none_of(provider.requests.back().input.messages,
                                 [](const LLMMessage &msg) {
                                   return msg.role == Role::Developer;
                                 }),
        "New note unexpectedly drifted into the in-flight run context");

  // Check evidence UUIDs recorded on note-1.
  const auto savedNote = global.dream.memory().readNote(1);
  check(savedNote.has_value() && savedNote->scope == MemoryScope::User &&
            savedNote->scopeId.empty() &&
            savedNote->evidence.sessionId == firstSession.sessionId() &&
            savedNote->evidence.agentId == firstAgent.agentId() &&
            savedNote->evidence.messageId == assistantMsgId,
        "memory_remember lost provenance UUIDs or global scope");

  // Search and read in same run + verify invalid tool args return error.
  provider.finish(toolOutput(
      {{"c2", "memory_search",
        jsonCompact({{"query", "ninja"}, {"scope", "workspace"}})
            .toStdString()},
       {"c3", "memory_read", jsonCompact({{"id", "note-1"}}).toStdString()},
       {"c4", "memory_search",
        jsonCompact({{"kind", "invalid_kind"}}).toStdString()}}));
  waitFor([&] { return provider.requests.size() == 3; });
  const auto &toolBatchMsg =
      firstAgent.historyView().storedInput().messages.back();
  const auto searchRes =
      parseResultJson(std::get<RestoredToolResult>(toolBatchMsg.items[0].data));
  const auto readRes =
      parseResultJson(std::get<RestoredToolResult>(toolBatchMsg.items[1].data));
  const auto &badRes = std::get<RestoredToolResult>(toolBatchMsg.items[2].data);
  check(searchRes.value("pending_notes").toArray().size() == 1 &&
            readRes.value("note_id") == "notes/1" &&
            readRes.value("content") == "Always build LyraLab with Ninja." &&
            badRes.isError,
        "memory_search / memory_read / error handling failed");
  provider.finish(answer("Done remembering."));
  waitFor([&] { return firstAgent.state() == AgentStateKind::Idle; });

  // Session 2 in another workspace automatically receives injected memory
  // without mutating History.
  session secondSession(global, chatTools(), QUuid::createUuid(),
                        SessionContext{.workingDirectory = "/other"});
  auto &secondAgent = secondSession.mainAgent();
  secondAgent.setModel(model);
  check(secondAgent.submit(
            AgentInput{{Role::User, {{std::string("How do I build?")}}}, {}}),
        "Second session submit rejected");
  check(secondAgent.historyView().storedInput().messages.size() == 1,
        "Memory injection must not pollute History");
  const auto &secondReqMsgs = provider.requests.back().input.messages;
  check(secondReqMsgs.size() == 2 && secondReqMsgs[0].role == Role::Developer &&
            std::get<std::string>(secondReqMsgs[0].items[0].data)
                    .find("Always build LyraLab with Ninja.") !=
                std::string::npos,
        "Second session did not receive injected memory context");

  // Forget note-1 via tool.
  provider.finish(
      toolOutput({{"f1", "memory_forget",
                   jsonCompact({{"id", "notes/1"}}).toStdString()}}));
  waitFor([&] { return provider.requests.size() == 5; });
  const auto forgetRes = parseResultJson(std::get<RestoredToolResult>(
      secondAgent.historyView().storedInput().messages.back().items[0].data));
  check(forgetRes.value("status") == "forgotten" &&
            forgetRes.value("matched").toBool() &&
            !global.dream.memory().readNote(1).has_value(),
        "memory_forget did not hide note-1");
  provider.finish(answer("Forgotten."));
  waitFor([&] { return secondAgent.state() == AgentStateKind::Idle; });

  // Session 3 with injectMemory = false gets nothing.
  session thirdSession(
      global, chatTools(), QUuid::createUuid(),
      SessionContext{.workingDirectory = "/repo", .injectMemory = false});
  auto &thirdAgent = thirdSession.mainAgent();
  thirdAgent.setModel(model);
  global.rollbackMemory(1);
  check(
      thirdAgent.submit(AgentInput{{Role::User, {{std::string("Hello")}}}, {}}),
      "Third session submit rejected");
  check(provider.requests.back().input.messages.size() == 1,
        "SessionContext::injectMemory=false did not disable injection");
  provider.finish(toolOutput({{"c5", "memory_remember",
                               R"({"title":"Style","content":"Be brief."})"}}));
  waitFor([&] { return provider.requests.size() == 7; });
  const auto userNote = global.dream.memory().readNote(2);
  check(userNote && userNote->scope == MemoryScope::User &&
            userNote->scopeId.empty(),
        "Omitting scope should record a user note without a workspace ID");
  provider.finish(answer("Saved."));
  waitFor([&] { return thirdAgent.state() == AgentStateKind::Idle; });
}

void testDreamStream(const QDir &root) {
  struct Stream final : LLMStream {
    using LLMStream::LLMStream;
    void start() override { emit finished(answer(R"({"entries":[]})")); }
    void cancel() override { emit canceled(); }
    void appendInput(LLMInputItem) override {}
    void finishInput() override {}
  };
  Provider provider;
  provider.generate_stream = [](const Provider &source, const ModelSpec &model,
                                const LLMRequest &, QObject *parent,
                                GlobalContext &global) -> LLMStream * {
    check(QThread::currentThread() == global.network.thread() &&
              model.capabilities.streaming && &source == &model.Provider,
          "Stream used the wrong provider or thread");
    return new Stream(parent);
  };
  GlobalContext global{ResourceManager{root.filePath("stream-res")}};
  ModelSpec model{"dream", QStringLiteral("Dream"), provider};
  model.capabilities.streaming = true;
  global.startDreaming(model);
  global.dream
      .submitNote(
          MemoryNote{.title = "Streaming",
                     .content = "Complete",
                     .evidence = {QUuid::createUuid(), QUuid::createUuid(),
                                  QUuid::createUuid()}})
      .waitForFinished();
  waitFor([&] {
    return global.dream.memory().activeSnapshot()->watermark == 1 &&
           !global.dream.busy();
  });
}

void testDreamSubmissions(const QDir &root) {
  TestProvider provider;
  const auto path = root.filePath("concurrent");
  static std::atomic<QThread *> writer = nullptr;
  static std::atomic_bool wrongThread = false;
  static auto observe = [] {
    auto *current = QThread::currentThread();
    QThread *expected = nullptr;
    writer.compare_exchange_strong(expected, current);
    if (current != writer.load() ||
        current == QCoreApplication::instance()->thread())
      wrongThread = true;
  };
  using Append = MemoryNote(MemoryStoreImpl &, MemoryNote);
  using Push = void(RecordQueueImpl &, ToRecord);
  check(MemoryStore::reflection_info.replace_method<Append>(
            "appendNote",
            +[](MemoryStoreImpl &store, MemoryNote note) {
              observe();
              return store.appendNote(std::move(note));
            }) &&
            RecordQueue::reflection_info.replace_method<Push>(
                "push",
                +[](RecordQueueImpl &queue, ToRecord record) {
                  observe();
                  queue.push(std::move(record));
                }),
        "Unable to observe Dream writes");
  auto makeNote = [](int i) {
    return MemoryNote{.title = "Note " + std::to_string(i),
                      .content = "concurrent",
                      .evidence = {QUuid::createUuid(), QUuid::createUuid(),
                                   QUuid::createUuid()}};
  };
  constexpr int count = 12;
  QFuture<MemoryNote> last;
  {
    GlobalContext global{ResourceManager{root.filePath("concurrent-res")},
                         path};
    auto &dream = global.dream;
    bool inactiveRejected = false;
    try {
      dream.submitRecord(ToRecord{}).waitForFinished();
    } catch (const std::logic_error &) {
      inactiveRejected = true;
    }
    check(inactiveRejected, "Unstarted Dream accepted a record");

    // Race the first lazy launch without a provider or owner event loop.
    std::vector<std::future<MemoryNote>> writes;
    for (int i = 0; i < count; ++i)
      writes.push_back(std::async(std::launch::async, [&, i] {
        return dream.submitNote(makeNote(i)).result();
      }));
    std::set<std::uint64_t> seqs;
    for (auto &write : writes)
      seqs.insert(write.get().seq);
    check(!dream.started() && writer.load() && !wrongThread &&
              seqs.size() == count && *seqs.begin() == 1 &&
              *seqs.rbegin() == count,
          "Concurrent notes did not use one dedicated writer");
    bool rejected = false;
    try {
      dream.submitNote(MemoryNote{}).result();
    } catch (...) {
      rejected = true;
    }
    check(rejected && dream.submitForget("notes/1", MemoryAccess{}).result(),
          "Write error or forget result was lost");

    global.startDreaming(ModelSpec{"dream", QStringLiteral("Dream"), provider});
    waitFor([&] { return provider.promise != nullptr; });
    bool emptyRejected = false;
    try {
      dream
          .submitRecord(ToRecord{.sessionId = QUuid::createUuid(),
                                 .agentId = QUuid::createUuid()})
          .waitForFinished();
    } catch (const std::invalid_argument &) {
      emptyRejected = true;
    }
    check(emptyRejected, "Dream acknowledged an empty record");
    std::vector<std::future<void>> records;
    for (int i = 0; i < count; ++i)
      records.push_back(std::async(std::launch::async, [&, i] {
        dream
            .submitRecord(ToRecord{.sessionId = QUuid::createUuid(),
                                   .agentId = QUuid::createUuid(),
                                   .input = RestoredInput{{RestoredMessage{
                                       Role::User, {{std::to_string(i)}}}}}})
            .waitForFinished();
      }));
    for (auto &record : records)
      record.get();
    check(!wrongThread && provider.requests.size() == 1,
          "Concurrent record submission escaped the writer or overlapped "
          "inference");
    provider.finish(answer(R"({"entries":[]})"));
    waitFor([&] { return provider.requests.size() == 2; });
    provider.finish(answer(R"({"entries":[]})"));
    waitFor([&] {
      return !dream.busy() &&
             global.dream.memory().activeSnapshot()->recordWatermark == count;
    });
    check(global.dream.memory().activeSnapshot()->watermark == count &&
              global.dream.memory().activeSnapshot()->entries.size() ==
                  count - 1,
          "Concurrent note batch lost items or revived a forgotten note");

    // The owner must be able to shut down with a live request and queued
    // writes.
    dream.submitNote(makeNote(count)).waitForFinished();
    waitFor([&] { return provider.requests.size() == 3; });
    for (int i = 1; i <= count; ++i)
      last = dream.submitNote(makeNote(count + i));
  }
  check(MemoryStore::reflection_info.restore_method<Append>("appendNote") &&
            RecordQueue::reflection_info.restore_method<Push>("push"),
        "Unable to restore Dream write hooks");
  check(last.isFinished() && last.result().seq == 2 * count + 1 &&
            provider.usingRef == 0 && provider.promise->isCanceled() &&
            !wrongThread,
        "Shutdown lost queued submissions or retained a provider request");
  MemoryStore reopened(path);
  check(reopened.pendingNotes(count).size() == count + 1,
        "Queued writes did not survive shutdown");
}

void testDreamJob(const QDir &root) {
  TestProvider background, foreground;
  const auto directory = root.filePath("dream");
  ModelSpec dreamModel{"dream", QStringLiteral("Dream"), background};
  dreamModel.capabilities.tools = true;
  ModelSpec chatModel{"chat", QStringLiteral("Chat"), foreground};
  auto input = [](std::string text) {
    return AgentInput{{Role::User, {{std::move(text)}}}, {}};
  };
  auto page = [&](std::size_t i) {
    const auto &messages = background.requests.at(i).input.messages;
    check(messages.size() == 2 && messages.front().role == Role::Developer &&
              messages.back().role == Role::User,
          "Dream history was not cleared");
    return std::get<std::string>(messages.back().items.front().data);
  };
  {
    GlobalContext global{ResourceManager{root.filePath("resources")},
                         directory};
    session first(global), second(global);
    auto *executor = &global.dream;
    check(&first.global().dream == executor &&
              &second.global().dream == executor && !executor->started() &&
              !executor->busy(),
          "Sessions must share one dormant global executor");
    global.startDreaming(dreamModel);
    bool duplicateRejected = false;
    try {
      global.startDreaming(dreamModel);
    } catch (const std::logic_error &) {
      duplicateRejected = true;
    }
    check(duplicateRejected && &global.dream == executor &&
              executor->started() && background.usingRef == 1,
          "Duplicate start created another executor or model binding");
    QCoreApplication::processEvents();
    check(background.requests.empty(), "Empty queue started inference");

    session chat(global);
    auto &agent = chat.mainAgent();
    agent.setModel(chatModel);
    check(agent.submit(input("first run")), "Submit rejected");
    check(!agent.resetContext(), "Reset accepted during inference");
    auto initial = answer("first answer");
    initial.items.emplace_back(
        ReasoningContent{.context = ProviderContext{"responses", "original",
                                                    "chat", "PRIVATE_REPLAY"}});
    chat.context().workingDirectory = "/changed";
    foreground.finish(std::move(initial));
    waitFor([&] { return agent.state() == AgentStateKind::Idle; });
    check(agent.submit(input("second run")), "Second submit rejected");
    waitFor([&] { return background.requests.size() == 1; });
    const auto &definitions = background.requests.front().tools;
    check(std::ranges::any_of(
              definitions,
              [](const auto &t) { return t.name == "memory_read"; }) &&
              std::ranges::any_of(
                  definitions,
                  [](const auto &t) { return t.name == "memory_search"; }) &&
              std::ranges::none_of(definitions,
                                   [](const auto &t) {
                                     return t.name == "memory_remember" ||
                                            t.name == "memory_forget";
                                   }),
          "Dream Agent received the wrong tool groups");
    check(agent.state() == AgentStateKind::WaitingModel &&
              page(0).contains("first run") &&
              page(0).contains("first answer") &&
              !page(0).contains("PRIVATE_REPLAY") &&
              !page(0).contains("second run"),
          "Wrong run boundary");
    foreground.finish(answer("second answer"));
    waitFor([&] { return agent.state() == AgentStateKind::Idle; });
    check(agent.submit(input("third run")), "Third submit rejected");
    foreground.finish(answer("third answer"));
    waitFor([&] { return agent.state() == AgentStateKind::Idle; });
    check(background.requests.size() == 1, "Dream jobs overlapped");
    background.finish(answer(
        R"({"entries":[{"source":0,"title":"Lesson","content":"Use Ninja"}]})"));
    waitFor([&] { return background.requests.size() == 2; });
    auto snap = global.dream.memory().activeSnapshot();
    check(snap->recordWatermark == 1 && snap->watermark == 0 &&
              snap->entries.size() == 1 &&
              snap->entries.front().scope == MemoryScope::User &&
              snap->entries.front().evidence.front().agentId == agent.agentId(),
          "First publication or evidence invalid");
    check(!page(1).contains("first run") && page(1).contains("second run") &&
              page(1).contains("third run"),
          "Pending runs were not batched");

    background.finish(answer("invalid"));
    waitFor([&] { return !global.dream.busy(); });
    check(global.dream.memory().activeSnapshot()->recordWatermark == 1,
          "Failed response consumed a batch");
    waitFor([&] { return background.requests.size() == 3; });
    check(page(1) == page(2), "Retry changed the batch");
    background.finish(answer(R"({"entries":[]})"));
    waitFor([&] {
      return global.dream.memory().activeSnapshot()->recordWatermark == 3 &&
             !global.dream.busy();
    });
    QCoreApplication::processEvents();
    check(background.requests.size() == 3 && !global.dream.busy(),
          "Dreaming fed itself");
    check(agent.resetContext() &&
              agent.historyView().storedInput().messages.empty() &&
              agent.model().has_value(),
          "Reset lost model or retained history");

    // Leave one run unconsumed across shutdown.
    check(agent.submit(input("after restart")), "Final submit rejected");
    foreground.finish(answer("persist"));
    waitFor([&] { return agent.state() == AgentStateKind::Idle; });
  }
  TestProvider restarted;
  GlobalContext global{ResourceManager{root.filePath("resources")}, directory};
  global.startDreaming(ModelSpec{"dream", QStringLiteral("Dream"), restarted});
  waitFor([&] { return restarted.requests.size() == 1; });
  check(restarted.requests.front().tools.empty(),
        "Non-tool model received tools");
  const auto &text = std::get<std::string>(
      restarted.requests.front().input.messages.back().items.front().data);
  check(text.contains("after restart") && !text.contains("third run"),
        "Journal recovery repeated old runs");
  restarted.finish(answer(R"({"entries":[]})"));
  waitFor([&] {
    return global.dream.memory().activeSnapshot()->recordWatermark == 4;
  });

  // A long run spans two model requests, but only one publication.
  session chat(global);
  auto &agent = chat.mainAgent();
  agent.setModel(chatModel);
  std::string large = "begin-long-run";
  for (int i = 0; i < 7000; ++i)
    large += "字";
  large += "end-long-run";
  check(agent.submit(input(std::move(large))), "Large run rejected");
  foreground.finish(answer("done"));
  waitFor([&] { return restarted.requests.size() == 2; });
  auto fragment = [&](std::size_t i) {
    const auto &request = restarted.requests.at(i);
    const auto &body =
        std::get<std::string>(request.input.messages.back().items.front().data);
    return QJsonDocument::fromJson(QByteArray::fromStdString(body))
        .array()
        .at(0)
        .toString();
  };
  restarted.finish(answer(R"({"entries":[]})"));
  waitFor([&] { return restarted.requests.size() == 3; });
  check(global.dream.memory().activeSnapshot()->recordWatermark == 4 &&
            (fragment(1) + fragment(2)).toUtf8() ==
                QJsonDocument(agent.historyView().storedInput().toJson())
                    .toJson(QJsonDocument::Compact),
        "Paging lost UTF-8 data or published a partial run");
  restarted.finish(answer(R"({"entries":[]})"));
  waitFor([&] {
    return global.dream.memory().activeSnapshot()->recordWatermark == 5;
  });
}

void testLiveRollback(const QDir &root) {
  TestProvider provider;
  const auto dir = root.filePath("live-rollback");
  GlobalContext global{ResourceManager{root.filePath("rollback-resources")},
                       dir};
  global.startDreaming(ModelSpec{"dream", QStringLiteral("Dream"), provider});
  auto push = [&](std::string label) {
    global.dream
        .submitRecord(ToRecord{.sessionId = QUuid::createUuid(),
                               .agentId = QUuid::createUuid(),
                               .input = RestoredInput{{RestoredMessage{
                                   Role::User, {{std::move(label)}}}}}})
        .waitForFinished();
  };
  size_t count = 0;
  auto page = [&] {
    ++count;
    waitFor([&] { return provider.requests.size() == count; });
    return std::get<std::string>(
        provider.requests.back().input.messages.back().items.front().data);
  };
  auto finish = [&](std::uint64_t through) {
    provider.finish(answer(R"({"entries":[]})"));
    waitFor([&] {
      return !global.dream.busy() &&
             global.dream.memory().activeSnapshot()->recordWatermark == through;
    });
  };

  push("record-A");
  page();
  finish(1);
  push("record-B");
  page();
  finish(2);
  global.rollbackMemory(1);
  push("record-C");
  auto replay = page();
  // The worker may acquire B before C is enqueued. In that case C must
  // follow exactly once in the next batch.
  if (!replay.contains("record-C")) {
    provider.finish(answer(R"({"entries":[]})"));
    replay += page();
  }
  check(!replay.contains("record-A") && replay.contains("record-B") &&
            replay.contains("record-C") &&
            replay.find("record-B") < replay.find("record-C") &&
            replay.find("record-B") == replay.rfind("record-B") &&
            replay.find("record-C") == replay.rfind("record-C"),
        "Rollback skipped records before the next append");
  finish(3);

  push("record-D");
  page();
  push("record-E");
  global.dream.rollback(1).result();
  provider.finish(answer(
      R"({"entries":[{"source":0,"title":"stale","content":"stale"}]})"));
  const auto restarted = page();
  check(!restarted.contains("record-A") && restarted.contains("record-B") &&
            restarted.contains("record-C") && restarted.contains("record-D") &&
            restarted.contains("record-E") &&
            global.dream.memory().activeSnapshot()->revision == 1,
        "In-flight rollback lost a queued or active record");
  finish(5);
  check(global.dream.memory().activeSnapshot()->entries.empty(),
        "Late reply from cancelled Dream run was published");
  global.rollbackMemory(0);
  check(page().contains("record-A"), "Idle rollback did not wake DreamJob");
  finish(5);
  MemoryStore reopened(dir);
  check(reopened.activeSnapshot()->recordWatermark == 5,
        "Replayed watermark was not persistent");
}

void testWikiWorkflow(const QDir &root) {
  TestProvider provider;
  ModelSpec model{"wiki", QStringLiteral("Wiki"), provider};
  model.capabilities.tools = true;
  const auto directory = root.filePath("wiki");
  MemorySnapshot seed;
  seed.coreMemory = "Original";
  seed.upsertEntry(
      {.id = "build", .title = "Build", .content = "Old instructions"});
  seed.upsertEntry({.id = "other",
                    .title = "Obsolete",
                    .content = "Old note",
                    .tags = {"qt"},
                    .evidence = {{QUuid::createUuid(), QUuid::createUuid(),
                                  QUuid::createUuid()}}});
  seed.upsertEntry({.id = "guide",
                    .title = "Guide",
                    .content = "See [[other]]",
                    .related = {"other"}});
  MemoryStore{directory}.publishSnapshot(std::move(seed));
  GlobalContext global{ResourceManager{root.filePath("wiki-resources")},
                       directory};
  const auto &store = global.dream.memory();
  global.startDreaming(model);
  QCoreApplication::processEvents();

  auto addNote = [&](std::string title, std::string body) {
    return global.dream
        .submitNote(
            MemoryNote{.kind = MemoryKind::Preference,
                       .title = std::move(title),
                       .content = std::move(body),
                       .tags = {"new"},
                       .evidence = {QUuid::createUuid(), QUuid::createUuid(),
                                    QUuid::createUuid()}})
        .result();
  };
  const auto note = addNote("Preference", "Use Ninja");
  waitFor([&] { return provider.requests.size() == 1; });
  const auto &defs = provider.requests.front().tools;
  const auto foreground = chatTools();
  for (const auto *name :
       {"memory_list", "memory_create", "memory_update", "memory_delete",
        "record_list", "record_read", "inbox_list"}) {
    check(
        std::ranges::contains(defs, std::string(name), &ToolDefinition::name) &&
            std::ranges::none_of(
                foreground,
                [&](const auto &t) { return t.wrapped_object().tool == name; }),
        "Dream tools missing or exposed to foreground");
  }

  auto invoke = [&](std::string name, QJsonObject args, bool failure = false) {
    const auto next = provider.requests.size() + 1;
    provider.finish(
        toolOutput({{"wiki-" + std::to_string(next), std::move(name),
                     jsonCompact(args).toStdString()}}));
    waitFor([&] { return provider.requests.size() == next; });
    const auto &data =
        provider.requests.back().input.messages.back().items.at(0).data;
    const auto &result = std::get<ToolResult>(data);
    const auto &text = std::get<std::string>(result.content.at(0).data);
    if (result.isError != failure)
      throw std::runtime_error("Unexpected Wiki tool result: " + text);
    return QJsonDocument::fromJson(QByteArray::fromStdString(text)).object();
  };
  const auto inbox = invoke("inbox_list", {}).value("items").toArray();
  check(inbox.size() == 1 && inbox.at(0).toObject().value("seq") == "1",
        "Note-only batch did not wake Dreaming");
  const auto staged = inbox.at(0).toObject().value("page_id").toString();
  check(!staged.isEmpty(), "Missing staged page");
  addNote("Next", "Do not consume early");
  global.dream
      .submitRecord(
          ToRecord{.sessionId = QUuid::createUuid(),
                   .agentId = QUuid::createUuid(),
                   .input = RestoredInput{{RestoredMessage{
                       Role::User, {{std::string("workspace input")}}}}},
                   .workingDirectory = "/private"})
      .waitForFinished();
  check(invoke("record_list", {}).value("total") == 0,
        "Fresh record leaked into a note-only batch");
  check(invoke("inbox_list", {}).value("total") == 1,
        "Draft inbox changed during inference");
  invoke("memory_read", {{"id", "note-2"}}, true);
  invoke("memory_create",
         {{"title", "Invalid"}, {"content", "invalid"}, {"source", 5}}, true);
  invoke("memory_delete", {{"id", "build"}, {"merge_into", "missing"}}, true);
  invoke("memory_update",
         {{"id", "build"}, {"content", "Run Ninja now"}, {"source", 0}});
  check(invoke("memory_read", {{"id", "build"}}).value("content") ==
            "Run Ninja now",
        "Read did not observe draft update");
  check(invoke("memory_search", {{"query", "Ninja"}, {"include_inbox", false}})
                .value("entries")
                .toArray()
                .size() == 2,
        "Search did not use draft");
  invoke("memory_update", {{"id", "@core"}, {"content", "Workflow [[other]]"}});
  invoke("memory_delete", {{"id", "other"}, {"merge_into", "build"}});
  invoke("memory_read", {{"id", "other"}}, true);
  check(invoke("memory_read", {{"id", "@core"}}).value("content") ==
            "Workflow [[pages/build]]",
        "Core backlink not redirected");
  auto create = QJsonObject{
      {"title", "New page"}, {"content", "See [[pages/guide]]"}, {"source", 0}};
  const auto created = invoke("memory_create", create).value("id").toString();
  check(!created.isEmpty() &&
            invoke("memory_create", create).value("id") == created,
        "Repeated extraction created duplicates");
  check(invoke("memory_list", {{"limit", 1}}).value("items").toArray().size() ==
            1,
        "Invalid memory list pagination");
  check(store.activeSnapshot()->coreMemory == "Original" &&
            store.readEntry("other") &&
            store.readEntry("build")->content == "Old instructions" &&
            !store.readEntry(created.toStdString()),
        "Draft escaped before publication");

  const auto count = provider.requests.size();
  provider.finish(answer(R"({"entries":[]})"));
  waitFor([&] { return provider.requests.size() == count + 1; });
  auto published = store.activeSnapshot();
  const auto *build = published->findEntry("build");
  const auto *guide = published->findEntry("guide");
  const auto *newPage = published->findEntry(created.toStdString());
  check(
      published->watermark == 1 && published->recordWatermark == 0 &&
          !store.readNote(1) && store.readNote(2) && build &&
          build->evidence.size() == 2 &&
          std::ranges::contains(build->evidence, note.evidence) &&
          build->tags == std::vector<std::string>{"qt"} &&
          !published->findEntry("other") && guide &&
          guide->content == "See [[pages/build]]" &&
          guide->related == std::vector<std::string>{"build"} && newPage &&
          newPage->related == std::vector<std::string>{"guide"} &&
          published->coreMemory.contains("[[" + created.toStdString() + "]]") &&
          !published->coreMemory.contains("[[other]]"),
      "Wiki publication lost links, progress or evidence");
  const auto *saved = published->findEntry(staged.toStdString());
  check(saved && saved->pinned && saved->kind == note.kind &&
            saved->tags == note.tags &&
            saved->evidence.front() == note.evidence,
        "Explicit note metadata lost");
  check(invoke("record_list", {}).value("total") == 1 &&
            jsonCompact(invoke("record_read", {{"index", 0}}))
                .contains("workspace input"),
        "Queued record missing from the next batch");
  invoke("record_read", {{"index", 1}}, true);
  invoke("memory_update", {{"id", "build"}, {"title", "Unpublished"}});
  provider.finish(answer("invalid"));
  waitFor([&] { return !global.dream.busy(); });
  check(store.activeSnapshot() == published && store.readNote(2),
        "Failure committed draft or consumed pending note");
  waitFor([&] { return global.dream.busy() && provider.promise; });
  check(invoke("memory_read", {{"id", "build"}}).value("title") == "Build",
        "Retry retained a failed edit");
  auto globalId = invoke("memory_create", {{"title", "Shared page"},
                                           {"content", "Shared body"},
                                           {"source", 0}})
                      .value("id")
                      .toString();
  check(globalId.startsWith("pages/"), "Expected a qualified page ID");
  invoke("memory_update",
         {{"id", globalId}, {"source", 0}, {"title", "Shared page"}});
  invoke("memory_update", {{"id", "pages/build"}, {"source", 0}});
  provider.finish(answer(R"({"entries":[]})"));
  waitFor([&] {
    return store.activeSnapshot()->watermark == 2 && !global.dream.busy();
  });
  const auto globalPage = store.readEntry(globalId.toStdString());
  check(store.activeSnapshot()->recordWatermark == 1 && globalPage &&
            globalPage->scope == MemoryScope::User &&
            globalPage->scopeId.empty() &&
            store.activeSnapshot()->coreMemory.contains("Shared page"),
        "Workspace record did not become global");
  MemoryStore reloaded(directory);
  const auto &core = reloaded.activeSnapshot()->coreMemory;
  check(core.starts_with("Workflow [[pages/build]]") &&
            core.find("## Wiki") == core.rfind("## Wiki") &&
            reloaded.pendingNotes(2).empty() &&
            reloaded.activeSnapshot()->watermark == 2,
        "Restart duplicated Wiki navigation or lost progress");

  check(global.dream.submitForget("build", MemoryAccess{}).result() &&
            !store.activeSnapshot()->coreMemory.contains("[[pages/build]]") &&
            !store.activeSnapshot()->coreMemory.contains("]] Build"),
        "Forgotten page still appears in the Wiki index");
  reloaded.reload();
  check(!reloaded.activeSnapshot()->coreMemory.contains("]] Build") &&
            reloaded.readEntry("guide")->related.empty(),
        "Reload restored a forgotten Wiki link");

  addNote("Withdrawn", "Forget this before publish");
  waitFor([&] { return global.dream.busy() && provider.promise; });
  check(global.dream.submitForget("note-3", MemoryAccess{}).result(),
        "Forget during Dreaming failed");
  provider.finish(answer(R"({"entries":[]})"));
  waitFor([&] { return !global.dream.busy(); });
  check(store.activeSnapshot()->watermark == 2 &&
            store.search(MemoryQuery{.text = "Withdrawn"}).entries.empty(),
        "Concurrent forget resurrected an inbox note");
}

void testForgetDuringPaging(const QDir &root) {
  TestProvider provider;
  GlobalContext global{ResourceManager{root.filePath("forget-res")}};
  auto &dream = global.dream;
  auto note = [&](std::string title) {
    return dream
        .submitNote(
            MemoryNote{.title = std::move(title),
                       .content = std::string(180, 'x'),
                       .evidence = {QUuid::createUuid(), QUuid::createUuid(),
                                    QUuid::createUuid()}})
        .result();
  };
  note("keep-marker");
  note("withdrawn-marker");
  ModelSpec model{"dream", QStringLiteral("Dream"), provider};
  model.context_window = 1024;
  global.startDreaming(model);
  auto request = [&](size_t count) {
    waitFor([&] { return provider.requests.size() == count; });
    const auto &messages = provider.requests.back().input.messages;
    return std::get<std::string>(messages.back().items.front().data);
  };
  auto first = request(1);
  check(first.contains("keep-marker") && !first.contains("withdrawn-marker"),
        "Fixture did not split notes across pages");
  check(dream.submitForget("notes/2", MemoryAccess{}).result(),
        "Pending note not forgotten");
  provider.finish(
      answer(R"({"entries":[{"source":0,"title":"stale","content":"late"}]})"));
  auto restarted = request(2);
  check(restarted.contains("keep-marker") &&
            !restarted.contains("withdrawn-marker"),
        "Dream continued paging the old batch after forget");
  note("unrelated");
  check(dream.submitForget("notes/3", MemoryAccess{}).result(),
        "Later note not forgotten");
  provider.finish(answer(R"({"entries":[]})"));
  waitFor([&] {
    return !dream.busy() && dream.memory().activeSnapshot()->watermark == 1;
  });
  auto saved = dream.memory().activeSnapshot();
  check(saved->entries.size() == 1 &&
            saved->entries.front().title == "keep-marker" &&
            provider.requests.size() == 2,
        "Stale output applied or unrelated forget restarted the draft");

  note("next");
  request(3);
  const auto pageId = formatPageId(saved->entries.front().id);
  check(dream.submitForget(pageId, MemoryAccess{}).result(),
        "Pinned page not forgotten");
  provider.finish(
      answer(R"({"entries":[{"source":0,"title":"stale","content":"late"}]})"));
  check(request(4).contains("next"),
        "Remaining input not retried after page forget");
  provider.finish(answer(R"({"entries":[]})"));
  waitFor([&] {
    return !dream.busy() && dream.memory().activeSnapshot()->watermark == 4;
  });
  saved = dream.memory().activeSnapshot();
  check(saved->entries.size() == 1 && saved->entries.front().title == "next",
        "Forgotten page or late output was published");
}

void testMergedPageForget(const QDir &root, bool forgetSource) {
  const auto path =
      root.filePath(forgetSource ? "merged-source" : "merged-target");
  {
    MemoryStore store(path);
    MemorySnapshot seed;
    seed.coreMemory = "[[pages/a]] [[b]] [[c]]";
    for (auto id : {"a", "b", "c"})
      seed.entries.push_back(
          {.id = id, .title = id, .content = id, .pinned = true});
    seed.entries.push_back({.id = "keep",
                            .title = "Keep",
                            .content = "See [[a]]",
                            .related = {"a"}});
    store.publishSnapshot(std::move(seed));
    RecordBatch records;
    for (auto [from, to] : {std::pair{"a", "b"}, std::pair{"b", "c"}}) {
      DreamWorkspace draft(
          DreamWorkspaceImpl::Init{store.pinContext(""), records});
      check(draft.search(MemoryQuery{}).revision ==
                store.activeSnapshot()->revision,
            "Draft search lost its revision");
      draft.erase(from, to);
      store.publishDream(draft.finish(), draft.input());
      store.reload();
    }
    if (forgetSource) {
      store.rollbackToRevision(1);
      check(store.forget("pages/a"), "Could not forget merge source");
      store.rollbackToRevision(3);
      store.reload();
      check(!store.readEntry("c") && store.readEntry("keep") &&
                !store.activeSnapshot()->coreMemory.contains("[[pages/c]]"),
            "Switching to a later revision exposed a forgotten source");
      return;
    }
    check(store.readEntry("c")->mergedIds.size() == 2 &&
              store.forget("pages/c"),
          "Transitive page IDs lost on merge or restart");
  }
  MemoryStore store(path);
  for (auto rev : {2, 1, 3}) {
    store.rollbackToRevision(rev);
    store.reload();
    auto active = store.activeSnapshot();
    check(active->entries.size() == 1 && active->entries.front().id == "keep" &&
              active->entries.front().related.empty() &&
              !active->entries.front().content.contains("[[a]]") &&
              !active->coreMemory.contains("[[pages/a]]") &&
              !active->coreMemory.contains("[[b]]") &&
              !active->coreMemory.contains("[[c]]"),
          "Rollback resurrected a merge source or its links");
  }
}

void testIncompleteRevision(const QDir &root) {
  const auto path = root.filePath("incomplete");
  QDir rev(QDir(path).filePath("versions/rev-000002"));
  auto reject = [](auto operation) {
    try {
      operation();
    } catch (const std::exception &) {
      return;
    }
    throw std::runtime_error("Incomplete snapshot accepted");
  };
  auto current = [&] {
    QFile file(QDir(path).filePath("current.json"));
    check(file.open(QIODevice::ReadOnly), "Cannot read current revision");
    return file.readAll();
  };
  {
    MemoryStore store(path);
    MemorySnapshot seed;
    seed.entries.push_back({.id = "page", .title = "Page", .content = "first"});
    store.publishSnapshot(seed);
    seed.entries.front().content = "second";
    seed.recordWatermark = 7;
    store.publishSnapshot(seed);
    auto active = store.activeSnapshot();
    auto pointer = current();
    QDir directory(path);
    check(directory.rename("current.json", "current.bak"),
          "Cannot hide pointer");
    reject([&] { store.reload(); });
    reject([&] { MemoryStore broken(path); });
    check(directory.rename("current.bak", "current.json"),
          "Cannot restore pointer");
    check(
        rev.rename("snapshot.json", "snapshot.bak") &&
            QFile::copy(directory.filePath("versions/rev-000001/snapshot.json"),
                        rev.filePath("snapshot.json")),
        "Cannot simulate mismatched progress");
    reject([&] { store.reload(); });
    check(store.activeSnapshot() == active && current() == pointer &&
              rev.rename("snapshot.json", "mismatch.json") &&
              rev.rename("snapshot.bak", "snapshot.json"),
          "Progress mismatch changed active state or could not be restored");
    for (QString name :
         {"pages/page.md", "MEMORY.md", "snapshot.json", "manifest.json"}) {
      check(rev.rename(name, name + ".bak"), "Cannot hide snapshot file");
      reject([&] { store.reload(); });
      reject([&] { store.rollbackToRevision(2); });
      reject([&] { MemoryStore broken(path); });
      check(store.activeSnapshot() == active && current() == pointer,
            "Failed snapshot load changed active state");
      if (name != "manifest.json")
        check(rev.rename(name + ".bak", name), "Cannot restore snapshot file");
    }
    reject([&] { MemoryStore broken(MemoryStoreImpl::Open{path, 2}); });
    check(current() == pointer, "Failed recovery changed the active pointer");
  }
  {
    GlobalContext recovered{ResourceManager{root.filePath("recovery-res")},
                            path, 1};
    auto snapshot = recovered.dream.memory().activeSnapshot();
    check(snapshot->revision == 1 && snapshot->recordWatermark == 0 &&
              snapshot->entries.front().content == "first",
          "Explicit recovery did not restore the chosen complete snapshot");
  }
  MemoryStore reopened(path);
  check(reopened.activeSnapshot()->revision == 1 &&
            reopened.publishSnapshot(reopened.cloneSnapshot()) == 3,
        "Recovery did not persist or reused a broken revision number");
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  try {
    QTemporaryDir root;
    check(root.isValid(), "Unable to create temporary directory");
    testPureFilePersistenceAndSwap(root.filePath("memory-unit"));
    testReflectionHook();
    testTopK();
    testDreamStream(QDir(root.path()));
    testDreamSubmissions(QDir(root.path()));
    testDreamJob(QDir(root.path()));
    testLiveRollback(QDir(root.path()));
    testForgetDuringPaging(QDir(root.path()));
    testMergedPageForget(QDir(root.path()), false);
    testMergedPageForget(QDir(root.path()), true);
    testIncompleteRevision(QDir(root.path()));
    testWikiWorkflow(QDir(root.path()));
    testGlobalMemoryAndRecovery(QDir(root.path()));
    testAgentAndToolsIntegration(root.filePath("resources"),
                                 root.filePath("memory-e2e"));
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}

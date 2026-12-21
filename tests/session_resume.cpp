#include "agent/types/providerTypes.hpp"
#include "session/sessionStore.hpp"
#include "tool/toolContext.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPromise>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace lyra;
using namespace lyra::desktop;

namespace {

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
    check(!promise, "Overlapping requests");
    requests.push_back(request);
    promise = std::make_unique<QPromise<LLMOutput>>();
    promise->start();
    return promise->future();
  }

  void finish(LLMOutput output) {
    check(static_cast<bool>(promise), "No current request");
    promise->addResult(std::move(output));
    promise->finish();
    promise.reset();
  }

  mutable std::vector<LLMRequest> requests;
  mutable std::unique_ptr<QPromise<LLMOutput>> promise;
};

struct Invocation {
  std::string id;
  ToolOutputCallback output;
};

std::vector<Invocation> running;

void background(ToolCall input, ToolOutputCallback output, ToolContext &) {
  running.push_back({std::move(input.id), std::move(output)});
}

void complete(const std::string &id, ToolResult result) {
  auto invocation = std::ranges::find(running, id, &Invocation::id);
  check(invocation != running.end(), "Tool did not start");
  auto callback = std::move(invocation->output);
  running.erase(invocation);
  callback(std::move(result));
}

ToolCall call(std::string id, std::string name) {
  return {std::move(id), std::move(name), "{}"};
}

ToolCall waitCall(std::string id, const std::string &handle) {
  return {std::move(id), "wait",
          QJsonDocument(QJsonObject{{"id", QString::fromUtf8(handle)}})
              .toJson(QJsonDocument::Compact)
              .toStdString()};
}

LLMOutput calls(std::vector<ToolCall> calls) {
  LLMOutput output;
  output.reasoning.push_back({.summary = "saved reasoning"});
  output.items.emplace_back(output.reasoning.front());
  output.toolCalls = calls;
  for (auto &call : calls)
    output.items.emplace_back(std::move(call));
  output.finishReason = FinishReason::ToolCall;
  return output;
}

LLMOutput answer(std::string text) {
  LLMOutput output;
  output.text = std::move(text);
  output.finishReason = FinishReason::Completed;
  return output;
}

const RestoredToolResult &result(const RestoredMessage &message,
                                 std::size_t index) {
  check(message.role == Role::Tool, "Expected tool message");
  return std::get<RestoredToolResult>(message.items.at(index).data);
}

QJsonObject status(const RestoredToolResult &result) {
  return QJsonDocument::fromJson(
             QByteArray::fromStdString(
                 std::get<std::string>(result.content.front().data)))
      .object();
}

qint64 referenceCount(const QString &store, const QUuid &id) {
  QFile file(QDir(store).filePath(id.toString(QUuid::WithoutBraces) + ".json"));
  check(file.open(QIODevice::ReadOnly), "Unable to read resource metadata");
  return QJsonDocument::fromJson(file.readAll())
      .object()
      .value("ref_count")
      .toInteger();
}

void checkLegacyIds(SessionStore &store, const QString &path) {
  auto write = [&](const QJsonObject &object) {
    QFile file(path);
    const auto bytes = QJsonDocument(object).toJson();
    check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write snapshot fixture");
  };
  const QJsonObject message{{"role", "user"}, {"items", QJsonArray{}}};
  QJsonObject agent{{"history", QJsonArray{message, message}},
                    {"tools", QJsonArray{}},
                    {"ready_tasks", QJsonArray{}},
                    {"resume_pending", false}};
  write({{"version", 1}, {"main_agent", agent}});
  const std::vector<tool> noTools;
  const ModelResolver noModel;
  auto legacy = store.resume(path, noTools, noModel);
  const auto &history = legacy->mainAgent().historyView().storedInput();
  check(!legacy->sessionId().isNull() &&
            !legacy->mainAgent().agentId().isNull() &&
            history.messages[0].messageId != history.messages[1].messageId,
        "Legacy snapshot migration lost distinct identities");
  auto checkIds = [&] {
    auto reopened = store.resume(path, noTools, noModel);
    check(reopened->sessionId() == legacy->sessionId() &&
              reopened->mainAgent().agentId() ==
                  legacy->mainAgent().agentId() &&
              reopened->mainAgent().historyView().storedInput().toJson() ==
                  history.toJson(),
          "Migration changed IDs on reopen");
  };
  checkIds();
  store.save(path, *legacy);
  checkIds();

  QFile saved(path);
  check(saved.open(QIODevice::ReadOnly), "Cannot inspect upgraded snapshot");
  auto object = QJsonDocument::fromJson(saved.readAll()).object();
  saved.close();
  check(object.value("version").toInt() == 2, "Snapshot was not upgraded");
  auto reject = [&](const QJsonObject &invalid) {
    write(invalid);
    try {
      store.resume(path, noTools, noModel);
    } catch (const std::exception &) {
      return;
    }
    throw std::runtime_error("Accepted a malformed v2 identity");
  };
  auto invalid = object;
  invalid["inject_memory"] = 42;
  reject(invalid);
  invalid = object;
  invalid.remove("session_id");
  reject(invalid);
  agent = object.value("main_agent").toObject();
  agent["agent_id"] = "invalid";
  invalid = object;
  invalid["main_agent"] = agent;
  reject(invalid);
  agent = object.value("main_agent").toObject();
  agent["history"] = QJsonArray{message};
  invalid["main_agent"] = agent;
  reject(invalid);
  const auto duplicate = history.messages.front().toJson();
  agent["history"] = QJsonArray{duplicate, duplicate};
  invalid["main_agent"] = agent;
  reject(invalid);
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  try {
    QTemporaryDir root;
    check(root.isValid(), "Temporary directory");
    const auto resourcePath = root.filePath("Resources");
    TestProvider dreamProvider;
    const auto memoryPath = root.filePath("memory");
    GlobalContext global{ResourceManager{resourcePath}, memoryPath};
    auto &resources = global.resources;
    const auto sourcePath = root.filePath("attachment.txt");
    QFile file(sourcePath);
    check(file.open(QIODevice::WriteOnly) && file.write("attachment") == 10,
          "Unable to create attachment");
    file.close();
    const auto resourceId =
        resources.importResource(types::resource(sourcePath.toStdString()))
            .result();
    ResourceInput resource{std::make_shared<const types::resource>(
        resources.getResource(resourceId))};

    TestProvider sourceProvider;
    TestProvider restoredProvider;
    ModelSpec sourceModel{"model", QStringLiteral("Source"), sourceProvider};
    sourceModel.providerId = "provider-1";
    sourceModel.capabilities.tools = true;
    ModelSpec restoredModel{"model", QStringLiteral("Restored"),
                            restoredProvider};
    restoredModel.providerId = "provider-1";
    restoredModel.capabilities.tools = true;
    ModelResolver resolver =
        [&](const SavedModel &saved) -> std::optional<ModelSpec> {
      if (saved.providerId == "provider-1" && saved.modelId == "model")
        return restoredModel;
      return std::nullopt;
    };

    std::vector<tool> catalog;
    catalog.emplace_back(tool_define{.tool = "background",
                                     .tool_schema = "{}",
                                     .tool_function = &background});
    auto mainTools = catalog;
    mainTools.front().wrapped_object().tool_function = async<&background>;
    auto source = std::make_unique<session>(global, std::move(mainTools));
    source->context().workingDirectory = "/original";
    auto &main = source->mainAgent();
    main.setModel(sourceModel);
    auto &sub = source->createAgent({});
    const auto sessionId = source->sessionId();
    const auto agentId = main.agentId();
    check(!sessionId.isNull() && sessionId != session{global}.sessionId() &&
              !agentId.isNull() && !sub.agentId().isNull() &&
              agentId != sub.agentId(),
          "New Sessions and Agents must have distinct IDs");
    sub.history().append(
        RestoredMessage{Role::User, {{std::string("sub agent only")}}});

    check(main.submit(
              AgentInput{{Role::User, {{std::string("start")}, {resource}}},
                         {.maxToolRounds = 2}}),
          "Main agent start rejected");
    sourceProvider.finish(
        calls({call("a", "background"), call("b", "background"),
               call("c", "background")}));
    waitFor([&] {
      return sourceProvider.requests.size() == 2 && running.size() == 3;
    });
    complete("b", {.content = {{std::string("B")}, {resource}}});
    complete("a", {.content = {{std::string("A")}}});
    waitFor([&] { return main.activeToolCount() == 1; });

    source->context().workingDirectory = "/after";
    auto legacy = main.snapshot().toJson();
    auto invalidSettings = legacy.value("run_settings").toObject();
    invalidSettings["max_tool_rounds"] = "0";
    auto malformed = legacy;
    malformed["run_settings"] = invalidSettings;
    bool rejectedSettings = false;
    try {
      AgentSnapshot::fromJson(malformed);
    } catch (const std::invalid_argument &) {
      rejectedSettings = true;
    }
    check(rejectedSettings, "Restored tool count exceeded the saved limit");
    auto legacyTools = legacy.value("tools").toArray();
    auto legacyTool = legacyTools[0].toObject();
    legacyTool.remove("async");
    legacyTool["execution_mode"] = "background";
    legacyTools[0] = legacyTool;
    legacy["tools"] = legacyTools;
    check(AgentSnapshot::fromJson(legacy).tools.front().asynchronous,
          "Legacy background snapshot lost its async wrapper");

    SessionStore store(global);
    checkLegacyIds(store, root.filePath("legacy.json"));
    const auto savedHistory = main.historyView().storedInput().toJson();
    const auto snapshotPath = root.filePath("main.json");
    store.save(snapshotPath, *source);
    {
      GlobalContext otherGlobal{
          ResourceManager{root.filePath("OtherResources")}};
      session foreign(otherGlobal);
      bool wrongGlobal = false;
      try {
        store.save(root.filePath("foreign.json"), foreign);
      } catch (const std::invalid_argument &) {
        wrongGlobal = true;
      }
      check(wrongGlobal, "SessionStore accepted a session from another global");
    }
    check(referenceCount(resourcePath, resourceId) == 3,
          "Snapshot did not retain history and task resources");
    store.save(snapshotPath, *source);
    check(referenceCount(resourcePath, resourceId) == 3,
          "Repeated save doubled resource references");
    check(main.state() == AgentStateKind::WaitingModel &&
              main.activeToolCount() == 1,
          "Saving changed the active agent");

    bool rejected = false;
    try {
      store.resume(snapshotPath, std::vector<tool>{}, resolver);
    } catch (const std::exception &) {
      rejected = true;
    }
    check(rejected && referenceCount(resourcePath, resourceId) == 3,
          "Missing tool allowed resume or leaked resource references");

    // A snapshot in Yielding must close the uncommitted call batch in its copy.
    sourceProvider.finish(
        calls({call("y1", "yield"), call("y2", "yield"), call("y3", "yield")}));
    waitFor([&] { return main.state() == AgentStateKind::Yielding; });
    const auto yieldPath = root.filePath("yield.json");
    store.save(yieldPath, *source);
    auto yieldSnapshot = store.resume(yieldPath, catalog, resolver);
    const auto &yieldHistory =
        yieldSnapshot->mainAgent().historyView().storedInput().messages;
    const auto batchId = yieldHistory.back().messageId;
    check(batchId == main.snapshot().history.messages.back().messageId,
          "Repeated snapshots changed the pending batch identity");
    check(yieldSnapshot->agents().size() == 1 &&
              yieldSnapshot->mainAgent().resumePending() &&
              result(yieldHistory.back(), 2).callId == "y3" &&
              result(yieldHistory.back(), 2).isError,
          "Yield snapshot left a pending protocol call");
    check(yieldSnapshot->mainAgent().asyncTasks().size() == 1 &&
              yieldSnapshot->mainAgent().asyncTasks().front().interrupted,
          "Unfinished background job not restored as interrupted");
    auto &limited = yieldSnapshot->mainAgent();
    check(limited.resume(GenerationOptions{}), "Cannot resume capped run");
    restoredProvider.finish(calls({call("over-limit", "yield")}));
    waitFor([&] {
      return limited.state() == AgentStateKind::Idle ||
             restoredProvider.requests.size() > 1;
    });
    check(restoredProvider.requests.size() == 1 &&
              limited.asyncTasks().size() == 1 &&
              result(limited.historyView().storedInput().messages.back(), 0)
                  .isError,
          "Restored run reset the tool limit or consumed a task");
    restoredProvider.requests.clear();
    store.remove(yieldPath);
    yieldSnapshot.reset();
    check(referenceCount(resourcePath, resourceId) == 3,
          "Secondary snapshot leaked references");

    complete("c", {.content = {{std::string("C actually completed")}}});
    waitFor([&] { return sourceProvider.requests.size() == 3; });
    check(main.historyView().storedInput().messages.back().messageId == batchId,
          "Committing a pending batch changed its message ID");
    sourceProvider.finish(answer("source finished"));
    waitFor([&] { return main.state() == AgentStateKind::Idle; });
    source.reset();

    auto restored = store.resume(snapshotPath, catalog, resolver);
    auto &agent = restored->mainAgent();
    auto restoredSettings = agent.snapshot().runSettings;
    check(restoredSettings && restoredSettings->toolRounds == 1 &&
              restoredSettings->workingDirectory == "/original" &&
              restored->context().workingDirectory == "/after",
          "Pending run settings drifted across snapshot");
    check(&restored->global() == &global &&
              &agent.owningSession() == restored.get() &&
              restored->sessionId() == sessionId &&
              agent.agentId() == agentId &&
              agent.historyView().storedInput().toJson() == savedHistory,
          "Restoring an active session changed identities");
    check(restored->agents().size() == 1 &&
              agent.state() == AgentStateKind::Idle && agent.resumePending(),
          "Main-agent-only resume failed");
    check(agent.model()->providerId == "provider-1" &&
              &agent.model()->Provider == &restoredProvider &&
              restoredProvider.usingRef == 1 &&
              std::holds_alternative<AsyncTool>(
                  agent.tools().front().wrapped_object().tool_function),
          "Model or tool configuration was not restored");
    check(agent.asyncTasks().size() == 3 && agent.activeToolCount() == 0 &&
              running.empty(),
          "Resume unexpectedly restarted or lost tasks");
    check(referenceCount(resourcePath, resourceId) == 5,
          "Restored session did not own its resource references");
    global.startDreaming(
        ModelSpec{"dream", QStringLiteral("Dream"), dreamProvider});
    const auto beforeResume = agent.historyView().storedInput().toJson();
    check(agent.resume(GenerationOptions{}),
          "Interrupted run could not continue");
    check(restoredProvider.requests.size() == 1 &&
              agent.historyView().storedInput().toJson() == beforeResume,
          "Resume duplicated or modified user history");

    const auto handleA = agent.asyncTasks()[1].taskId;
    const auto handleC = agent.asyncTasks()[2].taskId;
    restoredProvider.finish(
        calls({waitCall("collect1", handleA), call("collect2", "yield"),
               waitCall("collect3", handleC)}));
    waitFor([&] { return restoredProvider.requests.size() == 2; });
    const auto &collected = agent.historyView().storedInput().messages.back();
    check(
        status(result(collected, 0)).value("call_id") == "a" &&
            status(result(collected, 1)).value("call_id") == "b" &&
            status(result(collected, 2)).value("call_id") == "c" &&
            status(result(collected, 2)).value("status") == "interrupted" &&
            result(collected, 2).isError &&
            std::get<RestoredResource>(result(collected, 1).content.at(2).data)
                    .id == resourceId,
        "Restored wait/yield results lost handles, interruption, or "
        "attachment");
    restoredProvider.finish(answer("restored finished"));
    waitFor([&] { return agent.state() == AgentStateKind::Idle; });
    check(agent.asyncTasks().empty() && !agent.resumePending(),
          "Completed resume left tasks or pending state");

    waitFor([&] { return !dreamProvider.requests.empty(); });
    QFile journal(QDir(memoryPath).filePath("records.jsonl"));
    check(journal.open(QIODevice::ReadOnly), "Missing resumed run journal");
    const auto record = QJsonDocument::fromJson(journal.readLine()).object();
    check(journal.atEnd() && record.value("workspace") == "/original" &&
              QUuid(record.value("agent_id").toString()) == agentId &&
              record.value("input").toArray() ==
                  agent.historyView().storedInput().toJson(),
          "Restored run lost its pre-snapshot history or tool messages");
    restored->context().workingDirectory = "/repo";
    restored->context().projectId = "project";
    restored->context().injectMemory = false;
    restored->context().recordRuns = false;
    store.save(snapshotPath, *restored);
    check(referenceCount(resourcePath, resourceId) == 5,
          "Replacing task results with history altered resource count");
    auto finished = store.resume(snapshotPath, catalog, resolver);
    check(finished->context().workingDirectory == "/repo" &&
              finished->context().projectId == "project" &&
              !finished->context().injectMemory &&
              !finished->context().recordRuns &&
              !finished->mainAgent().resumePending() &&
              finished->mainAgent().asyncTasks().empty() &&
              finished->mainAgent().historyView().storedInput().toJson() ==
                  agent.historyView().storedInput().toJson(),
          "Finished snapshot did not restore the complete history");
    finished.reset();
    store.remove(snapshotPath);
    resources.release(resourceId);
    check(referenceCount(resourcePath, resourceId) == 2 &&
              resources.getResource(resourceId).open()->readAll() ==
                  "attachment",
          "Removing a snapshot invalidated the live resumed agent");
    restored.reset();
    check(!QFileInfo::exists(snapshotPath) &&
              !QFileInfo::exists(
                  QDir(resourcePath)
                      .filePath(resourceId.toString(QUuid::WithoutBraces))),
          "Snapshot removal or restored session destruction leaked resources");
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

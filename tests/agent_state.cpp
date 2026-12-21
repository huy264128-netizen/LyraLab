#include "agent/agent.hpp"
#include "agent/types/providerTypes.hpp"
#include "office/officeWindow.hpp"
#include "page/page.hpp"
#include "tool/toolContext.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPromise>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <algorithm>
#include <array>
#include <iostream>
#include <memory>
#include <set>
#include <source_location>
#include <stdexcept>

using namespace lyra;
using namespace lyra::desktop;

namespace {

void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

template <typename Predicate>
void waitFor(Predicate ready,
             std::source_location location = std::source_location::current()) {
  QElapsedTimer timer;
  timer.start();
  while (!ready() && timer.elapsed() < 3000) {
    QCoreApplication::processEvents();
    QThread::msleep(1);
  }
  QCoreApplication::processEvents();
  if (!ready())
    throw std::runtime_error("Timed out waiting for agent state at line " +
                             std::to_string(location.line()));
}

class TestStream final : public LLMStream {
public:
  using LLMStream::LLMStream;
  void start() override { started = true; }
  void cancel() override { emit canceled(); }
  void appendInput(LLMInputItem) override {}
  void finishInput() override {}
  bool started = false;
};

struct TestProvider final : Provider {
  TestProvider() {
    generate = [](const Provider &self, const ModelSpec &,
                  const LLMRequest &request, lyra::GlobalContext &) {
      return static_cast<const TestProvider &>(self).onGenerate(request);
    };
    generate_stream = [](const Provider &self, const ModelSpec &,
                         const LLMRequest &request, QObject *parent,
                         lyra::GlobalContext &) -> LLMStream * {
      const auto &test = static_cast<const TestProvider &>(self);
      test.requests.push_back(request);
      test.stream = new TestStream(parent);
      return test.stream;
    };
  }

  QFuture<LLMOutput> onGenerate(const LLMRequest &request) const {
    check(!pending, "Concurrent model rounds");
    requests.push_back(request);
    pending = std::make_unique<QPromise<LLMOutput>>();
    pending->start();
    return pending->future();
  }

  void finish(LLMOutput output) {
    check(static_cast<bool>(pending), "No pending model request");
    pending->addResult(std::move(output));
    pending->finish();
    pending.reset();
  }

  void fail() {
    check(static_cast<bool>(pending), "No pending model request");
    pending->setException(std::make_exception_ptr(
        LLMException({LLMErrorCode::Network, "test failure"})));
    pending->finish();
    pending.reset();
  }

  mutable std::vector<LLMRequest> requests;
  mutable std::unique_ptr<QPromise<LLMOutput>> pending;
  mutable QPointer<TestStream> stream;
};

struct Invocation {
  ToolCall call;
  ToolOutputCallback output;
  Agent *agent;
  session *owner;
  GlobalContext *global;
  AgentRound round;
  QUuid messageId;
  std::optional<std::string> taskId;
  std::string workingDirectory;
  AgentStateKind startState;
};

std::vector<Invocation> invocations;

void deferredTool(ToolCall input, ToolOutputCallback output,
                  ToolContext &context) {
  invocations.push_back({std::move(input), std::move(output), &context.agent,
                         &context.currentSession(), &context.global(),
                         context.round, context.messageId, context.taskId,
                         context.sessionContext().workingDirectory,
                         context.agent.state()});
}

void cancelFromTool(ToolCall, ToolOutputCallback output, ToolContext &context) {
  context.agent.cancel();
  output({.content = {{std::string("cancel requested")}}});
}

Invocation takeInvocation(const std::string &id, session &owner,
                          GlobalContext &global) {
  const auto found =
      std::ranges::find_if(invocations, [&](const Invocation &value) {
        return value.call.id == id;
      });
  check(found != invocations.end(), "Tool was not invoked");
  check(found->owner == &owner && found->global == &global,
        "Tool received the wrong Session or GlobalContext");
  auto invocation = std::move(*found);
  invocations.erase(found);
  return invocation;
}

void completeTool(const std::string &id, std::string result, session &owner,
                  GlobalContext &global) {
  auto invocation = takeInvocation(id, owner, global);
  invocation.output({.content = {{std::move(result)}}});
}

ToolCall call(std::string id, std::string name) {
  return {std::move(id), std::move(name), "{}", std::nullopt};
}

ToolCall waitCall(std::string id, const QString &handle) {
  return {std::move(id), "wait",
          QJsonDocument(QJsonObject{{"id", handle}})
              .toJson(QJsonDocument::Compact)
              .toStdString()};
}

LLMOutput toolOutput(std::vector<ToolCall> calls) {
  LLMOutput output;
  output.reasoning.push_back({.summary = "thinking"});
  output.items.emplace_back(output.reasoning.front());
  output.toolCalls = calls;
  for (auto &tool : calls)
    output.items.emplace_back(std::move(tool));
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

AgentInput input(std::string text) {
  return {{Role::User, {{std::move(text)}}}, {}};
}

const std::vector<RestoredMessage> &messages(const Agent &agent) {
  return agent.historyView().storedInput().messages;
}

const RestoredToolResult &toolResult(const RestoredMessage &message,
                                     std::size_t index) {
  check(message.role == Role::Tool, "Expected tool message");
  return std::get<RestoredToolResult>(message.items.at(index).data);
}

std::string resultText(const RestoredToolResult &result,
                       std::size_t index = 0) {
  return std::get<std::string>(result.content.at(index).data);
}

QJsonObject status(const RestoredToolResult &result) {
  return QJsonDocument::fromJson(QByteArray::fromStdString(resultText(result)))
      .object();
}

void verifyCallResultPairs(const std::vector<RestoredMessage> &history) {
  std::vector<std::string> pending;
  for (const auto &message : history) {
    if (message.role == Role::Assistant) {
      check(pending.empty(), "Previous tool batch has unanswered calls");
      for (const auto &item : message.items)
        if (const auto *tool = std::get_if<ToolCall>(&item.data))
          pending.push_back(tool->id);
    } else if (message.role == Role::Tool) {
      check(message.items.size() == pending.size(),
            "Tool batch lost or duplicated results");
      for (std::size_t index = 0; index < pending.size(); ++index)
        check(toolResult(message, index).callId == pending[index],
              "Tool result order or ID changed");
      pending.clear();
    } else {
      check(pending.empty(), "User input preceded unresolved tool results");
    }
  }
  check(pending.empty(), "Unanswered tool calls at end of history");
}

void verifyProvider(GlobalContext &global) {
  auto owner = ownProvider(Provider{
      .id = "echo",
      .data = {"response"},
      .models = {{.id = "test"}},
      .generate = [](const Provider &self, const ModelSpec &model,
                     const LLMRequest &request, GlobalContext &) {
        check(&model.Provider == &self, "Provider identity changed");
        const auto &last = request.input.messages.back();
        check(last.role == Role::User, "Missing buffered user message");
        return QtFuture::makeReadyValueFuture(
            answer(self.data.front() + std::to_string(last.items.size())));
      }});
  const auto &provider = *owner;
  const auto lifetime = provider.lifetime;
  auto model = provider.get_models(provider, global).result().front();
  check(model.providerId == "echo" && provider.usingRef == 0,
        "Discovery counted as an Agent binding");

  {
    auto upload =
        provider.upload(provider, types::resource("local.txt"), global)
            .result();
    check(upload.resource && !upload.uploaded,
          "Inline attachment was marked remote");
    std::unique_ptr<LLMStream> stream(
        provider.generate_duplex(provider, model, {}, nullptr, global));
    std::string delta;
    int finished = 0;
    QObject::connect(stream.get(), &LLMStream::textDelta,
                     [&](const std::string &text) { delta += text; });
    QObject::connect(stream.get(), &LLMStream::finished,
                     [&](const LLMOutput &output) {
                       if (output.text == "response2")
                         ++finished;
                     });
    stream->start();
    stream->appendInput({std::string("part")});
    stream->appendInput({upload});
    check(delta.empty() && !finished, "Duplex submitted input prematurely");
    stream->finishInput();
    waitFor([&] { return finished; });
    check(delta == "response2" && finished == 1, "Buffered generation failed");
  }

  session first(global), second(global);
  auto &a = first.mainAgent();
  auto &b = second.mainAgent();
  a.setModel(model);
  a.setModel(model);
  b.setModel(model);
  check(provider.usingRef == 2, "Wrong shared provider binding count");
  check(a.submit(input("run")), "Failed to start provider lifetime test");
  owner.reset();
  check(!lifetime.expired() && provider.shouldDelete && provider.usingRef == 2,
        "Retiring a provider invalidated an active Agent");
  b.clearModel();
  check(provider.usingRef == 1, "Unbind did not release provider");
  bool rejected = false;
  try {
    b.setModel(model);
  } catch (const std::invalid_argument &) {
    rejected = true;
  }
  check(rejected && !b.model(), "Pending provider accepted a new Agent");
  waitFor([&] { return a.state() == AgentStateKind::Idle; });
  check(!lifetime.expired() && provider.usingRef == 1,
        "Idle Agent lost its binding");
  a.clearModel();
  check(lifetime.expired(), "Last unbind left a retired provider alive");
}

void verifyPageTypes(GlobalContext &global) {
  class Chat final : public TypedPage<PageType::Chat> {};
  class Web final : public TypedPage<PageType::Web> {};
  constexpr auto both = PageType::Chat | PageType::Web;
  auto &windows = global.windows;
  const auto source = windows.createWindow();
  auto *window = windows.findWindow(source);
  const auto chatId = window->addPage(std::make_unique<Chat>());
  const auto firstId = window->addPage(std::make_unique<Web>());
  const auto secondId = window->addPage(std::make_unique<Web>());

  TestProvider provider;
  std::vector<tool> tools;
  tools.emplace_back(tool_define{.tool = "web",
                                 .tool_function = &deferredTool,
                                 .visibility = +[](const Agent &a) {
                                   return a.hasPageType(PageType::Web);
                                 }});
  tools.emplace_back(tool_define{.tool = "both",
                                 .tool_function = &deferredTool,
                                 .visibility = +[](const Agent &a) {
                                   return a.pageTypeMask().testFlags(
                                       PageType::Chat | PageType::Web);
                                 }});
  session owner(global, std::move(tools));
  auto &agent = owner.mainAgent();
  auto &other = owner.createAgent({});
  check(!agent.pageTypeMask() && agent.toolDefinitions().empty(),
        "Empty agent exposed page tools");
  check(windows.acquire(firstId, agent) && windows.acquire(firstId, agent) &&
            windows.acquire(secondId, agent) &&
            agent.heldPageIds().size() == 2 &&
            !windows.acquire(secondId, other) &&
            !windows.release(secondId, other) && !other.pageTypeMask() &&
            agent.pageTypeMask() == PageType::Web,
        "Page ownership or same-type mask is inconsistent");
  const auto target = windows.createWindow();
  auto *original = windows.findPage(secondId);
  check(original && windows.movePage(secondId, target) &&
            windows.windowOf(secondId) == windows.findWindow(target) &&
            !window->findPage(secondId) &&
            windows.findHeldPage(secondId, agent) == original &&
            !windows.findHeldPage(secondId, other) &&
            agent.heldPageIds().size() == 2,
        "Window transfer changed the page or holder");
  ModelSpec model{"test", QStringLiteral("Test"), provider};
  model.capabilities.tools = true;
  agent.setModel(model);
  check(agent.submit(input("page mask")) &&
            provider.requests.front().tools.size() == 1 &&
            provider.requests.front().tools.front().name == "web",
        "Wrong initial page tools");

  check(windows.release(firstId, agent) && windows.acquire(chatId, agent) &&
            agent.pageTypeMask() == PageType::Web &&
            windows.typesFor(agent) == both,
        "Page changes affected the in-flight round");
  provider.finish(toolOutput({call("first", "web")}));
  waitFor([&] { return !invocations.empty(); });
  completeTool("first", "done", owner, global);
  waitFor([&] { return provider.requests.size() == 2; });
  check(agent.pageTypeMask() == both &&
            provider.requests.back().tools.size() == 2,
        "Next round lost a type or the second web page");

  check(windows.closePage(secondId), "Cannot close held page");
  windows.revoke(chatId);
  check(!windows.findWindow(target) && !windows.findPage(secondId) &&
            agent.heldPageIds().empty() && agent.pageTypeMask() == both,
        "Destroyed or revoked page remained held or changed the current mask");
  provider.finish(toolOutput({call("second", "both")}));
  waitFor([&] { return !invocations.empty(); });
  completeTool("second", "done", owner, global);
  waitFor([&] { return provider.requests.size() == 3; });
  check(!agent.pageTypeMask() && provider.requests.back().tools.empty(),
        "Next round retained stale page types");
  provider.finish(answer("done"));
  waitFor([&] { return agent.state() == AgentStateKind::Idle; });

  {
    session temporary(global);
    check(windows.acquire(firstId, temporary.mainAgent()),
          "Released page unavailable to another session");
  }
  check(!windows.holder(firstId) && windows.acquire(firstId, other),
        "Destroyed session retained its page");
  check(windows.closeWindow(source) && !windows.findWindow(source) &&
            !windows.findPage(firstId) && other.heldPageIds().empty(),
        "Window close retained an agent or page");
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

  const auto direct = windows.createWindow();
  auto *view = windows.findWindow(direct);
  const auto held = view->addPage(std::make_unique<Web>());
  check(windows.acquire(held, agent), "Cannot acquire page before teardown");
  view->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  check(!windows.findWindow(direct) && !windows.findPage(held) &&
            agent.heldPageIds().empty(),
        "Direct Qt teardown retained a page or its holder");
}

void verifyPageTools(GlobalContext &global) {
  class Chat final : public TypedPage<PageType::Chat> {
  public:
    explicit Chat(PageUriMode mode) : TypedPage(nullptr, mode) {
      setWindowTitle(QStringLiteral("对话"));
      updatePageUri(QUrl("lyra://chat/1"));
    }
  };
  class ChatWindow final : public Window {
    std::unique_ptr<Page> makePage(PageType type) override {
      if (type == PageType::Chat)
        return std::make_unique<Chat>(PageUriMode::Editable);
      return {};
    }
  };
  auto &windows = global.windows;
  const auto source = windows.addWindow(std::make_unique<ChatWindow>());
  auto *window = windows.findWindow(source);
  const auto hidden =
      window->addPage(std::make_unique<Chat>(PageUriMode::Hidden));
  const auto readOnly =
      window->addPage(std::make_unique<Chat>(PageUriMode::ReadOnly));
  const auto busy = windows.createPage(source, PageType::Chat);
  TestProvider provider;
  session owner(global, pageTools());
  auto &agent = owner.mainAgent();
  auto &other = owner.createAgent(pageTools());
  check(windows.acquire(busy, other) && agent.heldPageIds().empty(),
        "Unexpected initial page ownership");
  global.makePageWindow = [](PageType type) -> std::unique_ptr<Window> {
    if (OfficeWindow::supports(type))
      return std::make_unique<OfficeWindow>(type);
    if (type != PageType::Web)
      return {};
    class Web final : public TypedPage<PageType::Web> {};
    auto view = std::make_unique<Window>();
    view->addPage(std::make_unique<Web>());
    return view;
  };
  ModelSpec model{"test", QStringLiteral("Test"), provider};
  model.capabilities.tools = true;
  agent.setModel(model);
  check(agent.submit(input("pages")) &&
            provider.requests.front().tools.size() == 2,
        "A new agent should only see the two page entry points");
  auto invoke = [&](std::string name, QJsonObject args, bool fail = false) {
    const auto next = provider.requests.size() + 1;
    provider.finish(toolOutput(
        {{"page-" + std::to_string(next), std::move(name),
          QJsonDocument(args).toJson(QJsonDocument::Compact).toStdString()}}));
    waitFor([&] { return provider.requests.size() == next; });
    const auto &result = toolResult(messages(agent).back(), 0);
    check(result.isError == fail, "Unexpected page tool result");
    return fail ? QJsonObject{} : status(result);
  };
  auto target = [](PageId id) { return QJsonObject{{"page_id", qint64(id)}}; };
  const auto second = windows.addWindow(std::make_unique<ChatWindow>());
  const auto authId = windows.createPage(second, PageType::Chat);
  auto *auth = windows.findPage(authId);
  auth->markAuthorization();
  check(auth->requestPageUri(QUrl("lyra://login/callback?code=secret#token")),
        "Unable to set test authorization URI");
  const auto initial = invoke("get_page_infos", {}).value("pages").toArray();
  check(initial.size() == 4 && initial[0].toObject()["holder"] == "free" &&
            !initial[0].toObject().contains("uri") &&
            initial[3].toObject()["window_id"].toInteger() == qint64(second) &&
            initial[3].toObject()["uri"] == "lyra://login/callback" &&
            agent.heldPageIds().empty(),
        "Page discovery changed ownership or exposed private URI data");
  invoke("get_page", target(authId), true);
  check(!windows.holder(authId) && windows.closeWindow(second),
        "Authorization page should remain unowned");
  invoke("get_page", target(busy), true);
  invoke("get_page", {{"page_id", 1.5}}, true);
  invoke("get_page", target(9999999), true);
  invoke("get_page_infos", target(hidden), true);
  check(invoke("get_page", target(hidden))["holder"] == "self" &&
            windows.findHeldPage(hidden, agent) &&
            provider.requests.back().tools.size() == 9,
        "First page acquisition did not enable holder tools");
  invoke("get_page", target(hidden));
  check(agent.heldPageIds().size() == 1,
        "Repeat acquisition duplicated a lock");
  const auto list = invoke("page_list", {}).value("pages").toArray();
  check(list.size() == 3 && list[0].toObject()["holder"] == "self" &&
            !list[0].toObject().contains("uri") &&
            list[1].toObject()["holder"] == "free" &&
            list[2].toObject()["holder"] == "other",
        "Incorrect page listing");
  auto edit = [&](PageId id) {
    auto args = target(id);
    args["uri"] = "lyra://chat/2";
    return args;
  };
  for (auto name : {"page_acquire", "page_release", "page_close"})
    invoke(name, target(busy), true);
  invoke("page_set_uri", edit(busy), true);
  invoke("page_set_uri", edit(hidden), true);
  const auto info = invoke("page_info", target(readOnly));
  check(info["uri"] == "lyra://chat/1" && info["uri_mode"] == "read_only" &&
            info["title"] == QStringLiteral("对话") && info["type"] == "chat",
        "Incorrect page metadata");
  invoke("page_acquire", target(readOnly));
  invoke("page_set_uri", edit(readOnly), true);
  invoke("page_release", target(readOnly));
  check(!windows.holder(readOnly) && windows.findPage(readOnly) &&
            windows.findHeldPage(busy, other)->pageUri() ==
                QUrl("lyra://chat/1"),
        "Page tools altered another holder or closed a released page");
  invoke("page_info", {{"page_id", 1.5}}, true);
  invoke("page_create", {{"type", "unknown"}}, true);
  invoke("page_create", {{"type", "helper"}}, true);
  invoke("page_create", {{"type", "web"}, {"window_id", qint64(source)}}, true);
  QJsonArray officeIds;
  qint64 officeWindow = 0;
  for (auto name : {"word", "spreadsheet", "presentation", "pdf"}) {
    const auto page = invoke("page_create", {{"type", name}});
    if (!officeWindow)
      officeWindow = page["window_id"].toInteger();
    check(officeWindow && page["window_id"].toInteger() == officeWindow &&
              page["type"] == name && page["holder"] == "self" &&
              page["uri_mode"] == "hidden" && !agent.hasPageType(PageType::Web),
          "Incorrect Office page creation or ownership");
    officeIds.append(page["page_id"]);
  }
  for (const auto id : officeIds)
    invoke("page_close", target(id.toInteger()));
  check(!windows.findWindow(officeWindow), "Empty Office window remained open");
  const auto web = invoke("page_create", {{"type", "web"}});
  global.makePageWindow = nullptr;
  const auto webWindow = web["window_id"].toInteger();
  check(webWindow != qint64(source) && windows.findWindow(webWindow) &&
            web["type"] == "web" && web["holder"] == "self",
        "Missing compatible window did not trigger the page window factory");
  invoke("page_close", target(web["page_id"].toInteger()));
  check(!windows.findWindow(webWindow), "New empty window remained open");
  const auto created = invoke("page_create", {{"type", "chat"}});
  const PageId id = created["page_id"].toInteger();
  check(id && windows.findHeldPage(id, agent) && created["holder"] == "self",
        "Created page was not acquired");
  auto invalid = edit(id);
  invalid["type"] = "web";
  invoke("page_set_uri", invalid, true);
  check(invoke("page_set_uri", edit(id))["uri"] == "lyra://chat/2" &&
            windows.findPage(id)->pageType() == PageType::Chat,
        "URI edit failed or changed type");
  invoke("page_close", target(id));
  invoke("page_info", target(id), true);
  const auto next = provider.requests.size() + 1;
  provider.finish(
      toolOutput({{"release", "page_release",
                   QJsonDocument(target(hidden)).toJson().toStdString()},
                  {"again", "page_acquire",
                   QJsonDocument(target(readOnly)).toJson().toStdString()}}));
  waitFor([&] { return provider.requests.size() == next; });
  check(!toolResult(messages(agent).back(), 0).isError &&
            toolResult(messages(agent).back(), 1).isError &&
            agent.heldPageIds().empty() &&
            provider.requests.back().tools.size() == 2,
        "Last release must leave only the page entry points");
  invoke("get_page", target(busy), true);
  check(windows.holder(busy) == &other, "Lock was stolen");
  invoke("get_page", target(readOnly));
  check(windows.holder(readOnly) == &agent,
        "Unable to reacquire after release");
  provider.finish(answer("done"));
  waitFor([&] { return agent.state() == AgentStateKind::Idle; });
  verifyCallResultPairs(messages(agent));
  check(windows.closeWindow(source), "Failed to close page tool test window");
}

void verifyToolVisibility(GlobalContext &global) {
  TestProvider provider;
  std::vector<tool> tools;
  tools.emplace_back(tool_define{
      .tool = "background",
      .tool_function = async<&deferredTool>,
      .visibility = +[](const Agent &agent) {
        return !agent.owningSessionView().context().workingDirectory.empty();
      }});
  session owner(global, std::move(tools));
  auto &agent = owner.mainAgent();
  ModelSpec model{"test", QStringLiteral("Test"), provider};
  model.providerId = "test";
  model.capabilities.tools = true;
  agent.setModel(model);
  check(agent.submit(input("visibility")) &&
            provider.requests.front().tools.empty() &&
            agent.snapshot().tools.size() == 1,
        "Hidden tool affected the catalog or exposed task controls");

  // A change after submission only affects the next request.
  owner.context().workingDirectory = "/project";
  provider.finish(toolOutput(
      {call("hidden", "background"), call("hidden-control", "yield")}));
  waitFor([&] { return provider.requests.size() == 2; });
  check(invocations.empty() && agent.asyncTasks().empty() &&
            toolResult(messages(agent).back(), 0).isError &&
            toolResult(messages(agent).back(), 1).isError &&
            provider.requests.back().tools.size() == 3 &&
            provider.requests.back().tools.front().name == "background",
        "Dispatch did not respect the original request");

  owner.context().workingDirectory.clear();
  provider.finish(toolOutput({call("visible", "background")}));
  waitFor(
      [&] { return provider.requests.size() == 3 && invocations.size() == 1; });
  const auto &controls = provider.requests.back().tools;
  check(controls.size() == 2 && controls[0].name == "yield" &&
            controls[1].name == "wait",
        "Hidden async tool prevented collection of its outstanding task");
  completeTool("visible", "done", owner, global);
  provider.finish(toolOutput({call("collect", "yield")}));
  waitFor([&] { return provider.requests.size() == 4; });
  check(provider.requests.back().tools.empty() && agent.asyncTasks().empty(),
        "Task controls remained after collection");
  provider.finish(answer("done"));
  waitFor([&] { return agent.state() == AgentStateKind::Idle; });
  verifyCallResultPairs(messages(agent));
}

void verifyAgentIsolation(GlobalContext &global) {
  constexpr std::size_t agentCount = 8;
  std::array<TestProvider, agentCount> providers;
  std::vector<tool> tools;
  tools.emplace_back(
      tool_define{.tool = "ordinary", .tool_function = &deferredTool});
  tools.emplace_back(
      tool_define{.tool = "async", .tool_function = async<&deferredTool>});
  session owner(global, tools, QUuid::createUuid(),
                SessionContext{.workingDirectory = "/workspace"});
  for (std::size_t i = 1; i < agentCount; ++i)
    owner.createAgent(tools);
  const auto &agents = owner.agents();

  // Reuse all call IDs and round numbers. Only the payload identifies the
  // expected recipient, independently of the handle assigned by the Agent.
  const auto payload = [](std::size_t i) {
    return R"({"agent":)" + std::to_string(i) + "}";
  };
  std::array<QUuid, agentCount> triggerMessageIds;
  for (std::size_t i = 0; i < agentCount; ++i) {
    auto &agent = *agents[i];
    ModelSpec model{"test", QStringLiteral("Test"), providers[i]};
    model.capabilities.tools = true;
    agent.setModel(model);
    check(agent.submit(input("isolation")),
          "Concurrent Agent submission failed");
    providers[i].finish(toolOutput({{"a", "async", payload(i)},
                                    {"b", "async", payload(i)},
                                    {"f", "ordinary", payload(i)}}));
    waitFor([&] { return messages(agent).size() == 2; });
    triggerMessageIds[i] = messages(agent).back().messageId;
  }
  waitFor([&] { return invocations.size() == 3 * agentCount; });
  for (const auto &invocation : invocations) {
    const auto found = std::ranges::find_if(agents, [&](const auto &candidate) {
      return candidate.get() == invocation.agent;
    });
    check(found != agents.end(), "Invocation lost its Agent wrapper");
    const auto index =
        static_cast<std::size_t>(std::distance(agents.begin(), found));
    check(invocation.owner == &owner && invocation.global == &global &&
              invocation.workingDirectory == "/workspace" &&
              invocation.call.arguments == payload(index) &&
              invocation.messageId == triggerMessageIds[index] &&
              invocation.round == AgentRound{1, 1},
          "Invocation context did not match its calling Agent");
    if (invocation.call.name == "async")
      check(invocation.taskId.has_value() && !invocation.taskId->empty(),
            "Async invocation missed its task handle");
    else
      check(!invocation.taskId.has_value(),
            "Ordinary invocation unexpectedly received a task handle");
  }

  QThreadPool workers;
  workers.setMaxThreadCount(4);
  auto completeWave = [&](const std::string &id) {
    for (auto &invocation : invocations) {
      if (invocation.call.id != id)
        continue;
      check(invocation.owner == &owner, "Invocation lost its Session");
      workers.start([output = std::move(invocation.output),
                     text = id + invocation.call.arguments] {
        output({.content = {{text}}});
        output({.content = {{std::string("duplicate")}}});
      });
    }
    std::erase_if(invocations, [&](const Invocation &invocation) {
      return invocation.call.id == id;
    });
  };
  completeWave("f");
  waitFor([&] {
    return std::ranges::all_of(providers, [](const TestProvider &provider) {
      return provider.requests.size() == 2;
    });
  });
  std::array<QString, agentCount> handlesA, handlesB;
  std::set<QString> handles;
  for (std::size_t i = 0; i < agentCount; ++i) {
    const auto &batch = messages(*agents[i]).back();
    check(resultText(toolResult(batch, 2)) == "f" + payload(i),
          "Ordinary result reached the wrong Agent");
    handlesA[i] = status(toolResult(batch, 0)).value("task_id").toString();
    handlesB[i] = status(toolResult(batch, 1)).value("task_id").toString();
    check(!handlesA[i].isEmpty() && !handlesB[i].isEmpty() &&
              handles.insert(handlesA[i]).second &&
              handles.insert(handlesB[i]).second,
          "Missing or shared async handle");
  }

  // Every Agent attempts to read its neighbour's already completed result.
  completeWave("b");
  waitFor([&] {
    return std::ranges::all_of(agents, [](const auto &agent) {
      return agent->activeToolCount() == 1;
    });
  });
  for (std::size_t i = 0; i < agentCount; ++i) {
    const auto &foreign = handlesB[(i + 1) % agentCount];
    providers[i].finish(toolOutput({waitCall("foreign", foreign)}));
  }
  waitFor([&] {
    return std::ranges::all_of(providers, [](const TestProvider &provider) {
      return provider.requests.size() == 3;
    });
  });
  for (std::size_t i = 0; i < agentCount; ++i) {
    const auto &rejected = toolResult(messages(*agents[i]).back(), 0);
    check(rejected.isError &&
              status(rejected).value("status") == "unknown_task" &&
              agents[i]->asyncTasks().size() == 2,
          "Agent accessed another Agent's task");
    providers[i].finish(
        toolOutput({waitCall("target", handlesA[i]), call("next", "yield")}));
  }
  waitFor([&] {
    return std::ranges::all_of(agents, [](const auto &agent) {
      return agent->state() == AgentStateKind::Yielding;
    });
  });
  agents.front()->cancel();
  completeWave("a");
  waitFor([&] {
    return agents.front()->state() == AgentStateKind::Idle &&
           std::all_of(providers.begin() + 1, providers.end(),
                       [](const TestProvider &provider) {
                         return provider.requests.size() == 4;
                       });
  });
  check(providers.front().requests.size() == 3 &&
            toolResult(messages(*agents.front()).back(), 0).isError,
        "Late result resumed the cancelled Agent");
  for (std::size_t i = 1; i < agentCount; ++i) {
    const auto &batch = messages(*agents[i]).back();
    const auto &target = toolResult(batch, 0);
    const auto &next = toolResult(batch, 1);
    check(status(target).value("task_id") == handlesA[i] &&
              resultText(target, 1) == "a" + payload(i) &&
              status(next).value("task_id") == handlesB[i] &&
              resultText(next, 1) == "b" + payload(i),
          "wait or yield returned another invocation's result");
    providers[i].finish(answer("done"));
  }
  workers.waitForDone();
  waitFor([&] {
    return std::ranges::all_of(agents, [](const auto &agent) {
      return agent->state() == AgentStateKind::Idle;
    });
  });
  for (const auto &agent : agents) {
    check(agent->activeToolCount() == 0 && agent->asyncTasks().empty(),
          "Concurrent Agent retained tasks after completion");
    verifyCallResultPairs(messages(*agent));
  }
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  try {
    QTemporaryDir root;
    check(root.isValid(), "Temporary resource directory");
    GlobalContext global{ResourceManager{root.filePath("Resources")}};
    verifyProvider(global);
    verifyPageTypes(global);
    verifyPageTools(global);
    verifyToolVisibility(global);
    TestProvider provider;
    std::vector<tool> tools;
    tools.emplace_back(tool_define{.tool = "foreground",
                                   .description = "Foreground tool",
                                   .tool_schema = "{}",
                                   .tool_function = &deferredTool});
    tools.emplace_back(tool_define{.tool = "background",
                                   .description = "Background tool",
                                   .tool_schema = "{}",
                                   .tool_function = async<&deferredTool>});
    session owner(global, std::move(tools), QUuid::createUuid(),
                  SessionContext{.workingDirectory = "/main-workspace"});
    auto &agent = owner.mainAgent();
    ModelSpec model{"test", QStringLiteral("Test"), provider};
    model.capabilities.tools = true;
    agent.setModel(model);

    int finishedRuns = 0;
    int canceledRuns = 0;
    std::optional<LLMError> failure;
    std::string delta;
    QObject::connect(&agent.notifications(), &AgentNotifications::finished,
                     &app, [&](const LLMOutput &) { ++finishedRuns; });
    QObject::connect(&agent.notifications(), &AgentNotifications::canceled,
                     &app, [&] { ++canceledRuns; });
    QObject::connect(&agent.notifications(), &AgentNotifications::failed, &app,
                     [&](const LLMError &error) { failure = error; });
    QObject::connect(&agent.notifications(), &AgentNotifications::textDelta,
                     &app, [&](const std::string &text) { delta += text; });

    using Dispatch = void(AgentImpl &, AgentEvent);
    static int dispatched = 0;
    check(Agent::reflection_info.replace_method<Dispatch>(
              "dispatch",
              +[](AgentImpl &impl, AgentEvent event) {
                ++dispatched;
                impl.dispatch(std::move(event));
              }),
          "Unable to install agent dispatch hook");

    using Build = LLMRequest(const ContextBuilderImpl &, const ContextSource &,
                             GenerationOptions, std::vector<ToolDefinition>);
    static const session *builtOwner = nullptr;
    static QUuid builtSession, builtAgent;
    static AgentRound builtRound;
    check(
        ContextBuilder::reflection_info.replace_method<Build>(
            "buildContext",
            +[](const ContextBuilderImpl &builder, const ContextSource &source,
                GenerationOptions options, std::vector<ToolDefinition> tools) {
              builtOwner = &source.currentSession;
              builtSession = source.sessionId;
              builtAgent = source.agentId;
              builtRound = source.round;
              auto request = builder.buildContext(source, std::move(options),
                                                  std::move(tools));
              request.input.messages.insert(
                  request.input.messages.begin(),
                  LLMMessage{Role::Developer, {{std::string("temporary")}}});
              return request;
            }),
        "Unable to install context builder hook");
    auto initial = input("start");
    initial.options.requiredTool = "foreground";
    check(agent.submit(initial), "Initial user submission rejected");
    check(agent.state() == AgentStateKind::WaitingModel &&
              provider.requests.size() == 1,
          "Agent did not start inference");
    const auto firstRound =
        std::get<AgentWaitingModel>(agent.stateData()).round;
    check(builtOwner == &owner && builtSession == owner.sessionId() &&
              builtAgent == agent.agentId() && builtRound == firstRound &&
              provider.requests.front().options.requiredTool == "foreground" &&
              provider.requests.front().input.messages.size() == 2 &&
              provider.requests.front().input.messages.front().role ==
                  Role::Developer &&
              messages(agent).size() == 1 &&
              messages(agent).front().messageId == initial.message.messageId,
          "Context hook changed history or lost the first round identity");
    check(provider.requests.front().tools.size() == 4 &&
              provider.requests.front().tools[2].name == "yield" &&
              provider.requests.front().tools[3].name == "wait",
          "Built-in task controls not advertised");
    provider.finish(
        toolOutput({call("a", "background"), call("b", "background"),
                    call("f", "foreground")}));
    waitFor([&] { return agent.state() == AgentStateKind::WaitingTools; });
    check(agent.activeToolCount() == 3 && agent.asyncTasks().size() == 2,
          "Foreground or background calls not tracked");
    const auto firstBatchMessageId = messages(agent).back().messageId;
    auto fgInvocation = takeInvocation("f", owner, global);
    check(fgInvocation.agent == &agent &&
              fgInvocation.messageId == firstBatchMessageId &&
              fgInvocation.round == firstRound && !fgInvocation.taskId &&
              fgInvocation.workingDirectory == "/main-workspace",
          "Foreground tool received wrong ToolContext");
    fgInvocation.output({.content = {{std::string("foreground result")}}});
    waitFor([&] { return provider.requests.size() == 2; });
    check(
        ContextBuilder::reflection_info.restore_method<Build>("buildContext") &&
            builtRound.roundId == 2 &&
            provider.requests.back().input.messages.size() ==
                messages(agent).size() + 1 &&
            !provider.requests.back().options.requiredTool &&
            provider.requests.back().options.toolChoice == ToolChoice::Auto,
        "Continuation did not rebuild context and release the forced tool");
    const auto beforeStale = messages(agent).size();
    agent.dispatch(AgentEvent{AgentModelFinished{firstRound, answer("stale")}});
    check(messages(agent).size() == beforeStale &&
              agent.state() == AgentStateKind::WaitingModel,
          "Late model event was accepted by a newer round");
    const auto taskA = status(toolResult(messages(agent).back(), 0))
                           .value("task_id")
                           .toString();
    const auto taskB = status(toolResult(messages(agent).back(), 1))
                           .value("task_id")
                           .toString();
    check(!taskA.isEmpty() && !taskB.isEmpty() && taskA != taskB &&
              resultText(toolResult(messages(agent).back(), 2)) ==
                  "foreground result",
          "Background acknowledgement or foreground result order changed");

    provider.finish(toolOutput({call("y1", "yield")}));
    waitFor([&] { return agent.state() == AgentStateKind::Yielding; });
    auto bInvocation = takeInvocation("b", owner, global);
    check(bInvocation.agent == &agent &&
              bInvocation.messageId == firstBatchMessageId &&
              bInvocation.round == firstRound &&
              bInvocation.taskId == taskB.toStdString(),
          "Async tool B received wrong ToolContext");
    bInvocation.output({.content = {{std::string("second done")}}});
    waitFor([&] { return provider.requests.size() == 3; });
    const auto &firstYield = toolResult(messages(agent).back(), 0);
    check(firstYield.callId == "y1" &&
              status(firstYield).value("task_id") == taskB &&
              resultText(firstYield, 1) == "second done",
          "Yield did not consume the first completed task");

    const auto historySize = messages(agent).size();
    auto aInvocation = takeInvocation("a", owner, global);
    check(aInvocation.agent == &agent &&
              aInvocation.messageId == firstBatchMessageId &&
              aInvocation.round == firstRound &&
              aInvocation.taskId == taskA.toStdString(),
          "Async tool A received wrong ToolContext");
    aInvocation.output({.content = {{std::string("first done")}}});
    waitFor([&] {
      return agent.asyncTasks().size() == 1 &&
             agent.asyncTasks().front().result.has_value();
    });
    check(agent.state() == AgentStateKind::WaitingModel &&
              messages(agent).size() == historySize,
          "Background result interrupted an in-flight model request");
    provider.finish(toolOutput({call("y2", "yield")}));
    waitFor([&] { return provider.requests.size() == 4; });
    check(status(toolResult(messages(agent).back(), 0)).value("task_id") ==
                  taskA &&
              agent.asyncTasks().empty(),
          "Ready task was not consumed immediately");

    provider.finish(
        toolOutput({call("c", "background"), call("f2", "foreground"),
                    call("y3", "yield")}));
    waitFor([&] { return agent.state() == AgentStateKind::Yielding; });
    check(agent.submit(input("new user input")),
          "Yield did not accept user input");
    check(agent.state() == AgentStateKind::WaitingTools &&
              provider.requests.size() == 4,
          "User input bypassed a pending foreground call");
    completeTool("f2", "foreground after wake", owner, global);
    waitFor([&] { return provider.requests.size() == 5; });
    const auto &afterWake = messages(agent);
    check(afterWake.back().role == Role::User &&
              std::get<std::string>(afterWake.back().items.front().data) ==
                  "new user input" &&
              status(toolResult(afterWake[afterWake.size() - 2], 2))
                      .value("status") == "user_input",
          "User wake did not close yield and append user input in order");
    completeTool("c", "background after wake", owner, global);
    waitFor([&] { return agent.asyncTasks().front().result.has_value(); });
    provider.finish(toolOutput({call("y4", "yield")}));
    waitFor([&] { return provider.requests.size() == 6; });
    check(resultText(toolResult(messages(agent).back(), 0), 1) ==
              "background after wake",
          "User wake discarded the background result");
    provider.finish(answer("done"));
    waitFor([&] {
      return agent.state() == AgentStateKind::Idle && finishedRuns == 1;
    });
    verifyCallResultPairs(messages(agent));

    check(agent.submit(input("empty yield")), "New run rejected");
    provider.finish(
        toolOutput({call("unknown", "missing"), call("empty", "yield")}));
    waitFor([&] { return provider.requests.size() == 8; });
    check(toolResult(messages(agent).back(), 0).isError &&
              status(toolResult(messages(agent).back(), 1)).value("status") ==
                  "no_pending_tasks",
          "Yield without tasks did not complete");
    provider.finish(answer("empty done"));
    waitFor([&] { return finishedRuns == 2; });

    check(agent.submit(input("cancel")), "Cancel run start rejected");
    provider.finish(
        toolOutput({call("d", "background"), call("f3", "foreground"),
                    call("y5", "yield")}));
    waitFor([&] { return agent.state() == AgentStateKind::Yielding; });
    agent.cancel();
    check(agent.state() == AgentStateKind::Cancelling &&
              agent.activeToolCount() == 2,
          "Cancellation did not track running tools");
    check(toolResult(messages(agent).back(), 1).isError &&
              toolResult(messages(agent).back(), 2).isError,
          "Cancellation left calls unanswered");
    completeTool("f3", "late foreground", owner, global);
    waitFor([&] { return agent.activeToolCount() == 1; });
    check(agent.state() == AgentStateKind::Cancelling,
          "Cancellation finished before running tools");
    completeTool("d", "late background", owner, global);
    waitFor([&] {
      return agent.state() == AgentStateKind::Idle && canceledRuns == 1;
    });
    check(agent.asyncTasks().empty(),
          "Cancelled background result remained available");
    verifyCallResultPairs(messages(agent));

    check(agent.submit(input("failure")), "Failure run start rejected");
    provider.fail();
    waitFor([&] { return failure.has_value(); });
    check(agent.state() == AgentStateKind::Idle &&
              failure->code == LLMErrorCode::Network,
          "Provider failure did not terminate run correctly");

    model.capabilities.streaming = true;
    agent.setModel(model);
    check(agent.submit(input("stream")) && provider.stream &&
              provider.stream->started,
          "Stream model was not started");
    const auto beforeStream = messages(agent).size();
    emit provider.stream->textDelta("stream text");
    waitFor([&] { return delta == "stream text"; });
    check(messages(agent).size() == beforeStream,
          "Partial model output was committed to history");
    emit provider.stream->finished(answer("stream text"));
    waitFor([&] {
      return finishedRuns == 3 && agent.state() == AgentStateKind::Idle;
    });
    check(messages(agent).size() == beforeStream + 1,
          "Final stream output not committed");
    verifyCallResultPairs(messages(agent));

    model.capabilities.streaming = false;
    agent.setModel(model);
    const auto beforeBackground = provider.requests.size();
    check(agent.submit(input("background across runs")),
          "Background run start rejected");
    provider.finish(toolOutput({call("e", "background")}));
    waitFor([&] { return provider.requests.size() == beforeBackground + 2; });
    provider.finish(answer("background launched"));
    waitFor([&] {
      return finishedRuns == 4 && agent.state() == AgentStateKind::Idle;
    });
    check(agent.activeToolCount() == 1,
          "Finishing a run discarded an active background task");
    completeTool("e", "cross-run result", owner, global);
    waitFor([&] {
      return agent.asyncTasks().size() == 1 &&
             agent.asyncTasks().front().result.has_value();
    });
    check(agent.submit(input("collect previous task")),
          "New run with a ready background task rejected");
    provider.finish(toolOutput({{"bad1", "yield", R"({"id":"wrong"})"},
                                {"bad2", "yield", "[]"},
                                {"bad3", "yield", "{"},
                                {"bad4", "yield", ""}}));
    waitFor([&] { return provider.requests.size() == beforeBackground + 4; });
    for (size_t i = 0; i < 4; ++i) {
      const auto &error = toolResult(messages(agent).back(), i);
      check(error.isError &&
                status(error).value("status") == "invalid_arguments",
            "Invalid yield arguments accepted");
    }
    check(agent.asyncTasks().size() == 1, "Invalid yield consumed a result");
    provider.finish(toolOutput({call("y6", "yield")}));
    waitFor([&] { return provider.requests.size() == beforeBackground + 5; });
    check(resultText(toolResult(messages(agent).back(), 0), 1) ==
              "cross-run result",
          "Yield could not consume a background task from a previous run");
    provider.finish(answer("collected"));
    waitFor([&] {
      return finishedRuns == 5 && agent.state() == AgentStateKind::Idle;
    });
    verifyCallResultPairs(messages(agent));

    const auto beforeWait = provider.requests.size();
    check(agent.submit(input("wait for specific handles")),
          "Wait test run rejected");
    provider.finish(
        toolOutput({call("wa", "background"), call("wb", "background"),
                    call("wc", "background")}));
    waitFor([&] {
      return provider.requests.size() == beforeWait + 2 &&
             invocations.size() == 3;
    });
    check(agent.state() == AgentStateKind::WaitingModel &&
              std::ranges::all_of(invocations,
                                  [](const Invocation &invocation) {
                                    return invocation.startState ==
                                           AgentStateKind::WaitingModel;
                                  }),
          "Async wrapper invoked a tool before continuing inference");
    const auto &acknowledgements = messages(agent).back();
    const auto handleA =
        status(toolResult(acknowledgements, 0)).value("task_id").toString();
    const auto handleC =
        status(toolResult(acknowledgements, 2)).value("task_id").toString();
    provider.finish(toolOutput({waitCall("wait_a", handleA)}));
    waitFor([&] { return agent.state() == AgentStateKind::Yielding; });
    completeTool("wb", "B", owner, global);
    completeTool("wc", "C", owner, global);
    waitFor([&] { return agent.activeToolCount() == 1; });
    check(agent.state() == AgentStateKind::Yielding &&
              provider.requests.size() == beforeWait + 2,
          "Unrelated async results completed a targeted wait");
    completeTool("wa", "A", owner, global);
    waitFor([&] { return provider.requests.size() == beforeWait + 3; });
    const auto &waited = toolResult(messages(agent).back(), 0);
    check(waited.callId == "wait_a" && waited.name == "wait" &&
              status(waited).value("task_id") == handleA &&
              resultText(waited, 1) == "A",
          "Wait did not return the requested task result");
    provider.finish(toolOutput(
        {waitCall("wait_c", handleC), call("yield_b", "yield"),
         waitCall("wait_again", handleA), call("invalid_wait", "wait")}));
    waitFor([&] { return provider.requests.size() == beforeWait + 4; });
    const auto &collected = messages(agent).back();
    check(resultText(toolResult(collected, 0), 1) == "C" &&
              resultText(toolResult(collected, 1), 1) == "B" &&
              toolResult(collected, 2).isError &&
              status(toolResult(collected, 2)).value("status") ==
                  "unknown_task" &&
              toolResult(collected, 3).isError &&
              status(toolResult(collected, 3)).value("status") ==
                  "invalid_arguments" &&
              agent.asyncTasks().empty(),
          "Wait did not consume exactly its task or report invalid handles");
    provider.finish(toolOutput({call("wd", "background")}));
    waitFor([&] {
      return provider.requests.size() == beforeWait + 5 &&
             invocations.size() == 1;
    });
    const auto handleD = status(toolResult(messages(agent).back(), 0))
                             .value("task_id")
                             .toString();
    provider.finish(toolOutput({waitCall("wait_d", handleD)}));
    waitFor([&] { return agent.state() == AgentStateKind::Yielding; });
    check(agent.submit(input("interrupt wait")) &&
              agent.state() == AgentStateKind::WaitingModel &&
              status(toolResult(messages(agent)[messages(agent).size() - 2], 0))
                      .value("status") == "user_input",
          "User input did not interrupt wait");
    completeTool("wd", "D", owner, global);
    waitFor([&] { return agent.activeToolCount() == 0; });
    provider.finish(toolOutput({waitCall("wait_d_again", handleD)}));
    waitFor([&] { return provider.requests.size() == beforeWait + 7; });
    check(resultText(toolResult(messages(agent).back(), 0), 1) == "D" &&
              agent.asyncTasks().empty(),
          "Interrupted wait discarded the task");
    provider.finish(answer("wait done"));
    waitFor([&] { return agent.state() == AgentStateKind::Idle; });
    verifyCallResultPairs(messages(agent));

    const auto beforeWaitCancel = provider.requests.size();
    check(agent.submit(input("cancel targeted wait")),
          "Wait cancellation run rejected");
    provider.finish(toolOutput({call("we", "background")}));
    waitFor([&] {
      return provider.requests.size() == beforeWaitCancel + 2 &&
             invocations.size() == 1;
    });
    const auto handleE = status(toolResult(messages(agent).back(), 0))
                             .value("task_id")
                             .toString();
    provider.finish(toolOutput({waitCall("wait_e", handleE)}));
    waitFor([&] { return agent.state() == AgentStateKind::Yielding; });
    agent.cancel();
    check(agent.state() == AgentStateKind::Cancelling &&
              agent.activeToolCount() == 1 &&
              toolResult(messages(agent).back(), 0).isError,
          "Cancellation did not close wait and track the actual async task");
    completeTool("we", "late E", owner, global);
    waitFor([&] { return agent.state() == AgentStateKind::Idle; });
    check(agent.asyncTasks().empty() && invocations.empty(),
          "Cancelled wait retained an async invocation");
    verifyCallResultPairs(messages(agent));

    TestProvider cancelProvider;
    std::vector<tool> cancelTools;
    cancelTools.emplace_back(tool_define{.tool = "cancel_from_tool",
                                         .tool_schema = "{}",
                                         .tool_function = &cancelFromTool});
    session cancelOwner(global, std::move(cancelTools));
    auto &cancelAgent = cancelOwner.mainAgent();
    cancelAgent.setModel(
        ModelSpec{"cancel-model", QStringLiteral("Cancel"), cancelProvider});
    check(cancelAgent.submit(input("cancel inside tool")),
          "Reentrant cancellation run rejected");
    check(cancelProvider.requests.front().tools.size() == 1,
          "Task controls advertised for an ordinary-only agent");
    cancelProvider.finish(
        toolOutput({call("cancel_call", "cancel_from_tool")}));
    waitFor([&] {
      return cancelAgent.state() == AgentStateKind::Idle &&
             cancelAgent.activeToolCount() == 0;
    });
    verifyCallResultPairs(messages(cancelAgent));
    check(cancelProvider.requests.size() == 1 &&
              toolResult(messages(cancelAgent).back(), 0).isError,
          "Reentrant cancellation did not stop the current batch");

    check(Agent::reflection_info.restore_method<Dispatch>("dispatch") &&
              dispatched > 20,
          "Asynchronous events bypassed the reflected dispatcher");
    check(invocations.empty() && agent.activeToolCount() == 0,
          "Abandoned tool invocation");
    for (auto reason : {FinishReason::Unknown, FinishReason::Completed,
                        FinishReason::ToolCall}) {
      auto request = input("invalid finish or limit");
      request.options.maxToolRounds = reason == FinishReason::ToolCall ? 0 : 1;
      failure.reset();
      check(agent.submit(std::move(request)), "Guard test rejected");
      auto response = toolOutput({call("guard", "foreground")});
      response.finishReason = reason;
      provider.finish(std::move(response));
      waitFor([&] { return failure.has_value(); });
      check(invocations.empty() && agent.state() == AgentStateKind::Idle &&
                toolResult(messages(agent).back(), 0).isError,
            "Invalid tool round executed");
      verifyCallResultPairs(messages(agent));
    }
    auto preference = input("generation preference");
    preference.options.toolChoice = ToolChoice::None;
    check(agent.submit(std::move(preference)), "Tool preference rejected");
    check(provider.requests.back().options.toolChoice == ToolChoice::None,
          "Generation preference not forwarded");
    provider.finish(toolOutput({call("visible", "foreground")}));
    waitFor([&] { return !invocations.empty(); });
    completeTool("visible", "ok", owner, global);
    waitFor([&] { return agent.state() == AgentStateKind::WaitingModel; });
    provider.finish(answer("done"));
    waitFor([&] { return agent.state() == AgentStateKind::Idle; });
    auto many = input("batch");
    many.options.maxToolRounds = 2;
    check(agent.submit(std::move(many)), "Multi-task run rejected");
    std::vector<ToolCall> launches, collect;
    for (int i = 0; i < 32; ++i)
      launches.push_back(call(std::to_string(i), "background"));
    provider.finish(toolOutput(std::move(launches)));
    waitFor([&] { return invocations.size() == 32; });
    for (int i = 31; i >= 0; --i) {
      if (i % 2 == 0)
        collect.push_back(
            waitCall("wait" + std::to_string(i),
                     QString::fromStdString(agent.asyncTasks()[i].taskId)));
      completeTool(std::to_string(i), std::to_string(i), owner, global);
    }
    waitFor([&] { return agent.activeToolCount() == 0; });
    for (int i = 0; i < 16; ++i)
      collect.push_back(call("yield" + std::to_string(i), "yield"));
    auto count = provider.requests.size();
    provider.finish(toolOutput(std::move(collect)));
    waitFor([&] { return provider.requests.size() == count + 1; });
    for (int i = 0; i < 16; ++i) {
      check(resultText(toolResult(messages(agent).back(), i), 1) ==
                    std::to_string(30 - 2 * i) &&
                resultText(toolResult(messages(agent).back(), 16 + i), 1) ==
                    std::to_string(31 - 2 * i),
            "Task index lost completion order during compaction");
    }
    failure.reset();
    provider.finish(toolOutput({call("over-budget", "background")}));
    waitFor([&] { return failure.has_value(); });
    check(invocations.empty() && agent.asyncTasks().empty(),
          "Round limit started another task");
    verifyCallResultPairs(messages(agent));
    verifyAgentIsolation(global);
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

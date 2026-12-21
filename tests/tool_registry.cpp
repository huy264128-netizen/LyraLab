#include "tool/toolContext.hpp"
#include "tool/toolResultEmitter.hpp"
#include "tool/tool_define.hpp"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using lyra::ToolOutputCallback;
using lyra::desktop::ToolCall;
using lyra::desktop::ToolResult;

namespace tools {

inline const lyra::session *lastSession = nullptr;
inline const lyra::desktop::Agent *lastAgent = nullptr;
inline const lyra::GlobalContext *lastGlobal = nullptr;
inline const lyra::desktop::ResourceManager *lastResources = nullptr;

bool hasProject(const lyra::desktop::Agent &agent) {
  return !agent.owningSessionView().context().projectId.empty();
}

[[= lyra::ToolMeta{
    .name = "echo",
    .description = "Echo the input payload back",
    .schema = R"({"type":"object","properties":{"text":{"type":"string"}}})",
    .visibility = &hasProject,
}]] void echoTool(ToolCall input, ToolOutputCallback output,
                  lyra::ToolContext &context) {
  lastSession = &context.currentSession();
  lastAgent = &context.agent;
  lastGlobal = &context.global();
  lastResources = &context.resources();
  output({.content = {{"echo:" + input.arguments}}});
}

[[= lyra::ToolMeta{.description = "Uses C++ identifier as default name"}]] void
    defaultNamedTool(ToolCall input, ToolOutputCallback output,
                     lyra::ToolContext &context) {
  lastSession = &context.currentSession();
  lastAgent = &context.agent;
  lastGlobal = &context.global();
  lastResources = &context.resources();
  output({.content = {{"default:" + input.arguments}}});
}

void unannotatedTool(ToolCall input, ToolOutputCallback output,
                     lyra::ToolContext &context) {
  lastSession = &context.currentSession();
  lastAgent = &context.agent;
  lastGlobal = &context.global();
  lastResources = &context.resources();
  output({.content = {{"plain:" + input.arguments}}});
}

[[= lyra::ToolMeta{.name = "overloaded_tool",
                   .description = "Only void(ToolCall, ToolOutputCallback, "
                                  "ToolContext &) overload"}]] void
    overloaded(ToolCall input, ToolOutputCallback output,
               lyra::ToolContext &context) {
  lastSession = &context.currentSession();
  lastAgent = &context.agent;
  lastGlobal = &context.global();
  lastResources = &context.resources();
  output({.content = {{"overload:" + input.arguments}}});
}

std::string overloaded(std::string args) { return args; }

int overloaded(int value) { return value * 2; }

[[= lyra::ToolIgnore{}]] void ignoredHelper(ToolCall input,
                                            ToolOutputCallback output,
                                            lyra::ToolContext &) {
  output({.content = {{std::move(input.arguments)}}});
}

void missingSession(ToolCall input, ToolOutputCallback output) {
  output({.content = {{std::move(input.arguments)}}});
}

void legacySessionTool(ToolCall input, ToolOutputCallback output,
                       lyra::session &) {
  output({.content = {{std::move(input.arguments)}}});
}

[[= lyra::ToolIgnore{}]] void asyncImplementation(ToolCall input,
                                                  ToolOutputCallback output,
                                                  lyra::ToolContext &context) {
  lastSession = &context.currentSession();
  lastAgent = &context.agent;
  lastGlobal = &context.global();
  lastResources = &context.resources();
  QThreadPool::globalInstance()->start(
      [input = std::move(input), output = std::move(output)] {
        output({.callId = "incorrect-id",
                .content = {{"async:" + input.arguments}}});
        output({.content = {{std::string("duplicate")}}});
      });
}

[[= lyra::ToolMeta{.description =
                       "Wrapped async tool"}]] inline constexpr auto asyncTool =
    lyra::async<&asyncImplementation>;

void failingTool(ToolCall, ToolOutputCallback, lyra::ToolContext &) {
  throw std::runtime_error("tool failed");
}

int differentSignature(int value) { return value + 1; }

template <typename T> T templateHelper(T value) { return value; }

struct NonFunctionType {};

inline int nonFunctionVariable = 42;

namespace dream {
[[= lyra::ToolMeta{.name = "dream_echo",
                   .visibility = &hasProject}]] inline constexpr auto dreamEcho =
    lyra::async<&echoTool>;
} // namespace dream

namespace nested {
void nestedTool(ToolCall input, ToolOutputCallback output,
                lyra::ToolContext &) {
  output({.content = {{std::move(input.arguments)}}});
}
} // namespace nested

} // namespace tools

// Include tool_reg.cpp after declaring the test tools in namespace tools so
// members_of(^^tools, ...) sees the complete test namespace.
#include "tool/tool_reg.cpp"

namespace {

lyra::tool *findTool(std::vector<lyra::tool> &tools, const std::string &name) {
  auto it = std::find_if(tools.begin(), tools.end(), [&](const lyra::tool &t) {
    return t.wrapped_object().tool == name;
  });
  return it == tools.end() ? nullptr : &*it;
}

bool matchesResult(const ToolResult &result, const ToolCall &call,
                   const std::string &expected, bool isError = false) {
  if (result.callId != call.id || result.name != call.name ||
      result.isError != isError || result.content.size() != 1)
    return false;
  const auto *text = std::get_if<std::string>(&result.content.front().data);
  return text && *text == expected;
}

bool completesWith(lyra::tool &tool, lyra::session &session, std::string args,
                   const std::string &expected, bool isError = false) {
  ToolCall call{.id = "call_" + args,
                .name = tool.wrapped_object().tool,
                .arguments = std::move(args)};
  lyra::ToolContext context{session.mainAgent()};
  std::optional<ToolResult> result;
  tool.execute_tool(
      call, [&](ToolResult value) { result = std::move(value); }, context);
  return result && matchesResult(*result, call, expected, isError);
}

bool matchesContext(const lyra::session &expectedSession,
                    const lyra::GlobalContext &expectedGlobal) {
  return tools::lastSession == &expectedSession &&
         tools::lastAgent == &expectedSession.mainAgent() &&
         tools::lastGlobal == &expectedGlobal &&
         tools::lastResources == &expectedGlobal.resources;
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir dir;
  if (!dir.isValid()) {
    return 18;
  }
  lyra::GlobalContext global{
      lyra::desktop::ResourceManager{dir.filePath("resources")}};
  lyra::session firstSession(global);
  lyra::session secondSession(global);

  auto dream = lyra::dreamTools();
  auto chat = lyra::chatTools();
  auto pages = lyra::pageTools();
  auto web = lyra::webTools();
  auto webView = lyra::webViewTools();
#ifdef LYRALAB_HAS_BROWSER
#ifdef LYRALAB_USE_WEBVIEW
  if (!web.empty() || webView.size() != 16)
    return 32;
  const auto &active = webView;
  constexpr auto prefix = "webview_";
#else
  if (!webView.empty() || web.size() != 29)
    return 32;
  const auto &active = web;
  constexpr auto prefix = "web_";
#endif
  for (const auto &entry : active) {
    const auto &name = entry.wrapped_object().tool;
    if (!name.starts_with(prefix) || !findTool(chat, name) ||
        findTool(dream, name) || entry.is_show(firstSession.mainAgent()))
      return 33;
  }
#else
  if (!web.empty() || !webView.empty())
    return 34;
#endif
  if (pages.size() != 9)
    return 30;
  for (auto name : {"get_page_infos", "get_page"}) {
    auto *entry = findTool(chat, name);
    if (!entry || !findTool(pages, name) || findTool(dream, name) ||
        !entry->is_show(firstSession.mainAgent()))
      return 35;
  }
  for (auto name : {"page_list", "page_info", "page_create", "page_acquire",
                    "page_release", "page_close", "page_set_uri"}) {
    auto *entry = findTool(chat, name);
    if (!entry || !findTool(pages, name) || findTool(dream, name) ||
        entry->is_show(firstSession.mainAgent()))
      return 31;
  }
  auto *dreamEcho = findTool(dream, "dream_echo");
  if (!dreamEcho ||
      !std::holds_alternative<lyra::AsyncTool>(
          dreamEcho->wrapped_object().tool_function) ||
      findTool(chat, "dream_echo") || findTool(dream, "echo") ||
      findTool(dream, "memory_remember") || findTool(dream, "memory_forget") ||
      !findTool(chat, "memory_remember") || !findTool(chat, "memory_forget"))
    return 19;
  for (auto name : {"memory_read", "memory_search"}) {
    if (!findTool(chat, name) || !findTool(dream, name))
      return 20;
  }
  auto custom = lyra::toolsFrom<^^tools::nested, ^^tools::memory>();
  if (!findTool(custom, "nestedTool") || !findTool(custom, "memory_read") ||
      findTool(custom, "memory_forget") || findTool(custom, "dream_echo"))
    return 21;
  auto reads = lyra::memoryTools();
  auto notes = lyra::memoryNoteTools();
  if (!findTool(reads, "memory_search") || !findTool(reads, "memory_read") ||
      findTool(reads, "memory_remember") || findTool(reads, "memory_forget") ||
      !findTool(notes, "memory_remember") ||
      !findTool(notes, "memory_forget") || findTool(notes, "memory_search") ||
      findTool(notes, "memory_read"))
    return 23;

  auto extensions = lyra::toolsFrom<^^tools::dream>();
  const auto readCount = reads.size();
  auto combined =
      lyra::mergeTools(reads, std::vector<lyra::tool>{}, extensions, notes);
  if (reads.size() != readCount ||
      combined.size() != readCount + extensions.size() + notes.size() ||
      combined[readCount].wrapped_object().tool != "dream_echo" ||
      !std::holds_alternative<lyra::AsyncTool>(
          combined[readCount].wrapped_object().tool_function) ||
      !findTool(combined, "memory_forget"))
    return 24;
  const auto *combinedStorage = combined.data();
  auto &mixed = firstSession.createAgent(std::move(combined));
  if (mixed.tools().data() != combinedStorage ||
      mixed.tools().front().wrapped_object().tool !=
          reads.front().wrapped_object().tool)
    return 25;
  try {
    firstSession.createAgent(lyra::mergeTools(reads, lyra::memoryTools()));
    return 26;
  } catch (const std::invalid_argument &) {
    // Duplicates must reach the existing per-Agent validation.
  }
  if (chat.size() < 4) {
    return 1;
  }

  firstSession.context().projectId = "project";
  auto *echo = findTool(chat, "echo");
  if (!echo) {
    return 2;
  }
  if (!echo->is_show(firstSession.mainAgent()) ||
      echo->is_show(secondSession.mainAgent()) ||
      !mixed.tools()[readCount].is_show(mixed) ||
      dreamEcho->is_show(secondSession.mainAgent()) ||
      !reads.front().is_show(secondSession.mainAgent()))
    return 27;

  using Show = bool(const lyra::tool_define &, const lyra::desktop::Agent &);
  if (!lyra::tool::reflection_info.replace_method<Show>(
          "is_show", +[](const lyra::tool_define &impl,
                         const lyra::desktop::Agent &agent) {
            return !impl.is_show(agent);
          }))
    return 28;
  const bool hidden = !echo->is_show(firstSession.mainAgent());
  if (!lyra::tool::reflection_info.restore_method<Show>("is_show") || !hidden)
    return 29;

  if (echo->wrapped_object().description != "Echo the input payload back" ||
      echo->wrapped_object().tool_schema !=
          R"({"type":"object","properties":{"text":{"type":"string"}}})" ||
      !completesWith(*echo, firstSession, "hi", "echo:hi") ||
      !matchesContext(firstSession, global)) {
    return 3;
  }

  auto *defaultNamed = findTool(chat, "defaultNamedTool");
  if (!defaultNamed) {
    return 4;
  }
  if (defaultNamed->wrapped_object().description !=
          "Uses C++ identifier as default name" ||
      defaultNamed->wrapped_object().tool_schema != "{}" ||
      !completesWith(*defaultNamed, secondSession, "abc", "default:abc") ||
      !matchesContext(secondSession, global)) {
    return 5;
  }

  auto *unannotated = findTool(chat, "unannotatedTool");
  if (!unannotated) {
    return 6;
  }
  if (!unannotated->wrapped_object().description.empty() ||
      unannotated->wrapped_object().tool_schema != "{}" ||
      !completesWith(*unannotated, firstSession, "xyz", "plain:xyz") ||
      !matchesContext(firstSession, global)) {
    return 7;
  }

  auto *overloaded = findTool(chat, "overloaded_tool");
  if (!overloaded ||
      !completesWith(*overloaded, secondSession, "123", "overload:123") ||
      !matchesContext(secondSession, global)) {
    return 8;
  }

  if (findTool(chat, "ignoredHelper") != nullptr ||
      findTool(chat, "missingSession") != nullptr ||
      findTool(chat, "legacySessionTool") != nullptr ||
      findTool(chat, "nestedTool") != nullptr) {
    return 9;
  }

  auto secondChat = lyra::chatTools();
  if (chat.size() != secondChat.size() || chat.data() == secondChat.data()) {
    return 10;
  }

  auto *async = findTool(chat, "asyncTool");
  lyra::ToolResultEmitter emitter;
  std::optional<ToolResult> asyncResult;
  int deliveries = 0;
  bool onReceiverThread = false;
  QObject::connect(&emitter, &lyra::ToolResultEmitter::finished, &app,
                   [&](ToolResult result) {
                     ++deliveries;
                     onReceiverThread =
                         QThread::currentThread() == app.thread();
                     asyncResult = std::move(result);
                   });
  ToolCall asyncCall{
      .id = "async_call", .name = "asyncTool", .arguments = "42"};
  if (!async ||
      !std::holds_alternative<lyra::AsyncTool>(
          async->wrapped_object().tool_function) ||
      async->wrapped_object().description != "Wrapped async tool" ||
      findTool(chat, "asyncImplementation"))
    return 12;
  lyra::ToolContext asyncContext{secondSession.mainAgent()};
  async->execute_tool(asyncCall, emitter.callback(), asyncContext);
  QThreadPool::globalInstance()->waitForDone();
  if (asyncResult)
    return 13;
  QCoreApplication::processEvents();
  if (!asyncResult || !matchesResult(*asyncResult, asyncCall, "async:42") ||
      deliveries != 1 || !onReceiverThread ||
      !matchesContext(secondSession, global))
    return 14;

  ToolOutputCallback lateCallback;
  {
    lyra::ToolResultEmitter temporary;
    lateCallback = temporary.callback();
  }
  lateCallback({});

  auto *failing = findTool(chat, "failingTool");
  lyra::tool missing(lyra::tool_define{.tool = "missing"});
  if (!failing ||
      !completesWith(*failing, firstSession, "fail", "tool failed", true) ||
      !completesWith(missing, firstSession, "fail",
                     "Tool implementation is missing", true))
    return 15;

  using Execute = void(lyra::tool_define &, ToolCall, ToolOutputCallback,
                       lyra::ToolContext &);
  static bool hookCalled = false;
  if (!lyra::tool::reflection_info.replace_method<Execute>(
          "execute_tool",
          +[](lyra::tool_define &impl, ToolCall input,
              ToolOutputCallback callback, lyra::ToolContext &context) {
            hookCalled = true;
            impl.execute_tool(std::move(input), std::move(callback), context);
          }))
    return 16;
  const bool hooked = completesWith(*echo, firstSession, "hook", "echo:hook");
  if (!lyra::tool::reflection_info.restore_method<Execute>("execute_tool") ||
      !hooked || !hookCalled)
    return 17;

  // Prebuilt groups require no reflection and can also extend a reflected set.
  const std::vector<lyra::tool> preset{
      lyra::tool(lyra::tool_define{.tool = "preset",
                                   .tool_schema = "{}",
                                   .tool_function = &tools::defaultNamedTool})};
  std::vector<lyra::tool> plugin;
  plugin.emplace_back(lyra::tool_define{
      .tool = "manual",
      .description = "Local extension",
      .tool_schema = "{}",
      .tool_function = &tools::echoTool,
  });
  auto local = lyra::mergeTools(preset, plugin);
  if (plugin.size() != 1 || plugin.front().wrapped_object().tool != "manual")
    return 28;
  plugin.clear();
  if (local.size() != 2 || local.front().wrapped_object().tool != "preset" ||
      local.back().wrapped_object().tool != "manual" ||
      !completesWith(local.front(), firstSession, "ok", "default:ok") ||
      !completesWith(local.back(), firstSession, "ok", "echo:ok") ||
      !matchesContext(firstSession, global))
    return 11;
  local.front().wrapped_object().description = "Changed locally";
  if (!preset.front().wrapped_object().description.empty())
    return 27;

  chat = lyra::mergeTools(chat, local);
  const auto *storage = chat.data();
  auto &agent = firstSession.createAgent(std::move(chat));
  auto freshChat = lyra::chatTools();
  if (agent.tools().data() != storage ||
      agent.tools().back().wrapped_object().tool != "manual" ||
      findTool(secondChat, "manual") || findTool(freshChat, "manual") ||
      findTool(dream, "manual"))
    return 22;
  return 0;
}

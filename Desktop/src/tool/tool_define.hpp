#pragma once

#include "agent/agent.hpp"
#include "agent/types/toolTypes.hpp"
#include "tool/toolFwd.hpp"

#include <QMetaObject>
#include <QObject>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <functional>
#include <memory>
#include <meta>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace lyra {

struct ToolContext;

struct StaticString {
  const char *data = nullptr;
  std::size_t size = 0;

  consteval StaticString() = default;
  consteval StaticString(std::string_view sv)
      : data(std::define_static_string(sv)), size(sv.size()) {}
  consteval StaticString(const char *s)
      : StaticString(s ? std::string_view(s) : std::string_view{}) {}

  constexpr std::string_view view() const {
    return data ? std::string_view{data, size} : std::string_view{};
  }
  constexpr bool empty() const { return size == 0; }
};

using ToolVisibility = bool (*)(const desktop::Agent &);

struct ToolMeta {
  StaticString name{};
  StaticString description{};
  StaticString schema{"{}"};
  ToolVisibility visibility = nullptr;
};

struct ToolIgnore {};

using ToolOutputCallback = std::function<void(desktop::ToolResult)>;
using ToolFunction = void(desktop::ToolCall, ToolOutputCallback, ToolContext &);
using ToolFunctionPtr = ToolFunction *;

struct AsyncTool {
  ToolFunctionPtr function;

  // Start on a subsequent turn of the owning Qt event loop. Tools can access
  // the Session and its Qt objects on the same thread as ordinary tools.
  bool schedule(QObject &context, std::function<void()> operation) const {
    return QMetaObject::invokeMethod(&context, std::move(operation),
                                     Qt::QueuedConnection);
  }
};

template <ToolFunctionPtr Function> inline constexpr AsyncTool async{Function};

using ToolImplementation = std::variant<ToolFunctionPtr, AsyncTool>;

inline ToolFunctionPtr toolFunction(const ToolImplementation &implementation) {
  if (const auto *asynchronous = std::get_if<AsyncTool>(&implementation))
    return asynchronous->function;
  return std::get<ToolFunctionPtr>(implementation);
}

struct tool_define {
  std::string tool;
  std::string description;
  std::string tool_schema;
  ToolImplementation tool_function = ToolFunctionPtr{};
  ToolVisibility visibility = nullptr;

  bool is_show(const desktop::Agent &agent) const {
    return !visibility || visibility(agent);
  }

  void execute_tool(desktop::ToolCall input, ToolOutputCallback output,
                    ToolContext &context) {
    if (!output)
      throw std::invalid_argument("Tool output callback is required");

    auto completed = std::make_shared<std::atomic_bool>(false);
    auto finish = [completed, callId = input.id,
                   name = input.name.empty() ? tool : input.name,
                   output = std::move(output)](desktop::ToolResult result) {
      if (completed->exchange(true))
        return;
      result.callId = callId;
      result.name = name;
      output(std::move(result));
    };

    const auto function = toolFunction(tool_function);
    if (!function) {
      finish({.content = {{std::string("Tool implementation is missing")}},
              .isError = true});
      return;
    }

    try {
      function(std::move(input), finish, context);
    } catch (const std::exception &error) {
      if (completed->load())
        throw;
      finish({.content = {{std::string(error.what())}}, .isError = true});
    } catch (...) {
      if (completed->load())
        throw;
      finish({.content = {{std::string("Tool execution failed")}},
              .isError = true});
    }
  }
};

// Copy construction binds each reflected method proxy to its new owner.
template <typename... Groups>
  requires(sizeof...(Groups) > 0 &&
           (std::same_as<Groups, std::vector<tool>> && ...))
std::vector<tool> mergeTools(const Groups &...groups) {
  std::vector<tool> result;
  result.reserve((groups.size() + ...));
  auto append = [&result](const std::vector<tool> &group) {
    for (const auto &entry : group)
      result.emplace_back(entry);
  };
  (append(groups), ...);
  return result;
}

std::vector<tool> memoryTools();
std::vector<tool> memoryNoteTools();
std::vector<tool> pageTools();
std::vector<tool> webTools();
std::vector<tool> webViewTools();
std::vector<tool> chatTools();
std::vector<tool> dreamTools();

} // namespace lyra

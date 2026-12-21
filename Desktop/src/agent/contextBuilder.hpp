#pragma once

#include "agentState.hpp"
#include "history.hpp"
#include "memory/memoryTypes.hpp"

#include <utility>

namespace lyra {
class session;
}

namespace lyra::desktop {

// Borrowed for one model request. Hooks can select context by session/agent
// without needing mutable access to the session or its history.
struct ContextSource {
  const session &currentSession;
  QUuid sessionId;
  QUuid agentId;
  AgentRound round;
  const History &history;
  const ResourceManager &resources;
  const PinnedMemoryContext &memory;
};

class ContextBuilderImpl {
public:
  LLMRequest buildContext(const ContextSource &source,
                          GenerationOptions options,
                          std::vector<ToolDefinition> tools) const {
    // A forced first tool must not force every continuation to call it again.
    if (source.round.roundId > 1 &&
        (options.requiredTool || options.toolChoice == ToolChoice::Required)) {
      options.requiredTool.reset();
      options.toolChoice = ToolChoice::Auto;
    }
    auto input = source.history.toLLMInput(source.resources);
    if (auto injected = source.memory.formatInjectedContext();
        !injected.empty()) {
      auto pos = input.messages.begin();
      while (pos != input.messages.end() &&
             (pos->role == Role::System || pos->role == Role::Developer)) {
        ++pos;
      }
      input.messages.insert(
          pos, LLMMessage{Role::Developer, {{std::move(injected)}}});
    }
    return {std::move(input), std::move(options), std::move(tools)};
  }
};

using ContextBuilder = maotl::reflectable<ContextBuilderImpl, "ContextBuilder">;

} // namespace lyra::desktop

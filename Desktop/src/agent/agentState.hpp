#pragma once

#include "types/errorTypes.hpp"
#include "types/restoredMessage.hpp"

#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace lyra {
class session;
}

namespace lyra::desktop {

enum class AgentStateKind {
  Idle,
  WaitingModel,
  WaitingTools,
  Yielding,
  Cancelling
};

struct AgentRound {
  std::uint64_t runId;
  std::uint64_t roundId;
  bool operator==(const AgentRound &) const = default;
};

struct AgentInput {
  LLMMessage message;
  GenerationOptions options;
};

struct PendingTool {
  ToolCall call;
  std::optional<ToolResult> result;
};

struct ToolBatch {
  AgentRound round;
  std::vector<PendingTool> calls;
  std::optional<RestoredMessage> wakeInput;
  QUuid messageId = QUuid::createUuid();
};

struct AgentIdle {};
struct AgentWaitingModel {
  AgentRound round;
};
struct AgentWaitingTools {
  ToolBatch batch;
};
struct AgentYielding {
  ToolBatch batch;
};
struct AgentCancelling {
  AgentRound round;
  std::vector<std::string> foregroundCalls;
};

using AgentState = std::variant<AgentIdle, AgentWaitingModel, AgentWaitingTools,
                                AgentYielding, AgentCancelling>;

struct AsyncToolTask {
  std::string taskId;
  AgentRound origin;
  std::string callId;
  std::string toolName;
  std::optional<ToolResult> result;
  bool interrupted = false;
};

struct AgentUserInput {
  RestoredMessage message;
  GenerationOptions options;
};

struct AgentResume {
  GenerationOptions options;
};

struct AgentModelFinished {
  AgentRound round;
  LLMOutput output;
};

struct AgentModelFailed {
  AgentRound round;
  LLMError error;
};

struct AgentModelCanceled {
  AgentRound round;
};

struct AgentTextDelta {
  AgentRound round;
  std::string text;
};

struct AgentReasoningDelta {
  AgentRound round;
  ReasoningTextKind kind;
  std::string text;
};

struct AgentToolFinished {
  AgentRound round;
  ToolResult result;
};

struct AgentAsyncToolFinished {
  AgentRound origin;
  std::string taskId;
  ToolResult result;
};

struct AgentCancel {};

using AgentEvent =
    std::variant<AgentUserInput, AgentResume, AgentModelFinished,
                 AgentModelFailed, AgentModelCanceled, AgentTextDelta,
                 AgentReasoningDelta, AgentToolFinished, AgentAsyncToolFinished,
                 AgentCancel>;

} // namespace lyra::desktop

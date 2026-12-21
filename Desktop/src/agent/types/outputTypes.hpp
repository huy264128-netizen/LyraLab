#pragma once

#include "reasoningTypes.hpp"
#include "toolTypes.hpp"
#include <QUuid>
#include <cstddef>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace lyra::desktop {
struct TokenUsage {
  std::size_t inputTokens = 0;
  std::size_t outputTokens = 0;
  std::optional<std::size_t> reasoningTokens;
  std::optional<std::size_t> cachedInputTokens;
};

enum class FinishReason {
  Completed,
  MaxOutputTokens,
  ToolCall,
  ContentFiltered,
  Unknown
};

using LLMOutputItem =
    std::variant<std::string, RefusalContent, ReasoningContent, ToolCall>;

struct LLMOutput {
  std::string text;
  std::vector<ReasoningContent> reasoning;
  std::vector<ToolCall> toolCalls;
  std::optional<TokenUsage> usage;
  FinishReason finishReason = FinishReason::Unknown;
  // Ordered output items used to preserve reasoning/tool history.
  std::vector<LLMOutputItem> items;
  // Local message identity, independent of provider and tool call IDs.
  QUuid messageId = QUuid::createUuid();
};
} // namespace lyra::desktop

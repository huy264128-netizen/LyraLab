#pragma once

#include "providerContext.hpp"
#include "reasoningTypes.hpp"
#include "toolTypes.hpp"
#include <QList>
#include <QUuid>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace lyra::desktop {
enum class Role { System, Developer, User, Assistant, Tool };

enum class ReasoningEffort { None, Minimal, Low, Medium, High, XHigh };

struct ResponseFormat {
  enum class Type { Text, JsonObject, JsonSchema };
  Type type = Type::Text;
  std::optional<std::string> schema;
  std::optional<std::string> name;
  std::optional<std::string> description;
  std::optional<bool> strict;
};

struct GenerationOptions {
  std::optional<ReasoningEffort> reasoningEffort;
  std::optional<std::size_t> reasoningBudgetTokens;
  std::optional<std::size_t> maxOutputTokens;
  std::optional<ToolChoice> toolChoice;
  std::optional<std::string> requiredTool;
  std::optional<bool> parallelToolCalls;
  std::optional<ResponseFormat> responseFormat;
  std::optional<ReasoningSummary> reasoningSummary;
  std::vector<std::string> stopSequences;
  std::optional<std::string> promptCacheKey;
  std::optional<std::chrono::milliseconds> timeout;
  std::size_t maxToolRounds = 64;
};

struct LLMInputItem {
  std::variant<std::string, RefusalContent, ResourceInput, UploadedFile,
               RemoteResource, ReasoningContent, ToolCall, ToolResult>
      data;
  std::optional<CacheControl> cacheControl;
};

struct LLMMessage {
  Role role;
  // Requests share immutable item payloads with History until a hook edits
  // them.
  QList<LLMInputItem> items;
  std::optional<CacheControl> cacheControl;
  // Local message identity, independent of provider and tool call IDs.
  QUuid messageId = QUuid::createUuid();
};

struct LLMInput {
  std::vector<LLMMessage> messages;
};

struct LLMRequest {
  LLMInput input;
  GenerationOptions options;
  std::vector<ToolDefinition> tools;
};
} // namespace lyra::desktop

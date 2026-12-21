#pragma once

#include "providerContext.hpp"
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace lyra::desktop {
struct ToolDefinition {
  std::string name;
  std::string description;
  std::string parametersSchema;
  bool strict = false;
  std::optional<CacheControl> cacheControl;
};

struct ToolCall {
  std::string id;
  std::string name;
  std::string arguments;
  std::optional<ProviderContext> context;
};

struct ToolResultItem {
  std::variant<std::string, ResourceInput, UploadedFile, RemoteResource> data;
};

struct ToolResult {
  std::string callId;
  std::vector<ToolResultItem> content;
  bool isError = false;
  std::optional<std::string> name;
};

enum class ToolChoice { None, Auto, Required };
} // namespace lyra::desktop

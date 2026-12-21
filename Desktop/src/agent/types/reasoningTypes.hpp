#pragma once

#include "providerContext.hpp"
#include <optional>
#include <string>

namespace lyra::desktop {

enum class ReasoningSummary { Auto, Concise, Detailed };
enum class ReasoningTextKind { Summary, Text };

using ReasoningContext = ProviderContext;

struct ReasoningContent {
  std::optional<std::string> summary;
  std::optional<std::string> text;
  std::optional<ReasoningContext> context;
};

} // namespace lyra::desktop

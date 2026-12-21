#pragma once

#include "requestTypes.hpp"
#include <QString>
#include <cstddef>
#include <string>
#include <vector>

namespace lyra::desktop {
struct Provider;

enum class ProviderAPIType { ResponseAPI, GeminiAPI };

struct ModelSpec {
  std::string id;
  QString name;
  const desktop::Provider &Provider;
  struct Capabilities {
    bool vision = false;
    bool audio = false;
    bool tools = false;
    bool streaming = false;
    bool reasoning = false;
    bool streaming_input = false;
    bool structured_output = false;
    std::vector<ReasoningEffort> supportedReasoningEfforts;
    bool reasoning_summary = false;
    bool reasoning_text = false;
    bool reasoning_budget = false;
    bool prompt_caching = false;
  } capabilities;
  std::size_t context_window = 0;
  std::size_t max_output_tokens = 0;
  std::string providerId;
};
} // namespace lyra::desktop

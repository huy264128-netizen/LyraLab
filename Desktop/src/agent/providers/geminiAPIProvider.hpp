#pragma once

#include "agent/types/providerTypes.hpp"
#include "auth/authentication.hpp"

namespace lyra::desktop {
struct GeminiConfig {
  std::string name;
  std::string baseUrl = "https://generativelanguage.googleapis.com/v1beta";
  Authentication authentication = ApiKeyAuth{};
  std::chrono::milliseconds timeout{120000};
  std::vector<ModelMetadata> models;
  bool includeThoughts = false;
  std::string providerId;
};

Provider makeGeminiProvider(GlobalContext &ctx, GeminiConfig config);
} // namespace lyra::desktop

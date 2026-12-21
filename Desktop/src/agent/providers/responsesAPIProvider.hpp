#pragma once

#include "agent/types/providerTypes.hpp"
#include "auth/authentication.hpp"

namespace lyra::desktop {
struct ResponsesConfig {
  std::string name;
  std::string baseUrl;
  Authentication authentication = ApiKeyAuth{};
  std::chrono::milliseconds timeout{120000};
  std::vector<ModelMetadata> models;
  bool requestEncryptedReasoning = true;
  std::string providerId;
};

Provider makeResponsesProvider(GlobalContext &ctx, ResponsesConfig config);
} // namespace lyra::desktop

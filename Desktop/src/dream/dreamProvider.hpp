#pragma once

#include "agent/types/providerTypes.hpp"
#include <QObject>

namespace lyra::desktop {

// Worker-local Agent binding. Only the owner thread touches the real provider,
// its lifetime counter and the GlobalContext network and authentication
// objects.
class DreamProvider final : public Provider {
public:
  explicit DreamProvider(ModelSpec original);
  ~DreamProvider();
  ModelSpec workerModel() const;

private:
  static GenerateFunction dispatch;
  ModelSpec original;
  ProviderUse binding;
  mutable QObject receiver;
  mutable QFuture<LLMOutput> active;
};

} // namespace lyra::desktop

#pragma once

#include "modelTypes.hpp"
#include "streamTypes.hpp"
#include <QFuture>

namespace lyra {
struct GlobalContext;
}

namespace lyra::desktop {

using GenerateFunction = QFuture<LLMOutput>(const Provider &, const ModelSpec &,
                                            const LLMRequest &,
                                            GlobalContext &);
using StreamFunction = LLMStream *(const Provider &, const ModelSpec &,
                                   const LLMRequest &, QObject *,
                                   GlobalContext &);
using ModelsFunction = QFuture<std::vector<ModelSpec>>(const Provider &,
                                                       GlobalContext &);
using UploadFunction = QFuture<ResourceInput>(const Provider &,
                                              const types::resource &,
                                              GlobalContext &);

namespace fallback {
GenerateFunction generate;
StreamFunction generateStream;
StreamFunction generateDuplex;
ModelsFunction getModels;
UploadFunction upload;
} // namespace fallback

struct ModelMetadata {
  std::string id;
  ModelSpec::Capabilities capabilities;
  std::size_t contextWindow = 0;
  std::size_t maxOutputTokens = 0;
  QString name;
};

// Protocols own the layout of data. Credentials and transport live in the
// calling GlobalContext. ModelSpec borrows this instance at a stable address.
struct Provider {
  std::string id;
  std::string name;
  std::string protocol;
  std::vector<std::string> data;
  std::vector<ModelMetadata> models;

  GenerateFunction *generate = fallback::generate;
  StreamFunction *generate_stream = fallback::generateStream;
  StreamFunction *generate_duplex = fallback::generateDuplex;
  ModelsFunction *get_models = fallback::getModels;
  UploadFunction *upload = fallback::upload;

  // Owner-thread lifetime bookkeeping. Only the owner may request deletion.
  mutable std::size_t usingRef = 0;
  bool shouldDelete = false;
  std::weak_ptr<const Provider> lifetime;
};

// UI owners may disappear before the last Agent unbinds. Stack providers
// remain caller-owned and must outlive their borrowers.
std::shared_ptr<Provider> ownProvider(Provider provider);
// Only an Agent binding counts as a user. Temporary ModelSpec copies do not.
class ProviderUse {
public:
  explicit ProviderUse(const Provider &provider);
  ~ProviderUse();
  ProviderUse(const ProviderUse &) = delete;
  ProviderUse &operator=(const ProviderUse &) = delete;

private:
  const Provider &provider;
  std::shared_ptr<const Provider> keepAlive;
};
} // namespace lyra::desktop

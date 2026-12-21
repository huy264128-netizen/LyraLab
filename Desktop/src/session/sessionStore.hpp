#pragma once

#include "session.hpp"

#include <functional>
#include <memory>
#include <optional>

namespace lyra {

using ModelResolver = std::function<std::optional<desktop::ModelSpec>(
    const desktop::SavedModel &)>;

class SessionStoreImpl {
public:
  explicit SessionStoreImpl(GlobalContext &global) noexcept
      : globalCtx(global) {}

  void save(const QString &path, const session &currentSession) const;
  std::unique_ptr<session> resume(const QString &path,
                                  const std::vector<tool> &toolCatalog,
                                  ModelResolver resolveModel) const;
  void remove(const QString &path) const;

private:
  GlobalContext &globalCtx;
};

using SessionStore = maotl::reflectable<SessionStoreImpl, "SessionStore">;

} // namespace lyra

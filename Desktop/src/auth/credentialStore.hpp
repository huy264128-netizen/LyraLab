#pragma once

#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QByteArray>
#include <QFuture>
#include <stdexcept>
#include <string>

namespace lyra::desktop {

struct CredentialError : std::runtime_error {
  CredentialError() : std::runtime_error("System keychain operation failed") {}
};

// Missing entries read as empty. An empty write removes an entry. Other
// failures propagate through the future, never as a missing credential.
struct CredentialStoreImpl {
  QFuture<QByteArray> read(std::string key);
  QFuture<bool> write(std::string key, QByteArray value);
};
using CredentialStore = maotl::reflectable<CredentialStoreImpl>;

inline CredentialStore &credentials() {
  static CredentialStore store{};
  return store;
}

} // namespace lyra::desktop

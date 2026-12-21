#pragma once

#include "auth/credentialStore.hpp"
#include <map>

// Tests never access the user's keychain.
namespace testCredentials {
inline std::map<std::string, QByteArray> entries;
inline bool denied = false;
} // namespace testCredentials

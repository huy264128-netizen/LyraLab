#pragma once

#include "authentication.hpp"
#include <QNetworkRequest>
#include <map>

namespace lyra::desktop {

// Opaque, context-local IDs bind credentials to their original API endpoint.
class AuthenticationManager {
public:
  enum class Scheme { Bearer, GoogleKey };
  std::string bind(std::string baseUrl, Authentication auth, Scheme scheme);
  QNetworkRequest authorizeApiKey(const std::string &id,
                                  QNetworkRequest request) const;
  QFuture<QNetworkRequest> authorize(const std::string &id,
                                     QNetworkRequest request) const;

private:
  struct Entry {
    std::string baseUrl;
    Authentication auth;
    Scheme scheme;
  };
  const Entry &lookup(const std::string &id, const QUrl &url) const;
  std::map<std::string, Entry> entries;
};
} // namespace lyra::desktop

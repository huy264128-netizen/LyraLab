#include "authenticationManager.hpp"
#include "agent/types/errorTypes.hpp"
#include <QUuid>

namespace lyra::desktop {
namespace {
[[noreturn]] void reject(const char *message) {
  throw LLMException({LLMErrorCode::Authentication, message});
}

QNetworkRequest withKey(QNetworkRequest request,
                        AuthenticationManager::Scheme scheme,
                        const std::string &key) {
  if (!key.empty()) {
    if (scheme == AuthenticationManager::Scheme::GoogleKey)
      request.setRawHeader("x-goog-api-key", QByteArray::fromStdString(key));
    else
      request.setRawHeader("Authorization",
                           "Bearer " + QByteArray::fromStdString(key));
  }
  return request;
}
} // namespace

std::string AuthenticationManager::bind(std::string baseUrl,
                                        Authentication auth, Scheme scheme) {
  while (baseUrl.ends_with('/'))
    baseUrl.pop_back();
  for (const auto &[id, entry] : entries)
    if (entry.baseUrl == baseUrl && entry.scheme == scheme &&
        entry.auth == auth)
      return id;
  auto id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
  entries.emplace(id, Entry{std::move(baseUrl), std::move(auth), scheme});
  return id;
}

const AuthenticationManager::Entry &
AuthenticationManager::lookup(const std::string &id, const QUrl &url) const {
  const auto it = entries.find(id);
  if (it == entries.end())
    reject("Unknown credential binding");
  const auto &entry = it->second;
  const QUrl base(QString::fromUtf8(entry.baseUrl));
  const auto path = url.adjusted(QUrl::NormalizePathSegments).path();
  auto prefix = base.path();
  bool allowed = path.startsWith(prefix + '/');
  if (entry.scheme == Scheme::GoogleKey) {
    const auto version = prefix.section('/', -1);
    if (version == "v1" || version == "v1beta" || version == "v1alpha")
      allowed |= path == prefix.left(prefix.lastIndexOf('/')) + "/upload/" +
                             version + "/files";
  }
  if (!allowed || !base.isValid() || base.host().isEmpty() ||
      base.scheme() != url.scheme() || base.host() != url.host() ||
      base.port() != url.port() || !url.userInfo().isEmpty())
    reject("Request does not match credential endpoint");
  return entry;
}

QNetworkRequest
AuthenticationManager::authorizeApiKey(const std::string &id,
                                       QNetworkRequest request) const {
  const auto &entry = lookup(id, request.url());
  const auto *auth = std::get_if<ApiKeyAuth>(&entry.auth);
  if (!auth)
    reject("API key required");
  return withKey(std::move(request), entry.scheme, auth->key);
}

QFuture<QNetworkRequest>
AuthenticationManager::authorize(const std::string &id,
                                 QNetworkRequest request) const {
  const auto &entry = lookup(id, request.url());
  if (const auto *oauth = std::get_if<OAuthAuth>(&entry.auth)) {
    if (!oauth->source || oauth->source->resource() != entry.baseUrl ||
        entry.scheme != Scheme::Bearer)
      reject("OAuth resource does not match API base URL");
    return oauth->source->accessToken().then(
        [request = std::move(request)](std::string token) {
          if (token.empty())
            reject("Missing OAuth access token");
          return withKey(request, Scheme::Bearer, token);
        });
  }
  return QtFuture::makeReadyValueFuture(withKey(
      std::move(request), entry.scheme, std::get<ApiKeyAuth>(entry.auth).key));
}
} // namespace lyra::desktop

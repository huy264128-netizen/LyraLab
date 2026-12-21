#pragma once

#include <QFuture>
#include <memory>
#include <string>
#include <variant>

namespace lyra::desktop {

struct ApiKeyAuth {
  std::string key;
  bool operator==(const ApiKeyAuth &) const = default;
};

// Implementations issue credentials on their owning Qt thread. The resource
// identifies the API origin/path for which the token was authorized.
class OAuthTokenSource {
public:
  virtual ~OAuthTokenSource() = default;
  virtual QFuture<std::string> accessToken() = 0;
  virtual std::string resource() const = 0;
};

struct OAuthAuth {
  std::shared_ptr<OAuthTokenSource> source;
  bool operator==(const OAuthAuth &) const = default;
};

using Authentication = std::variant<ApiKeyAuth, OAuthAuth>;

} // namespace lyra::desktop

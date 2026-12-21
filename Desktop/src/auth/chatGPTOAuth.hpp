#pragma once

#include "auth/authentication.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QJsonObject>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QPromise>
#include <QTcpServer>
#include <QTimer>
#include <QUrl>
#include <vector>

namespace lyra::desktop {

struct OAuthLogin {
  QUrl authorizationUrl;
  QFuture<QString> completion;
};

// Each instance owns one persisted account registration. Distinct account
// files may share the same host ID file.
class ChatGPTOAuthImpl {
public:
  struct Config {
    QString credentialFile;
    QString hostFile;
  };

  struct Init {
    Config config;
    std::unique_ptr<QNetworkAccessManager> transport;
  };
  explicit ChatGPTOAuthImpl(Init init);
  ~ChatGPTOAuthImpl();

  QFuture<bool> restored() const;
  OAuthLogin beginLogin(bool requestConsent);
  void cancelLogin();
  QFuture<std::string> accessToken();
  QFuture<bool> signOut();
  QString accountName() const;
  bool isSignedIn() const;
  bool hasPlanPermission() const;

private:
  void finishLogin();
  void failLogin(std::exception_ptr error);
  void acceptCallback(QTcpSocket *socket);
  void exchangeCode(QString code, QString clientId);
  QFuture<bool> restore(QJsonObject record);
  QFuture<bool> save(QJsonObject record);
  QFuture<bool> clearTokens();
  QFuture<QJsonObject> postToken(const QUrl &url, const QUrlQuery &body);
  QFuture<QJsonObject> getJson(const QUrl &url);

  Config config;
  std::unique_ptr<QLockFile> lock;
  QString hostId;
  QJsonObject account;
  std::string key;
  QFuture<bool> restoration;
  bool committing = false;
  bool rotationPending = false;
  std::unique_ptr<QNetworkAccessManager> network;
  QTcpServer listener;
  QTimer timer;
  QString state, nonce, verifier, redirectUri;
  std::shared_ptr<QPromise<QString>> login;
  QFuture<std::string> refresh;
  std::vector<std::shared_ptr<QPromise<std::string>>> refreshWaiters;
  bool signingOut = false;
};

using ReflectedChatGPTOAuth =
    maotl::reflectable<ChatGPTOAuthImpl, "ChatGPTOAuth">;

class ChatGPTOAuth final : public OAuthTokenSource {
public:
  using Config = ChatGPTOAuthImpl::Config;
  explicit ChatGPTOAuth(Config config,
                        std::unique_ptr<QNetworkAccessManager> transport = {})
      : reflected(
            ChatGPTOAuthImpl::Init{std::move(config), std::move(transport)}) {}
  QFuture<bool> restored() const { return reflected.restored(); }
  OAuthLogin beginLogin(bool requestConsent = false) {
    return reflected.beginLogin(requestConsent);
  }
  void cancelLogin() { reflected.cancelLogin(); }
  QFuture<std::string> accessToken() override {
    return reflected.accessToken();
  }
  std::string resource() const override { return "https://api.openai.com/v1"; }
  QFuture<bool> signOut() { return reflected.signOut(); }
  QString accountName() const { return reflected.accountName(); }
  bool isSignedIn() const { return reflected.isSignedIn(); }
  bool hasPlanPermission() const { return reflected.hasPlanPermission(); }

private:
  ReflectedChatGPTOAuth reflected;
};

} // namespace lyra::desktop

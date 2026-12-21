#include "auth/chatGPTOAuth.hpp"
#include "agent/types/errorTypes.hpp"
#include "auth/credentialStore.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QUuid>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>

namespace lyra::desktop {
namespace {
constexpr auto issuer = "https://auth.openai.com";
constexpr auto resource = "https://api.openai.com/v1";
constexpr auto tokenEndpoint =
    "https://auth.openai.com/api/accounts/oauth/token";
constexpr auto scopes = "openid profile email offline_access resource.invoke "
                        "chatgpt.tokens.use.direct";

[[noreturn]] void authError(const char *message) {
  throw LLMException({LLMErrorCode::Authentication, message});
}

QString field(const QJsonObject &obj, const char *key) {
  return obj.value(key).toString();
}

template <typename T> QFuture<T> failure(const char *message) {
  QPromise<T> promise;
  promise.start();
  promise.setException(std::make_exception_ptr(
      LLMException({LLMErrorCode::Authentication, message})));
  promise.finish();
  return promise.future();
}

template <typename T> QFuture<T> ready(T value) {
  QPromise<T> promise;
  promise.start();
  promise.addResult(std::move(value));
  promise.finish();
  return promise.future();
}

QJsonObject decode(const QByteArray &bytes) {
  auto doc = QJsonDocument::fromJson(bytes);
  if (!doc.isObject())
    authError("Invalid OAuth JSON");
  return doc.object();
}

QJsonObject readRecord(const QString &path) {
  QFile file(path);
  if (!file.exists())
    return {};
  if (QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadOnly))
    authError("Unable to read OAuth credential file");
#ifdef Q_OS_UNIX
  const auto publicPermissions =
      QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
      QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
  if (file.permissions() & publicPermissions)
    authError("OAuth credential file must have owner-only permissions");
#endif
  return decode(file.readAll());
}

void writeRecord(const QString &path, const QJsonObject &record) {
  if (!QDir().mkpath(QFileInfo(path).absolutePath()))
    authError("Unable to create OAuth directory");
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) ||
      !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
    authError("Unable to protect OAuth credential file");
  auto data = QJsonDocument(record).toJson();
  if (file.write(data) != data.size() || !file.commit())
    authError("Unable to save OAuth credentials");
}

QString randomValue() {
  QByteArray bytes(32, '\0');
  for (auto &byte : bytes)
    byte = static_cast<char>(QRandomGenerator::system()->bounded(256));
  return QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding |
                                            QByteArray::OmitTrailingEquals));
}

QByteArray unbase64(const QByteArray &s) {
  auto result = QByteArray::fromBase64Encoding(
      s,
      QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
  if (!result)
    authError("Invalid ID token encoding");
  return result.decoded;
}

template <typename T, auto Free>
using Handle = std::unique_ptr<T, decltype(Free)>;

QJsonObject verifyIdToken(QString jwt, const QJsonObject &jwks,
                          const QString &clientId, const QString &nonce) {
  auto parts = jwt.toLatin1().split('.');
  if (parts.size() != 3)
    authError("Invalid ID token");
  auto header = decode(unbase64(parts[0]));
  auto claims = decode(unbase64(parts[1]));
  if (field(header, "alg") != "RS256" || field(header, "kid").isEmpty())
    authError("Unsupported ID token signing algorithm");
  QJsonObject key;
  for (const auto &value : jwks.value("keys").toArray()) {
    auto candidate = value.toObject();
    if (field(candidate, "kid") == field(header, "kid") &&
        field(candidate, "kty") == "RSA") {
      key = candidate;
      break;
    }
  }
  if (key.isEmpty())
    authError("ID token signing key not found");
  auto n = unbase64(field(key, "n").toLatin1());
  auto e = unbase64(field(key, "e").toLatin1());
  Handle<BIGNUM, BN_free> modulus(
      BN_bin2bn(reinterpret_cast<const unsigned char *>(n.data()), n.size(),
                nullptr),
      BN_free);
  Handle<BIGNUM, BN_free> exponent(
      BN_bin2bn(reinterpret_cast<const unsigned char *>(e.data()), e.size(),
                nullptr),
      BN_free);
  Handle<OSSL_PARAM_BLD, OSSL_PARAM_BLD_free> builder(OSSL_PARAM_BLD_new(),
                                                      OSSL_PARAM_BLD_free);
  if (!modulus || !exponent || !builder ||
      !OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_N,
                              modulus.get()) ||
      !OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_E,
                              exponent.get()))
    authError("Invalid ID token signing key");
  Handle<OSSL_PARAM, OSSL_PARAM_free> params(
      OSSL_PARAM_BLD_to_param(builder.get()), OSSL_PARAM_free);
  Handle<EVP_PKEY_CTX, EVP_PKEY_CTX_free> ctx(
      EVP_PKEY_CTX_new_from_name(nullptr, "RSA", nullptr), EVP_PKEY_CTX_free);
  EVP_PKEY *raw = nullptr;
  if (!params || !ctx || EVP_PKEY_fromdata_init(ctx.get()) <= 0 ||
      EVP_PKEY_fromdata(ctx.get(), &raw, EVP_PKEY_PUBLIC_KEY, params.get()) <=
          0)
    authError("Invalid ID token public key");
  Handle<EVP_PKEY, EVP_PKEY_free> publicKey(raw, EVP_PKEY_free);
  Handle<EVP_MD_CTX, EVP_MD_CTX_free> digest(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  auto signedData = parts[0] + '.' + parts[1];
  auto signature = unbase64(parts[2]);
  if (!digest ||
      EVP_DigestVerifyInit(digest.get(), nullptr, EVP_sha256(), nullptr,
                           publicKey.get()) != 1 ||
      EVP_DigestVerify(
          digest.get(),
          reinterpret_cast<const unsigned char *>(signature.data()),
          signature.size(),
          reinterpret_cast<const unsigned char *>(signedData.data()),
          signedData.size()) != 1)
    authError("Invalid ID token signature");
  auto aud = claims.value("aud");
  const auto audienceMatches =
      aud.toString() == clientId ||
      (aud.isArray() && aud.toArray().contains(clientId) &&
       (aud.toArray().size() == 1 || field(claims, "azp") == clientId));
  if (field(claims, "iss") != issuer || !audienceMatches ||
      (claims.contains("azp") && field(claims, "azp") != clientId) ||
      claims.value("exp").toInteger() <= QDateTime::currentSecsSinceEpoch() ||
      (!nonce.isEmpty() && field(claims, "nonce") != nonce) ||
      field(claims, "sub").isEmpty())
    authError("Invalid ID token claims");
  return claims;
}

QNetworkRequest networkRequest(const QUrl &url) {
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setTransferTimeout(30000);
  return request;
}

QFuture<QJsonObject> jsonReply(QNetworkReply *reply) {
  auto promise = std::make_shared<QPromise<QJsonObject>>();
  promise->start();
  QObject::connect(reply, &QNetworkReply::finished, reply, [reply, promise] {
    reply->deleteLater();
    try {
      auto bytes = reply->readAll();
      auto status =
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      if (status < 200 || status >= 300 ||
          reply->error() != QNetworkReply::NoError) {
        const auto error =
            QJsonDocument::fromJson(bytes).object().value("error").toString();
        const auto terminal = QStringList{"invalid_grant",
                                          "invalid_refresh_token",
                                          "token_expired",
                                          "refresh_token_expired",
                                          "refresh_token_invalidated",
                                          "refresh_token_reused"}
                                  .contains(error);
        throw LLMException(
            {LLMErrorCode::Authentication, "OAuth request failed", status,
             terminal ? std::optional<std::string>("invalid_grant")
                      : std::nullopt});
      }
      promise->addResult(bytes.isEmpty() ? QJsonObject{} : decode(bytes));
    } catch (...) {
      promise->setException(std::current_exception());
    }
    promise->finish();
  });
  return promise->future();
}

bool hasScope(const QJsonObject &account, const QString &scope) {
  return field(account, "scope").split(' ', Qt::SkipEmptyParts).contains(scope);
}

void mergeTokens(QJsonObject &record, const QJsonObject &response, bool fresh) {
  if (field(response, "access_token").isEmpty() ||
      field(response, "token_type").compare("Bearer", Qt::CaseInsensitive) !=
          0 ||
      response.value("expires_in").toInteger() <= 0)
    authError("Invalid OAuth token response");
  for (const auto *name :
       {"access_token", "refresh_token", "id_token", "token_type", "scope"}) {
    if (response.contains(name))
      record[name] = response.value(name);
    else if (fresh)
      record.remove(name);
  }
  if (field(record, "refresh_token").isEmpty() ||
      field(record, "scope").isEmpty())
    authError("Missing OAuth refresh token or granted scopes");
  record["expires_at"] = QDateTime::currentSecsSinceEpoch() +
                         response.value("expires_in").toInteger();
}
} // namespace

ChatGPTOAuthImpl::ChatGPTOAuthImpl(Init init)
    : config(std::move(init.config)),
      network(init.transport ? std::move(init.transport)
                             : std::make_unique<QNetworkAccessManager>()) {
  if (this->config.credentialFile.isEmpty() ||
      this->config.hostFile.isEmpty() ||
      QFileInfo(this->config.credentialFile).absoluteFilePath() ==
          QFileInfo(this->config.hostFile).absoluteFilePath())
    authError("Invalid OAuth storage paths");
  QDir().mkpath(QFileInfo(this->config.credentialFile).absolutePath());
  lock = std::make_unique<QLockFile>(this->config.credentialFile + ".lock");
  lock->setStaleLockTime(0);
  if (!lock->tryLock())
    authError("OAuth account is already open");
  QDir().mkpath(QFileInfo(this->config.hostFile).absolutePath());
  QLockFile hostLock(this->config.hostFile + ".lock");
  if (!hostLock.tryLock())
    authError("OAuth host identifier is locked");
  hostId = field(readRecord(this->config.hostFile), "host_id");
  if (hostId.isEmpty()) {
    hostId = "urn:uuid:" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    writeRecord(this->config.hostFile, {{"host_id", hostId}});
  }
  const auto path =
      QFileInfo(config.credentialFile).absoluteFilePath().toUtf8();
  key = "chatgpt-" + QCryptographicHash::hash(path, QCryptographicHash::Sha256)
                         .toHex()
                         .toStdString();
  restoration = restore(readRecord(config.credentialFile));
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &listener,
                   [this] { cancelLogin(); });
  QObject::connect(&listener, &QTcpServer::newConnection, &listener, [this] {
    while (auto *socket = listener.nextPendingConnection())
      acceptCallback(socket);
  });
}

ChatGPTOAuthImpl::~ChatGPTOAuthImpl() {
  cancelLogin();
  network.reset();
}

QFuture<bool> ChatGPTOAuthImpl::restored() const { return restoration; }

OAuthLogin ChatGPTOAuthImpl::beginLogin(bool requestConsent) {
  if (!restoration.isFinished() || restoration.isCanceled())
    authError("OAuth credentials not ready");
  if (login || !refreshWaiters.empty() || signingOut)
    authError("OAuth operation already pending");
  if (!listener.listen(QHostAddress::LocalHost))
    authError("Unable to listen for OAuth callback");
  state = randomValue();
  nonce = randomValue();
  verifier = randomValue();
  redirectUri =
      QString("http://127.0.0.1:%1/auth/callback").arg(listener.serverPort());
  auto clientId = field(account, "client_id");
  QUrl url("https://auth.openai.com/api/accounts/authorize");
  QUrlQuery query;
  query.addQueryItem("client_id",
                     clientId.isEmpty() ? "dynamic_agent_client" : clientId);
  if (clientId.isEmpty())
    query.addQueryItem("agent_name_hint", "LyraLab");
  else if (!field(account, "id_token").isEmpty())
    query.addQueryItem("id_token_hint", field(account, "id_token"));
  if (requestConsent)
    query.addQueryItem("prompt", "consent");
  query.addQueryItem("ext_agent_host_id", hostId);
  query.addQueryItem("response_type", "code");
  query.addQueryItem("redirect_uri", redirectUri);
  query.addQueryItem("scope", scopes);
  query.addQueryItem("resource", resource);
  query.addQueryItem("state", state);
  query.addQueryItem("nonce", nonce);
  query.addQueryItem("code_challenge_method", "S256");
  query.addQueryItem(
      "code_challenge",
      QString::fromLatin1(QCryptographicHash::hash(verifier.toLatin1(),
                                                   QCryptographicHash::Sha256)
                              .toBase64(QByteArray::Base64UrlEncoding |
                                        QByteArray::OmitTrailingEquals)));
  url.setQuery(query);
  login = std::make_shared<QPromise<QString>>();
  login->start();
  timer.start(300000);
  return {url, login->future()};
}

void ChatGPTOAuthImpl::finishLogin() {
  committing = false;
  listener.close();
  timer.stop();
  state.clear();
  verifier.clear();
  nonce.clear();
  redirectUri.clear();
  if (login) {
    login->finish();
    login.reset();
  }
}

void ChatGPTOAuthImpl::failLogin(std::exception_ptr error) {
  if (login)
    login->setException(std::move(error));
  finishLogin();
}

void ChatGPTOAuthImpl::cancelLogin() {
  if (login && !committing)
    failLogin(std::make_exception_ptr(LLMException(
        {LLMErrorCode::Authentication, "OAuth login cancelled or timed out"})));
}

void ChatGPTOAuthImpl::acceptCallback(QTcpSocket *socket) {
  QObject::connect(socket, &QTcpSocket::disconnected, socket,
                   &QObject::deleteLater);
  QTimer::singleShot(10000, socket, [socket] { socket->disconnectFromHost(); });
  auto attempt = login;
  QObject::connect(
      socket, &QTcpSocket::readyRead, socket,
      [this, socket, attempt, buffer = QByteArray{}]() mutable {
        buffer += socket->readAll();
        if (buffer.size() > 16384) {
          socket->disconnectFromHost();
          return;
        }
        if (!buffer.contains("\r\n\r\n"))
          return;
        auto line = buffer.left(buffer.indexOf("\r\n")).split(' ');
        QUrl callback = line.size() == 3 ? QUrl::fromEncoded(line[1]) : QUrl{};
        QUrlQuery query(callback);
        bool accepted =
            login && login == attempt && listener.isListening() &&
            line.size() == 3 && line[0] == "GET" &&
            callback.path() == "/auth/callback" &&
            query.queryItemValue("state", QUrl::FullyDecoded) == state;
        socket->write(
            accepted
                ? "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: "
                  "close\r\n\r\nReturn to LyraLab to check the sign-in result."
                : "HTTP/1.1 400 Bad Request\r\nConnection: "
                  "close\r\n\r\nInvalid callback.");
        socket->disconnectFromHost();
        if (!accepted)
          return;
        listener.close();
        try {
          if (query.hasQueryItem("error"))
            authError("ChatGPT authorization declined");
          auto code = query.queryItemValue("code", QUrl::FullyDecoded);
          auto clientId = query.queryItemValue("client_id", QUrl::FullyDecoded);
          auto previous = field(account, "client_id");
          if (!previous.isEmpty()) {
            if (!clientId.isEmpty() && clientId != previous)
              authError("OAuth callback client ID mismatch");
            clientId = previous;
          }
          if (code.isEmpty() || clientId.isEmpty() ||
              clientId == "dynamic_agent_client")
            authError("Incomplete OAuth callback");
          exchangeCode(code, clientId);
        } catch (...) {
          failLogin(std::current_exception());
        }
      });
}

QFuture<QJsonObject> ChatGPTOAuthImpl::postToken(const QUrl &url,
                                                 const QUrlQuery &body) {
  auto request = networkRequest(url);
  request.setHeader(QNetworkRequest::ContentTypeHeader,
                    "application/x-www-form-urlencoded");
  QByteArray encoded;
  for (const auto &[key, value] : body.queryItems(QUrl::FullyDecoded)) {
    if (!encoded.isEmpty())
      encoded += '&';
    encoded +=
        QUrl::toPercentEncoding(key) + '=' + QUrl::toPercentEncoding(value);
  }
  return jsonReply(network->post(request, encoded));
}

QFuture<QJsonObject> ChatGPTOAuthImpl::getJson(const QUrl &url) {
  return jsonReply(network->get(networkRequest(url)));
}

void ChatGPTOAuthImpl::exchangeCode(QString code, QString clientId) {
  const auto attempt = login;
  QUrlQuery body;
  body.addQueryItem("grant_type", "authorization_code");
  body.addQueryItem("client_id", clientId);
  body.addQueryItem("code", code);
  body.addQueryItem("code_verifier", verifier);
  body.addQueryItem("redirect_uri", redirectUri);
  body.addQueryItem("resource", resource);
  postToken(QUrl(tokenEndpoint), body)
      .then(network.get(),
            [this, attempt, clientId](QJsonObject response) {
              if (login != attempt)
                return ready(false);
              return getJson(
                         QUrl("https://auth.openai.com/.well-known/jwks.json"))
                  .then(network.get(),
                        [this, attempt, clientId, response](QJsonObject jwks) {
                          if (login != attempt)
                            return ready(false);
                          auto claims =
                              verifyIdToken(field(response, "id_token"), jwks,
                                            clientId, nonce);
                          if (!field(account, "subject").isEmpty() &&
                              field(account, "subject") != field(claims, "sub"))
                            authError("OAuth account identity mismatch");
                          QJsonObject next{{"client_id", clientId},
                                           {"subject", field(claims, "sub")},
                                           {"email", field(claims, "email")}};
                          mergeTokens(next, response, true);
                          // The callback is verified. Finish the keychain
                          // commit even if the browser tab closes during the
                          // write.
                          timer.stop();
                          committing = true;
                          return save(std::move(next));
                        })
                  .unwrap();
            })
      .unwrap()
      .then(network.get(),
            [this, attempt](bool saved) {
              if (login == attempt && saved) {
                login->addResult(accountName());
                finishLogin();
              }
              return saved;
            })
      .onFailed(network.get(), [this, attempt](const std::exception &) {
        if (login == attempt)
          failLogin(std::current_exception());
        return false;
      });
}

namespace {
QJsonObject registration(const QJsonObject &record) {
  return {{"client_id", field(record, "client_id")},
          {"subject", field(record, "subject")},
          {"email", field(record, "email")}};
}
} // namespace

QFuture<bool> ChatGPTOAuthImpl::restore(QJsonObject record) {
  if (record.contains("refresh_token") || record.contains("access_token") ||
      record.contains("id_token")) {
    // Migrate only after a successful keychain write. A failed migration
    // leaves the sole recoverable copy untouched.
    if (field(record, "refresh_token").isEmpty())
      authError("Incomplete legacy credentials");
    return save(std::move(record));
  }
  account = registration(record);
  if (!record.value("keychain").toBool())
    return ready(true);
  return credentials().read(key).then(network.get(), [this](QByteArray data) {
    if (data.isEmpty())
      return true; // Deleted outside LyraLab. Require a fresh sign-in.
    const auto secret = decode(data);
    if (field(secret, "client_id") != field(account, "client_id") ||
        field(secret, "subject") != field(account, "subject") ||
        field(secret, "refresh_token").isEmpty())
      authError("Invalid stored OAuth credentials");
    account["refresh_token"] = secret["refresh_token"];
    account["scope"] = secret["scope"];
    return true;
  });
}

QFuture<bool> ChatGPTOAuthImpl::save(QJsonObject record) {
  // Keep the rotating token and its grant together. Short-lived access and
  // ID tokens stay in memory and never enter the registration file.
  QJsonObject secret{{"client_id", record["client_id"]},
                     {"subject", record["subject"]},
                     {"refresh_token", record["refresh_token"]},
                     {"scope", record["scope"]}};
  return credentials()
      .write(key, QJsonDocument(secret).toJson(QJsonDocument::Compact))
      .then(network.get(), [this, record = std::move(record)](bool) {
        auto metadata = registration(record);
        if (!isSignedIn() || metadata != registration(account)) {
          metadata["keychain"] = true;
          writeRecord(config.credentialFile, metadata);
        }
        account = record;
        rotationPending = false;
        return true;
      });
}

QString ChatGPTOAuthImpl::accountName() const {
  return field(account, "email").isEmpty() ? field(account, "subject")
                                           : field(account, "email");
}

bool ChatGPTOAuthImpl::isSignedIn() const {
  return !field(account, "refresh_token").isEmpty();
}

bool ChatGPTOAuthImpl::hasPlanPermission() const {
  return hasScope(account, "chatgpt.tokens.use.direct") &&
         hasScope(account, "resource.invoke");
}

QFuture<bool> ChatGPTOAuthImpl::clearTokens() {
  return credentials()
      .write(key, QByteArray{})
      .then(network.get(), [this](bool) {
        account = registration(account);
        rotationPending = false;
        writeRecord(config.credentialFile, account);
        return true;
      });
}

QFuture<std::string> ChatGPTOAuthImpl::accessToken() {
  if (signingOut || !hasPlanPermission())
    return failure<std::string>("ChatGPT plan authorization required");
  auto addWaiter = [this] {
    auto promise = std::make_shared<QPromise<std::string>>();
    promise->start();
    auto future = promise->future();
    refreshWaiters.push_back(std::move(promise));
    return future;
  };
  if (!refreshWaiters.empty())
    return addWaiter();
  const bool valid = account.value("expires_at").toInteger() >
                         QDateTime::currentSecsSinceEpoch() + 60 &&
                     !field(account, "access_token").isEmpty();
  if (valid && !rotationPending)
    return ready(field(account, "access_token").toStdString());
  if (login || !isSignedIn())
    return failure<std::string>("ChatGPT reauthorization required");
  QFuture<bool> persisted;
  if (valid) {
    // A rotated token may have replaced the old one on the server just
    // before the keychain locked. Retry storage without replaying the grant.
    persisted = save(account);
  } else {
    QUrlQuery body;
    body.addQueryItem("grant_type", "refresh_token");
    body.addQueryItem("client_id", field(account, "client_id"));
    body.addQueryItem("refresh_token", field(account, "refresh_token"));
    body.addQueryItem("resource", resource);
    persisted =
        postToken(QUrl(tokenEndpoint), body)
            .then(network.get(),
                  [this](QJsonObject response) {
                    auto next = account;
                    response.remove("id_token");
                    mergeTokens(next, response, false);
                    account = std::move(next);
                    rotationPending = true;
                    return save(account);
                  })
            .onFailed(network.get(),
                      [this](const LLMException &error) -> QFuture<bool> {
                        if (error.error().providerCode != "invalid_grant")
                          throw error;
                        return clearTokens().then(
                            network.get(),
                            [error](bool) -> bool { throw error; });
                      })
            .unwrap();
  }
  refresh = persisted.then(network.get(), [this](bool) {
    if (!hasPlanPermission())
      authError("ChatGPT plan permission is no longer granted");
    return field(account, "access_token").toStdString();
  });
  auto future = addWaiter();
  auto *watcher = new QFutureWatcher<std::string>(network.get());
  QObject::connect(watcher, &QFutureWatcher<std::string>::finished,
                   network.get(), [this, watcher] {
                     watcher->deleteLater();
                     auto waiters = std::exchange(refreshWaiters, {});
                     try {
                       auto token = watcher->result();
                       for (const auto &promise : waiters)
                         promise->addResult(token);
                     } catch (...) {
                       for (const auto &promise : waiters)
                         promise->setException(std::current_exception());
                     }
                     for (const auto &promise : waiters)
                       promise->finish();
                   });
  watcher->setFuture(refresh);
  return future;
}

QFuture<bool> ChatGPTOAuthImpl::signOut() {
  if (login || !refreshWaiters.empty() || signingOut)
    return failure<bool>("OAuth operation already pending");
  if (!restoration.isFinished() || restoration.isCanceled())
    return failure<bool>("OAuth credentials not ready");
  if (!isSignedIn())
    return ready(true);
  signingOut = true;
  return getJson(
             QUrl("https://auth.openai.com/.well-known/openid-configuration"))
      .then(network.get(),
            [this](QJsonObject discovery) {
              QUrl endpoint(field(discovery, "revocation_endpoint"));
              if (endpoint.scheme() != "https" ||
                  endpoint.host() != "auth.openai.com" ||
                  !endpoint.userInfo().isEmpty() || endpoint.hasFragment())
                authError("Invalid OAuth revocation endpoint");
              QUrlQuery body;
              body.addQueryItem("token", field(account, "refresh_token"));
              body.addQueryItem("token_type_hint", "refresh_token");
              body.addQueryItem("client_id", field(account, "client_id"));
              return postToken(endpoint, body);
            })
      .unwrap()
      .then(network.get(), [](QJsonObject) { return true; })
      .onFailed(network.get(), [](const std::exception &) { return false; })
      .then(network.get(),
            [this](bool revoked) {
              return clearTokens().then(network.get(),
                                        [revoked](bool) { return revoked; });
            })
      .unwrap()
      .then(network.get(), [this](QFuture<bool> result) {
        signingOut = false;
        return result.result();
      });
}
} // namespace lyra::desktop

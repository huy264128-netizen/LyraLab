#include "agent/types/errorTypes.hpp"
#include "auth/chatGPTOAuth.hpp"
#include "testCredentials.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <cstring>
#include <iostream>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <stdexcept>

using namespace lyra::desktop;

namespace {
void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

template <typename T> T await(QFuture<T> future) {
  QEventLoop loop;
  QFutureWatcher<T> watcher;
  QObject::connect(&watcher, &QFutureWatcher<T>::finished, &loop,
                   &QEventLoop::quit);
  watcher.setFuture(future);
  if (!future.isFinished())
    loop.exec();
  return future.result();
}

QByteArray callback(const QUrl &redirect, const QString &query) {
  QTcpSocket socket;
  QEventLoop loop;
  QByteArray response;
  QObject::connect(&socket, &QTcpSocket::connected, &loop, [&] {
    socket.write("GET " + redirect.path().toUtf8() + '?' + query.toUtf8() +
                 " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  });
  QObject::connect(&socket, &QTcpSocket::readyRead, &loop,
                   [&] { response += socket.readAll(); });
  QObject::connect(&socket, &QTcpSocket::disconnected, &loop,
                   &QEventLoop::quit);
  QTimer::singleShot(1000, &loop, &QEventLoop::quit);
  socket.connectToHost(redirect.host(), redirect.port());
  loop.exec();
  return response;
}

QByteArray encoded(const QByteArray &bytes) {
  return bytes.toBase64(QByteArray::Base64UrlEncoding |
                        QByteArray::OmitTrailingEquals);
}

class MockReply final : public QNetworkReply {
public:
  MockReply(const QNetworkRequest &request, QByteArray data, QObject *parent)
      : QNetworkReply(parent), data(std::move(data)) {
    setRequest(request);
    setUrl(request.url());
    setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 200);
    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    QTimer::singleShot(1, this, [this] {
      setFinished(true);
      emit readyRead();
      emit finished();
    });
  }
  void abort() override {}
  qint64 bytesAvailable() const override {
    return data.size() + QNetworkReply::bytesAvailable();
  }

protected:
  qint64 readData(char *output, qint64 size) override {
    auto count = std::min<qint64>(size, data.size());
    if (count == 0)
      return -1;
    std::memcpy(output, data.constData(), count);
    data.remove(0, count);
    return count;
  }

private:
  QByteArray data;
};

class MockNetwork final : public QNetworkAccessManager {
public:
  MockNetwork()
      : key(EVP_PKEY_Q_keygen(nullptr, nullptr, "RSA", 2048), EVP_PKEY_free) {
    check(bool(key), "Generate test-only RSA key");
  }

  QString nonce;
  int refreshes = 0;
  bool revoked = false;
  bool invalidSignature = false;
  bool codeExchanged = false;

protected:
  QNetworkReply *createRequest(Operation operation,
                               const QNetworkRequest &request,
                               QIODevice *outgoing) override {
    auto path = request.url().path();
    QJsonObject response;
    auto form = outgoing ? QUrlQuery(QString::fromUtf8(outgoing->readAll()))
                         : QUrlQuery{};
    if (path == "/api/accounts/oauth/token" && operation == PostOperation) {
      auto grant = form.queryItemValue("grant_type", QUrl::FullyDecoded);
      check(form.queryItemValue("client_id") == "test-client" &&
                form.queryItemValue("resource", QUrl::FullyDecoded) ==
                    "https://api.openai.com/v1",
            "OAuth grant parameters");
      response = {{"access_token", "access-1"},
                  {"refresh_token", "refresh-1"},
                  {"token_type", "Bearer"},
                  {"expires_in", 1},
                  {"scope", "openid profile email offline_access "
                            "resource.invoke chatgpt.tokens.use.direct"}};
      if (grant == "authorization_code") {
        check(form.queryItemValue("code") == "test-code" &&
                  form.queryItemValue("code_verifier").size() == 43 &&
                  form.queryItemValue("redirect_uri", QUrl::FullyDecoded)
                      .startsWith("http://127.0.0.1:"),
              "OAuth code exchange");
        codeExchanged = true;
        response["id_token"] = signedToken();
      } else if (grant == "refresh_token") {
        check(form.queryItemValue("refresh_token") == "refresh-1",
              "Refresh original token");
        ++refreshes;
        response["access_token"] = "access-2";
        response["refresh_token"] = "refresh-2";
        response["expires_in"] = 3600;
        response.remove(
            "scope"); // OAuth retains the previous grant if omitted.
      }
    } else if (path == "/.well-known/jwks.json") {
      response["keys"] =
          QJsonArray{QJsonObject{{"kid", "test-key"},
                                 {"kty", "RSA"},
                                 {"n", component(OSSL_PKEY_PARAM_RSA_N)},
                                 {"e", component(OSSL_PKEY_PARAM_RSA_E)}}};
    } else if (path == "/.well-known/openid-configuration") {
      response["revocation_endpoint"] = "https://auth.openai.com/mock-revoke";
    } else if (path == "/mock-revoke") {
      check(form.queryItemValue("token") == "refresh-2" &&
                form.queryItemValue("client_id") == "test-client",
            "Revoke rotated token");
      revoked = true;
    } else {
      throw std::runtime_error("Unexpected OAuth mock request");
    }
    return new MockReply(
        request, QJsonDocument(response).toJson(QJsonDocument::Compact), this);
  }

private:
  QString component(const char *name) {
    BIGNUM *number = nullptr;
    check(EVP_PKEY_get_bn_param(key.get(), name, &number) == 1,
          "Read RSA public key");
    std::unique_ptr<BIGNUM, decltype(&BN_free)> holder(number, BN_free);
    QByteArray bytes(BN_num_bytes(number), '\0');
    BN_bn2bin(number, reinterpret_cast<unsigned char *>(bytes.data()));
    return QString::fromLatin1(encoded(bytes));
  }

  QString signedToken() {
    QJsonObject claims{{"iss", "https://auth.openai.com"},
                       {"aud", "test-client"},
                       {"nonce", nonce},
                       {"sub", "verified-user"},
                       {"email", "user@example.test"},
                       {"exp", QDateTime::currentSecsSinceEpoch() + 300}};
    auto data = encoded(R"({"alg":"RS256","kid":"test-key"})") + '.' +
                encoded(QJsonDocument(claims).toJson(QJsonDocument::Compact));
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(
        EVP_MD_CTX_new(), EVP_MD_CTX_free);
    check(EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr,
                             key.get()) == 1,
          "Initialize test signature");
    size_t size = 0;
    check(EVP_DigestSign(
              ctx.get(), nullptr, &size,
              reinterpret_cast<const unsigned char *>(data.constData()),
              data.size()) == 1,
          "Test signature size");
    QByteArray signature(size, '\0');
    check(EVP_DigestSign(
              ctx.get(), reinterpret_cast<unsigned char *>(signature.data()),
              &size, reinterpret_cast<const unsigned char *>(data.constData()),
              data.size()) == 1,
          "Generate test signature");
    signature.resize(size);
    if (invalidSignature)
      signature[0] = signature[0] ^ 1;
    return QString::fromLatin1(data + '.' + encoded(signature));
  }

  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key;
};

QByteArray fileContents(const QString &path) {
  QFile file(path);
  check(file.open(QIODevice::ReadOnly), "Open account record");
  return file.readAll();
}

void verifyMigration(const ChatGPTOAuth::Config &config) {
  QFile file(config.credentialFile);
  check(file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
            file.setPermissions(QFile::ReadOwner | QFile::WriteOwner),
        "Create private legacy record");
  const QByteArray legacy = R"({"subject":"user","email":"user@example.test",
    "client_id":"test-client","refresh_token":"refresh-1","access_token":"old-access",
    "id_token":"old-id","scope":"resource.invoke chatgpt.tokens.use.direct"})";
  check(file.write(legacy) == legacy.size(), "Write legacy record");
  file.close();
  testCredentials::denied = true;
  {
    ChatGPTOAuth auth(config);
    bool denied = false;
    try {
      await(auth.restored());
    } catch (const CredentialError &) {
      denied = true;
    }
    check(denied && !auth.isSignedIn() &&
              fileContents(config.credentialFile) == legacy,
          "Failed migration keeps the legacy file intact and unusable until "
          "retry");
  }
  testCredentials::denied = false;
  {
    ChatGPTOAuth auth(config);
    check(await(auth.restored()) && auth.isSignedIn(), "Migrate after unlock");
    const auto metadata = fileContents(config.credentialFile);
    check(!metadata.contains("token") && !metadata.contains("old-access") &&
              !metadata.contains("old-id") && !metadata.contains("refresh-1") &&
              testCredentials::entries.size() == 1,
          "Only registration remains on disk");
  }
  {
    auto network = std::make_unique<MockNetwork>();
    auto *mock = network.get();
    ChatGPTOAuth restored(config, std::move(network));
    check(await(restored.restored()) && restored.hasPlanPermission() &&
              restored.accountName() == "user@example.test",
          "Restore saved account");
    testCredentials::denied = true;
    bool blocked = false;
    try {
      await(restored.accessToken());
    } catch (const CredentialError &) {
      blocked = true;
    }
    testCredentials::denied = false;
    check(blocked && await(restored.accessToken()) == "access-2" &&
              mock->refreshes == 1,
          "Retry saving a rotated token without reusing the previous one");
    const auto &secret = testCredentials::entries.begin()->second;
    check(secret.contains("refresh-2") && !secret.contains("access-2") &&
              !secret.contains("refresh-1"),
          "Replace the rotating credential");
  }
  {
    ChatGPTOAuth restored(config, std::make_unique<MockNetwork>());
    check(await(restored.restored()) && restored.isSignedIn(),
          "Restore rotated token");
    testCredentials::denied = true;
    bool failed = false;
    try {
      await(restored.signOut());
    } catch (const CredentialError &) {
      failed = true;
    }
    testCredentials::denied = false;
    check(failed && !testCredentials::entries.empty(),
          "Report failed local removal");
    check(await(restored.signOut()) && testCredentials::entries.empty(),
          "Retry removal after unlock");
  }
  ChatGPTOAuth signedOut(config);
  check(await(signedOut.restored()) && !signedOut.isSignedIn() &&
            !signedOut.hasPlanPermission(),
        "Do not restore after sign-out");
}

void verifyTokenLifecycle(const ChatGPTOAuth::Config &config) {
  auto transport = std::make_unique<MockNetwork>();
  auto *mock = transport.get();
  ChatGPTOAuth auth(config, std::move(transport));
  auto completeLogin = [&] {
    auto login = auth.beginLogin();
    QUrlQuery query(login.authorizationUrl);
    mock->nonce = query.queryItemValue("nonce");
    auto redirect =
        QUrl(query.queryItemValue("redirect_uri", QUrl::FullyDecoded));
    check(callback(redirect, "state=" + query.queryItemValue("state") +
                                 "&code=test-code&client_id=test-client")
              .startsWith("HTTP/1.1 200"),
          "Authorization code callback");
    return login.completion;
  };
  mock->invalidSignature = true;
  bool rejected = false;
  try {
    await(completeLogin());
  } catch (const LLMException &) {
    rejected = true;
  }
  check(rejected && !auth.isSignedIn() && !auth.hasPlanPermission(),
        "Reject invalid ID token signature");
  mock->invalidSignature = false;
  check(await(completeLogin()) == "user@example.test" && mock->codeExchanged &&
            auth.isSignedIn() && auth.hasPlanPermission(),
        "Validate and persist OAuth login");
  check(!fileContents(config.credentialFile).contains("token") &&
            testCredentials::entries.size() == 1,
        "OAuth secrets stay out of JSON files");
  auto first = auth.accessToken();
  auto second = auth.accessToken();
  check(await(first) == "access-2" && await(second) == "access-2" &&
            mock->refreshes == 1,
        "Serialize rotating token refresh");
  check(await(auth.accessToken()) == "access-2" && mock->refreshes == 1,
        "Reuse unexpired access token");
  auto login = auth.beginLogin();
  check(QUrlQuery(login.authorizationUrl).queryItemValue("client_id") ==
            "test-client",
        "Reuse issued client registration");
  auth.cancelLogin();
  check(await(auth.signOut()) && mock->revoked && !auth.isSignedIn() &&
            !auth.hasPlanPermission(),
        "Revoke latest refresh token and clear credentials");
  QFile record(config.credentialFile);
  check(record.open(QIODevice::ReadOnly), "Read persisted registration");
  auto saved = QJsonDocument::fromJson(record.readAll()).object();
  check(saved.value("client_id") == "test-client" &&
            !saved.contains("access_token") &&
            !saved.contains("refresh_token") && !saved.contains("id_token"),
        "Retain registration only");
}
} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  try {
    QTemporaryDir root;
    check(root.isValid(), "temporary directory");
    ChatGPTOAuth::Config config{root.filePath("account.json"),
                                root.filePath("host.json")};
    QString host;
    {
      ChatGPTOAuth account(config);
      auto first = account.beginLogin();
      QUrlQuery request(first.authorizationUrl);
      host = request.queryItemValue("ext_agent_host_id");
      auto redirect =
          QUrl(request.queryItemValue("redirect_uri", QUrl::FullyDecoded));
      auto state = request.queryItemValue("state");
      check(first.authorizationUrl.host() == "auth.openai.com" &&
                request.queryItemValue("client_id") == "dynamic_agent_client" &&
                request.queryItemValue("agent_name_hint") == "LyraLab" &&
                host.startsWith("urn:uuid:") &&
                request.queryItemValue("nonce").size() >= 43 &&
                request.queryItemValue("code_challenge").size() == 43 &&
                request.queryItemValue("code_challenge_method") == "S256" &&
                request.queryItemValue("scope").contains(
                    "chatgpt.tokens.use.direct"),
            "authorization request");
      check(callback(redirect, "state=wrong&error=access_denied")
                    .startsWith("HTTP/1.1 400") &&
                !first.completion.isFinished(),
            "reject mismatched state");
      check(callback(redirect, "state=" + state + "&error=access_denied")
                .startsWith("HTTP/1.1 200"),
            "callback listener");
      bool denied = false;
      try {
        await(first.completion);
      } catch (const LLMException &) {
        denied = true;
      }
      check(denied && !account.hasPlanPermission(), "denied permission");
      auto next = account.beginLogin();
      QUrlQuery second(next.authorizationUrl);
      check(second.queryItemValue("state") != state &&
                second.queryItemValue("ext_agent_host_id") == host,
            "fresh attempt");
      account.cancelLogin();
      check(next.completion.isFinished(), "cancel pending login");
    }
    ChatGPTOAuth restored(config);
    auto attempt = restored.beginLogin();
    check(QUrlQuery(attempt.authorizationUrl)
                  .queryItemValue("ext_agent_host_id") == host,
          "persisted host identity");
    restored.cancelLogin();
    bool missing = false;
    try {
      await(restored.accessToken());
    } catch (const LLMException &) {
      missing = true;
    }
    check(missing, "unauthorized token access");
    verifyMigration({root.filePath("legacy.json"), root.filePath("host.json")});
    verifyTokenLifecycle(
        {root.filePath("other.json"), root.filePath("host.json")});
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

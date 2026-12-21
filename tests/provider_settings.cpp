#include "app/chatGPTAccount.hpp"
#include "app/providerSettings.hpp"
#include "chat/modelPicker.hpp"
#include "context/globalContext.hpp"
#include "testCredentials.hpp"
#include "windowSettings.hpp"
#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <iostream>

using namespace lyra::desktop;

namespace {
int checkApi(ProviderAPIType type, lyra::GlobalContext &ctx) {
  const bool gemini = type == ProviderAPIType::GeminiAPI;
  QTcpServer server;
  if (!server.listen(QHostAddress::LocalHost))
    return 1;
  QByteArray request;
  bool unauthorized = false;
  QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
    auto *client = server.nextPendingConnection();
    QObject::connect(client, &QTcpSocket::readyRead, client, [&, client] {
      request += client->readAll();
      if (!request.contains("\r\n\r\n"))
        return;
      const QByteArray body =
          unauthorized ? R"({"error":{"message":"demo-secret"}})"
          : gemini
              ? R"({"models":[{"name":"models/model-b"},{"name":"models/model-a"}]})"
              : R"({"data":[{"id":"model-b"},{"id":"model-a"},{"id":"model-a"}]})";
      const QByteArray status = unauthorized ? "401 Unauthorized" : "200 OK";
      client->write("HTTP/1.1 " + status +
                    "\r\nContent-Type: application/json\r\n"
                    "Connection: close\r\nContent-Length: " +
                    QByteArray::number(body.size()) + "\r\n\r\n" + body);
      client->disconnectFromHost();
    });
  });

  const QString oldKey =
      gemini ? "providers/gemini/modelId" : "providers/responses/modelId";
  ProviderEditor form(type, nullptr);
  ProviderEditor other(type, nullptr);
  auto *url = form.findChild<QLineEdit *>("baseUrl");
  auto *key = form.findChild<QLineEdit *>("apiKey");
  auto *save = form.findChild<QPushButton *>("saveProvider");
  auto *status = form.findChild<QLabel *>("providerStatus");
  if (!url || !key || !save || !status || save->isEnabled() ||
      key->echoMode() != QLineEdit::Password || !key->text().isEmpty() ||
      form.findChild<QComboBox *>("modelId") ||
      form.findChild<QPushButton *>("loadModels") ||
      QSettings().contains(oldKey))
    return 2;
  const QString endpoint =
      QString("http://127.0.0.1:%1/v1").arg(server.serverPort());
  url->setText(endpoint + "?token=bad");
  save->click();
  if (status->text().isEmpty() ||
      ProviderSettings::forApi(type).profile().baseUrl !=
          ProviderSettings::forApi(type).defaultUrl().toStdString())
    return 3;
  url->setText(endpoint);
  key->setText("demo-secret");
  save->click();
  auto &settings = ProviderSettings::forApi(type);
  if (!settings.busy() ||
      !QTest::qWaitFor([&] { return settings.ready(); }, 1000))
    return 23;
  ProviderSettings restarted(type);
  if (!restarted.busy() ||
      !QTest::qWaitFor([&] { return restarted.ready(); }, 1000))
    return 24;
  if (save->isEnabled() ||
      restarted.profile().baseUrl != endpoint.toStdString() ||
      restarted.profile().apiKey != "demo-secret" ||
      other.findChild<QLineEdit *>("apiKey")->text() != "demo-secret")
    return 6;
  testCredentials::denied = true;
  key->setText("rejected");
  save->click();
  if (!QTest::qWaitFor([&] { return !settings.busy(); }, 1000) ||
      settings.profile().apiKey != "demo-secret" || !save->isEnabled() ||
      !status->text().contains("keychain"))
    return 25;
  ProviderSettings locked(type);
  if (!QTest::qWaitFor([&] { return !locked.busy(); }, 1000) ||
      locked.ready() || locked.createProvider(ctx))
    return 26;
  testCredentials::denied = false;
  locked.loadKey();
  if (!QTest::qWaitFor([&] { return locked.ready(); }, 1000) ||
      locked.profile().apiKey != "demo-secret")
    return 27;
  const auto urlSetting =
      gemini ? "providers/gemini/baseUrl" : "providers/responses/baseUrl";
  QSettings().setValue(urlSetting, "https://different.example/v1");
  ProviderSettings moved(type);
  if (!QTest::qWaitFor([&] { return moved.ready(); }, 1000) ||
      !moved.profile().apiKey.empty())
    return 28;
  QSettings().setValue(urlSetting, endpoint);
  for (const auto &name : QSettings().allKeys())
    if (QSettings().value(name).toString().contains("demo-secret"))
      return 7;
  form.findChild<QPushButton *>("resetUrl")->click();
  if (!key->text().isEmpty())
    return 9;
  form.findChild<QPushButton *>("revertProvider")->click();
  if (url->text() != endpoint || key->text() != "demo-secret")
    return 10;

  ModelPicker picker(ctx, nullptr, nullptr);
  auto *api = picker.findChild<QComboBox *>("modelProvider");
  auto *model = picker.findChild<QComboBox *>("modelId");
  auto *fetch = picker.findChild<QPushButton *>("loadModels");
  auto *apply = picker.findChild<QPushButton *>("applyModel");
  status = picker.findChild<QLabel *>("modelStatus");
  if (!api || !model || !fetch || !apply || !status)
    return 11;
  api->setCurrentText("ChatGPT");
  model->setEditText("unavailable");
  if (api->currentText() != "ChatGPT" || fetch->isEnabled() ||
      apply->isEnabled() || !status->text().contains("Settings"))
    return 15;
  api->setCurrentIndex(gemini ? 1 : 0);
  if (!model->currentText().isEmpty() || apply->isEnabled() ||
      !request.isEmpty())
    return 12;
  fetch->click();
  if (fetch->isEnabled() || apply->isEnabled() ||
      !QTest::qWaitFor([&] { return fetch->isEnabled(); }, 2500))
    return 4;
  if (!request.startsWith("GET /v1/models ") ||
      !request.toLower().contains(gemini
                                      ? "x-goog-api-key: demo-secret"
                                      : "authorization: bearer demo-secret") ||
      model->count() != 2 || model->currentText() != "model-a")
    return 5;
  model->setCurrentIndex(1);
  unauthorized = true;
  request.clear();
  fetch->click();
  if (!QTest::qWaitFor([&] { return fetch->isEnabled(); }, 2500) ||
      status->text().isEmpty() || status->text().contains("demo-secret") ||
      model->currentText() != "model-b")
    return 8;
  apply->click();
  const auto &choice = picker.selection();
  if (!choice || choice->spec.id != "model-b" ||
      choice->spec.providerId != (gemini ? "gemini" : "responses") ||
      choice->provider.get() != &choice->spec.Provider ||
      choice->spec.capabilities.streaming != gemini ||
      QSettings().contains(oldKey))
    return 13;
  ModelPicker next(ctx, &choice->spec, nullptr);
  next.findChild<QComboBox *>("modelProvider")->setCurrentIndex(gemini ? 0 : 1);
  if (!next.findChild<QComboBox *>("modelId")->currentText().isEmpty())
    return 14;
  next.findChild<QComboBox *>("modelProvider")->setCurrentIndex(gemini ? 1 : 0);
  next.findChild<QPushButton *>("loadModels")
      ->click(); // Close with a request pending.
  return 0;
}

int checkEnvironment(lyra::GlobalContext &ctx) {
  const auto saved =
      ProviderSettings::forApi(ProviderAPIType::ResponseAPI).profile();
  const auto entries = testCredentials::entries;
  qputenv("LYRALAB_PROVIDER", "deepseek");
  qputenv("LYRALAB_BASE_URL", "https://different.example");
  qputenv("LYRALAB_API_KEY", "generic-secret");
  qunsetenv("LYRALAB_MODEL");
  qunsetenv("DEEPSEEK_API_KEY");
  ModelPicker missing(ctx, nullptr, nullptr);
  if (missing.findChild<QPushButton *>("applyModel")->isEnabled() ||
      missing.findChild<QPushButton *>("loadModels")->isEnabled() ||
      !missing.findChild<QLabel *>("modelStatus")
           ->text()
           .contains("DEEPSEEK_API_KEY"))
    return 33;
  qputenv("DEEPSEEK_API_KEY", "vendor-secret");
  ModelPicker picker(ctx, nullptr, nullptr);
  picker.findChild<QPushButton *>("applyModel")->click();
  const auto &choice = picker.selection();
  if (!choice || choice->spec.id != "deepseek-flash" ||
      choice->spec.providerId != "env-deepseek" ||
      !choice->spec.capabilities.tools ||
      !choice->spec.capabilities.streaming ||
      choice->provider->data.front() != "https://api.deepseek.com")
    return 34;
  ModelPicker reopened(ctx, &choice->spec, nullptr);
  auto *source = reopened.findChild<QComboBox *>("modelProvider");
  if (source->currentData() != "environment")
    return 35;
  source->setCurrentIndex(0);
  if (!reopened.findChild<QComboBox *>("modelId")->currentText().isEmpty() ||
      reopened.findChild<QLabel *>("modelEndpoint")->toolTip() !=
          QString::fromUtf8(saved.baseUrl))
    return 36;
  ProviderEditor editor(ProviderAPIType::ResponseAPI, nullptr);
  if (editor.findChild<QLineEdit *>("apiKey")->text() !=
          QString::fromUtf8(saved.apiKey) ||
      entries != testCredentials::entries ||
      ProviderSettings::forApi(ProviderAPIType::ResponseAPI).profile() != saved)
    return 37;
  qputenv("LYRALAB_PROVIDER", "gemini");
  qputenv("LYRALAB_MODEL", "test-gemini");
  const auto gemini = ProviderSettings::fromEnvironment(ctx);
  if (!gemini || !gemini->provider || gemini->provider->protocol != "gemini" ||
      gemini->modelId != "test-gemini")
    return 38;
  for (auto url :
       {"http://remote.example", "https://user@host.example",
        "https://host.example?secret", "https://host.example/#fragment"}) {
    qputenv("LYRALAB_BASE_URL", url);
    if (ProviderSettings::fromEnvironment(ctx)->provider)
      return 39;
  }
  qputenv("LYRALAB_BASE_URL", "https://host.example");
  qputenv("LYRALAB_API_KEY", "invalid\nheader");
  if (ProviderSettings::fromEnvironment(ctx)->provider)
    return 40;
  qunsetenv("LYRALAB_PROVIDER");
  return 0;
}

int checkChatGPT(const QString &directory, lyra::GlobalContext &ctx) {
  QFile record(directory + "/oauth-account.json");
  if (!record.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
      !record.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
    return 16;
  record.write(R"({"email":"user@example.test","client_id":"test-client",
    "refresh_token":"test-only","scope":"chatgpt.tokens.use.direct resource.invoke"})");
  record.close();
  // Simulate another instance finishing sign-in after the first picker closed.
  QObject tab;
  auto &account = ChatGPTAccount::instance();
  if (!account.beginLogin(&tab).isEmpty() ||
      !QTest::qWaitFor([&] { return account.available(); }, 1000))
    return 17;
  ModelPicker picker(ctx, nullptr, nullptr);
  auto *api = picker.findChild<QComboBox *>("modelProvider");
  if (api->currentText() != "ChatGPT" ||
      picker.findChild<QLabel *>("modelEndpoint")->text() !=
          "user@example.test")
    return 18;
  picker.findChild<QComboBox *>("modelId")->setEditText("plan-model");
  picker.findChild<QPushButton *>("applyModel")->click();
  const auto &choice = picker.selection();
  if (!choice || choice->spec.providerId != ChatGPTAccount::providerId ||
      !choice->spec.capabilities.streaming ||
      !choice->spec.capabilities.tools ||
      choice->provider.get() != &choice->spec.Provider)
    return 19;
  ModelPicker reopened(ctx, &choice->spec, nullptr);
  return reopened.findChild<QComboBox *>("modelProvider")->currentText() ==
                     "ChatGPT" &&
                 reopened.findChild<QComboBox *>("modelId")->currentText() ==
                     "plan-model"
             ? 0
             : 20;
}
} // namespace

int main(int argc, char **argv) {
  qunsetenv("LYRALAB_PROVIDER");
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  QTemporaryDir root;
  if (!root.isValid())
    return 11;
  isolateWindowSettings(root);
  lyra::GlobalContext ctx{ResourceManager{root.path()}};
  const auto parent = QFileInfo(QStandardPaths::writableLocation(
                                    QStandardPaths::AppConfigLocation))
                          .absolutePath();
  if (!QDir().mkpath(parent))
    return 21;
  QTemporaryDir credentials(parent + "/account-XXXXXX");
  if (!credentials.isValid())
    return 22;
  app.setApplicationName(QFileInfo(credentials.path()).fileName());
  // Opening a picker initializes both profiles, so seed both before first use.
  QSettings().setValue("providers/responses/modelId", "old-model");
  QSettings().setValue("providers/gemini/modelId", "old-model");
  for (auto type : {ProviderAPIType::ResponseAPI, ProviderAPIType::GeminiAPI}) {
    if (const int result = checkApi(type, ctx)) {
      std::cerr << "Provider " << static_cast<int>(type)
                << " failed settings check " << result << '\n';
      return result;
    }
    app.processEvents();
  }
  if (const int result = checkEnvironment(ctx))
    return result;
  if (testCredentials::entries.size() != 2)
    return 29;
  for (const auto type :
       {ProviderAPIType::ResponseAPI, ProviderAPIType::GeminiAPI}) {
    auto &settings = ProviderSettings::forApi(type);
    settings.save({settings.profile().baseUrl, {}});
    if (!QTest::qWaitFor([&] { return settings.ready(); }, 1000) ||
        !settings.profile().apiKey.empty())
      return 30;
    ProviderSettings cleared(type);
    if (!cleared.ready() || !cleared.profile().apiKey.empty())
      return 31;
  }
  if (!testCredentials::entries.empty())
    return 32;
  return checkChatGPT(credentials.path(), ctx);
}

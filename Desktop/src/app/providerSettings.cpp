#include "providerSettings.hpp"
#include "agent/providers/geminiAPIProvider.hpp"
#include "agent/providers/responsesAPIProvider.hpp"
#include "auth/credentialStore.hpp"
#include <QApplicationStatic>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace lyra::desktop {
namespace {
Q_APPLICATION_STATIC(ProviderSettings, responses, ProviderAPIType::ResponseAPI)
Q_APPLICATION_STATIC(ProviderSettings, gemini, ProviderAPIType::GeminiAPI)

bool validEndpoint(const QString &address) {
  const QUrl endpoint(address, QUrl::StrictMode);
  const bool local = endpoint.host() == "localhost" ||
                     QHostAddress(endpoint.host()).isLoopback();
  return endpoint.isValid() && !endpoint.host().isEmpty() &&
         !endpoint.hasQuery() && !endpoint.hasFragment() &&
         endpoint.userInfo().isEmpty() &&
         (endpoint.scheme() == "https" ||
          (local && endpoint.scheme() == "http"));
}

bool validKey(const std::string &key) {
  return std::ranges::none_of(
      key, [](unsigned char c) { return c <= 32 || c >= 127; });
}

std::shared_ptr<Provider> makeConnection(GlobalContext &global,
                                         ProviderAPIType type,
                                         const ProviderProfile &profile,
                                         std::string id,
                                         bool deepSeek = false) {
  if (type == ProviderAPIType::GeminiAPI)
    return ownProvider(makeGeminiProvider(
        global, {.name = "Gemini",
                 .baseUrl = profile.baseUrl,
                 .authentication = ApiKeyAuth{profile.apiKey},
                 .providerId = std::move(id)}));
  return ownProvider(makeResponsesProvider(
      global, {.name = deepSeek ? "DeepSeek" : "OpenAI",
               .baseUrl = profile.baseUrl,
               .authentication = ApiKeyAuth{profile.apiKey},
               .requestEncryptedReasoning = !deepSeek,
               .providerId = std::move(id)}));
}
} // namespace

std::optional<EnvironmentProvider>
ProviderSettings::fromEnvironment(GlobalContext &global) {
  const auto source = qgetenv("LYRALAB_PROVIDER").trimmed().toLower();
  if (source.isEmpty())
    return std::nullopt;
  const bool deepSeek = source == "deepseek";
  if (!deepSeek && source != "responses" && source != "gemini")
    return EnvironmentProvider{
        .error = tr("Set LYRALAB_PROVIDER to deepseek, responses or gemini.")};

  // Never pair a vendor key with a configurable endpoint or a saved profile.
  const ProviderProfile profile{
      deepSeek ? "https://api.deepseek.com"
               : qgetenv("LYRALAB_BASE_URL").toStdString(),
      qgetenv(deepSeek ? "DEEPSEEK_API_KEY" : "LYRALAB_API_KEY").toStdString()};
  if (!validEndpoint(QString::fromUtf8(profile.baseUrl)))
    return EnvironmentProvider{
        .error = tr("Check LYRALAB_BASE_URL. Use HTTPS or loopback HTTP.")};
  if (profile.apiKey.empty() || !validKey(profile.apiKey))
    return EnvironmentProvider{
        .error = deepSeek ? tr("Missing or invalid DEEPSEEK_API_KEY.")
                          : tr("Missing or invalid LYRALAB_API_KEY.")};

  auto model = qgetenv("LYRALAB_MODEL").trimmed().toStdString();
  if (model.empty() && deepSeek)
    model = "deepseek-flash";
  const auto type = source == "gemini" ? ProviderAPIType::GeminiAPI
                                       : ProviderAPIType::ResponseAPI;
  return EnvironmentProvider{makeConnection(global, type, profile,
                                            "env-" + source.toStdString(),
                                            deepSeek),
                             profile.baseUrl,
                             std::move(model),
                             {}};
}

ProviderSettings &ProviderSettings::forApi(ProviderAPIType type) {
  return type == ProviderAPIType::GeminiAPI ? *gemini : *responses;
}

std::string ProviderSettings::providerId() const {
  return type == ProviderAPIType::GeminiAPI ? "gemini" : "responses";
}

QString ProviderSettings::group() const {
  return "providers/" + QString::fromUtf8(providerId());
}

QString ProviderSettings::defaultUrl() const {
  return type == ProviderAPIType::GeminiAPI
             ? QString::fromUtf8(GeminiConfig{}.baseUrl)
             : QStringLiteral("https://api.openai.com/v1");
}

ProviderSettings::ProviderSettings(ProviderAPIType type) : type(type) {
  QSettings store;
  store.beginGroup(group());
  saved.baseUrl = store.value("baseUrl", defaultUrl()).toString().toStdString();
  store.remove("modelId"); // Retire the former per-provider selection.
  hasKey = store.value("hasKey", false).toBool();
  if (hasKey)
    loadKey();
}

std::string ProviderSettings::keyName() const {
  const auto path = QSettings().fileName().toUtf8();
  return "api-" + providerId() + "-" +
         QCryptographicHash::hash(path, QCryptographicHash::Sha256)
             .toHex()
             .toStdString();
}

void ProviderSettings::loadKey() {
  if (pending || !hasKey)
    return;
  pending = true;
  message = tr("Reading the system keychain…");
  emit changed();
  credentials().read(keyName()).then(this, [this](QFuture<QByteArray> result) {
    pending = false;
    message.clear();
    saved.apiKey.clear();
    readFailed = false;
    try {
      const auto data = result.result();
      const auto record = QJsonDocument::fromJson(data).object();
      // Never apply a secret to a URL edited directly in QSettings.
      if (data.isEmpty())
        message = tr("Saved key not found. Enter it again.");
      else if (record.value("baseUrl").toString().toStdString() !=
               saved.baseUrl)
        message = tr("Saved key belongs to a different URL. Enter a new key.");
      else
        saved.apiKey = record.value("apiKey").toString().toStdString();
    } catch (...) {
      readFailed = true;
      message =
          tr("Cannot read the API key. Unlock the system keychain and retry.");
    }
    emit changed();
  });
}

void ProviderSettings::save(ProviderProfile profile) {
  if (!ready())
    return;
  if (!QSettings().isWritable()) {
    message = tr("Cannot write the connection settings.");
    emit changed();
    return;
  }
  pending = true;
  message = tr("Saving…");
  emit changed();
  QByteArray secret;
  if (!profile.apiKey.empty()) {
    secret = QJsonDocument(
                 QJsonObject{{"baseUrl", QString::fromUtf8(profile.baseUrl)},
                             {"apiKey", QString::fromUtf8(profile.apiKey)}})
                 .toJson(QJsonDocument::Compact);
  }
  auto write = secret.isEmpty() && !hasKey
                   ? QtFuture::makeReadyValueFuture(true)
                   : credentials().write(keyName(), secret);
  write.then(this, [this, profile = std::move(profile)](QFuture<bool> result) {
    pending = false;
    try {
      result.result();
      QSettings store;
      store.beginGroup(group());
      store.setValue("baseUrl", QString::fromUtf8(profile.baseUrl));
      store.setValue("hasKey", !profile.apiKey.empty());
      store.sync();
      if (store.status() == QSettings::NoError) {
        saved = profile;
        hasKey = !saved.apiKey.empty();
        message = tr("Settings saved.");
      } else {
        message = tr("Keychain updated, but the connection settings could not "
                     "be saved.");
      }
    } catch (...) {
      message = tr(
          "Keychain update failed. Unlock the system keychain and try again.");
    }
    emit changed();
  });
}

ProviderProfile ProviderEditorElements::draft() const {
  return {url->text().trimmed().toStdString(),
          key->text().trimmed().toStdString()};
}

void ProviderEditorElements::reload() {
  const auto &profile = settings->profile();
  url->setText(QString::fromUtf8(profile.baseUrl));
  url->setCursorPosition(0);
  key->setText(QString::fromUtf8(profile.apiKey));
  updateControls();
}

void ProviderEditorElements::onRevert() {
  if (settings->ready())
    reload();
  else
    settings->loadKey();
}

void ProviderEditorElements::onEdit() { updateControls(); }

void ProviderEditorElements::updateControls() {
  edited = draft() != settings->profile();
  const bool ready = settings->ready();
  url->setEnabled(ready);
  key->setEnabled(ready);
  save->setEnabled(ready && edited);
  revert->setText(!ready && !settings->busy() ? QObject::tr("Retry")
                                              : QObject::tr("Revert"));
  revert->setEnabled(!settings->busy() && (edited || !ready));
  reset->setEnabled(ready && url->text() != settings->defaultUrl());
  status->hide();
  status->clear();
  if (!ready)
    showStatus(settings->notice());
}

void ProviderEditorElements::showStatus(const QString &message) {
  status->setText(message);
  status->show();
}

void ProviderEditorElements::onProfileChanged() {
  if (edited)
    updateControls();
  else
    reload();
  if (!settings->notice().isEmpty())
    showStatus(settings->notice());
}

void ProviderEditorElements::onEndpointChanged() {
  // Never carry a key to a different endpoint.
  key->setText({});
  updateControls();
}

void ProviderEditorElements::onReset() {
  url->setText(settings->defaultUrl());
  url->setCursorPosition(0);
}

bool ProviderEditorElements::validate() {
  if (!validEndpoint(url->text().trimmed())) {
    showStatus(
        QObject::tr("Use an HTTPS base URL without credentials, query or "
                    "fragment. HTTP is allowed on localhost."));
    url->setFocus();
    return false;
  }
  if (!validKey(draft().apiKey)) {
    showStatus(
        QObject::tr("Check the API key for spaces or invalid characters."));
    key->setFocus();
    return false;
  }
  return true;
}

void ProviderEditorElements::onSave() {
  if (!validate())
    return;
  settings->save(draft());
}

std::shared_ptr<Provider>
ProviderSettings::createProvider(GlobalContext &global) const {
  if (!ready())
    return {};
  return makeConnection(global, type, saved, providerId());
}

ProviderEditor::ProviderEditor(ProviderAPIType type, QWidget *parent)
    : QFrame(parent) {
  auto &ui = reflected.wrapped_object();
  ui.settings = &ProviderSettings::forApi(type);
  setObjectName(type == ProviderAPIType::GeminiAPI ? "geminiEditor"
                                                   : "responsesEditor");
  setStyleSheet(R"(
    QFrame#geminiEditor, QFrame#responsesEditor { background: palette(base); border-radius: 14px; }
    QLabel { font-size: 14px; font-weight: 600; }
    QLabel#hint, QLabel#providerStatus { font-size: 13px; font-weight: normal; }
    QLineEdit { background: palette(alternate-base); color: palette(text);
      border: 1px solid palette(midlight); border-radius: 8px; padding: 0 10px;
      font-size: 14px; min-height: 38px; }
    QLineEdit:focus { border-color: #6579e6; }
    QPushButton { border: 1px solid palette(midlight); border-radius: 8px;
      padding: 0 12px; min-height: 38px; font-size: 14px; font-weight: 600; }
    QPushButton:hover, QPushButton:focus { border-color: #6579e6; }
    QPushButton#resetUrl { border: none; padding: 0; min-height: 24px; color: #5367dc; }
    QPushButton#resetUrl:disabled { color: palette(placeholder-text); }
    QPushButton#saveProvider { background: #5367dc; color: white; border: none; padding: 0 18px; }
    QPushButton#saveProvider:hover, QPushButton#saveProvider:focus { background: #4153b8; }
    QPushButton#saveProvider:disabled { background: palette(midlight); color: palette(placeholder-text); }
  )");

  auto *form = new QVBoxLayout(this);
  form->setContentsMargins(20, 16, 20, 20);
  form->setSpacing(8);
  auto button = [this](const QString &name, const QString &text) {
    auto *item = new QPushButton(text, this);
    item->setObjectName(name);
    item->setCursor(Qt::PointingHandCursor);
    return item;
  };
  auto *urlRow = new QHBoxLayout;
  auto *urlTitle = new QLabel(type == ProviderAPIType::GeminiAPI
                                  ? tr("Gemini API base URL")
                                  : tr("Responses API base URL"),
                              this);
  urlTitle->setWordWrap(true);
  urlRow->addWidget(urlTitle, 1);
  ui.reset = button("resetUrl", tr("Use default"));
  urlRow->addWidget(ui.reset);
  form->addLayout(urlRow);
  ui.url = new QLineEdit(this);
  ui.url->setObjectName("baseUrl");
  ui.url->setAccessibleName(tr("Base URL"));
  ui.url->setPlaceholderText(ui.settings->defaultUrl());
  ui.url->setInputMethodHints(Qt::ImhUrlCharactersOnly);
  form->addWidget(ui.url);
  form->addSpacing(8);
  form->addWidget(new QLabel(tr("API key"), this));
  ui.key = new QLineEdit(this);
  ui.key->setObjectName("apiKey");
  ui.key->setAccessibleName(tr("API key"));
  ui.key->setEchoMode(QLineEdit::Password);
  ui.key->setClearButtonEnabled(true);
  ui.key->setPlaceholderText(tr("Enter an API key"));
  form->addWidget(ui.key);
  auto *hint = new QLabel(tr("Saved in the system keychain. Clear the field "
                             "and save to remove the key."),
                          this);
  hint->setObjectName("hint");
  hint->setWordWrap(true);
  auto muted = hint->palette();
  auto textColor = muted.text().color();
  textColor.setAlphaF(0.7);
  muted.setColor(QPalette::WindowText, textColor);
  hint->setPalette(muted);
  form->addWidget(hint);
  form->addSpacing(10);
  ui.status = new QLabel(this);
  ui.status->setObjectName("providerStatus");
  ui.status->setTextFormat(Qt::PlainText);
  ui.status->setWordWrap(true);
  ui.status->hide();
  auto *footer = new QHBoxLayout;
  form->addWidget(ui.status);
  footer->addStretch();
  ui.revert = button("revertProvider", tr("Revert"));
  footer->addWidget(ui.revert);
  ui.save = button("saveProvider", tr("Save"));
  footer->addWidget(ui.save);
  form->addLayout(footer);

  connect(ui.revert, &QPushButton::clicked, this,
          [this] { reflected.onRevert(); });
  connect(ui.reset, &QPushButton::clicked, this,
          [this] { reflected.onReset(); });
  connect(ui.url, &QLineEdit::textChanged, this,
          [this] { reflected.onEndpointChanged(); });
  connect(ui.key, &QLineEdit::textChanged, this,
          [this] { reflected.onEdit(); });
  connect(ui.save, &QPushButton::clicked, this, [this] { reflected.onSave(); });
  connect(ui.settings, &ProviderSettings::changed, this,
          [this] { reflected.onProfileChanged(); });
  reflected.onProfileChanged();
}

} // namespace lyra::desktop

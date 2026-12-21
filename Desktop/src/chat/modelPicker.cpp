#include "modelPicker.hpp"
#include "agent/types/errorTypes.hpp"
#include "app/chatGPTAccount.hpp"
#include "app/preferenceCombo.hpp"
#include "auth/credentialStore.hpp"
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace lyra::desktop {
namespace {
QString fetchError(const LLMError &error) {
  switch (error.code) {
  case LLMErrorCode::Authentication:
  case LLMErrorCode::PermissionDenied:
    return QObject::tr("Access denied. Check the API key and permissions.");
  case LLMErrorCode::RateLimit:
    return QObject::tr("Rate limit reached. Try again later.");
  case LLMErrorCode::Timeout:
    return QObject::tr("Request timed out. Check the base URL.");
  case LLMErrorCode::Network:
    return QObject::tr("Could not reach the provider. Check the base URL.");
  default:
    return QObject::tr("Could not load models. Check the API endpoint.");
  }
}
} // namespace

bool ModelPickerElements::usesAccount() const {
  return api->currentData().toString() == ChatGPTAccount::providerId;
}

std::shared_ptr<Provider> ModelPickerElements::createProvider() const {
  if (usesEnvironment())
    return environment->provider;
  return usesAccount() ? ChatGPTAccount::instance().createProvider(*global)
                       : settings().createProvider(*global);
}

bool ModelPickerElements::usesEnvironment() const {
  return api->currentData().toString() == "environment";
}

bool ModelPickerElements::connectionReady() const {
  if (usesEnvironment())
    return environment->provider != nullptr;
  return usesAccount() ? ChatGPTAccount::instance().available()
                       : settings().ready();
}

ProviderSettings &ModelPickerElements::settings() const {
  return ProviderSettings::forApi(api->currentData().value<ProviderAPIType>());
}

void ModelPickerElements::resetProvider() {
  models.clear();
  provider.reset();
  model->clear();
  model->clearEditText();
  setBusy(false);
  if (usesAccount()) {
    auto &account = ChatGPTAccount::instance();
    const auto name = account.accountName();
    endpoint->setText(endpoint->fontMetrics().elidedText(
        name, Qt::ElideMiddle, picker->width() - 122));
    endpoint->setToolTip(name);
    status->setText(
        account.available() ? QObject::tr("Uses your ChatGPT plan.")
        : account.busy()
            ? account.notice()
            : QObject::tr("Connect ChatGPT in Settings → Providers → OpenAI."));
    return;
  }
  const auto address = QString::fromUtf8(
      usesEnvironment() ? environment->baseUrl : settings().profile().baseUrl);
  endpoint->setText(endpoint->fontMetrics().elidedText(
      QUrl(address).host(), Qt::ElideMiddle, picker->width() - 122));
  endpoint->setToolTip(address);
  if (usesEnvironment()) {
    status->setText(
        environment->provider
            ? QObject::tr("Uses environment variables for this process.")
            : environment->error);
    model->setEditText(QString::fromUtf8(environment->modelId));
    return;
  }
  status->setText(
      settings().ready()
          ? QObject::tr("Uses the connection saved in Settings → Providers.")
          : settings().notice());
  apply->setEnabled(false);
}

void ModelPickerElements::onProviderChanged() { resetProvider(); }

void ModelPickerElements::onProfileChanged(ProviderAPIType type) {
  if (!usesAccount() && !usesEnvironment() && settings().type == type)
    invalidate();
}

void ModelPickerElements::onAccountChanged() {
  if (usesAccount())
    invalidate();
}

void ModelPickerElements::invalidate() {
  if (!api->isEnabled()) {
    stale = true;
    return;
  }
  const auto previous = model->currentText();
  resetProvider();
  if (!previous.isEmpty())
    model->setEditText(previous);
}

void ModelPickerElements::onModelEdited() {
  apply->setEnabled(model->isEnabled() &&
                    !model->currentText().trimmed().isEmpty());
}

void ModelPickerElements::setBusy(bool busy) {
  api->setEnabled(!busy);
  const bool enabled = !busy && connectionReady();
  model->setEnabled(enabled);
  fetch->setEnabled(enabled);
  fetch->setText(busy ? QObject::tr("Loading…") : QObject::tr("Load models"));
  onModelEdited();
}

void ModelPickerElements::onFetch() {
  if (!fetch->isEnabled())
    return;
  try {
    if (!provider)
      provider = createProvider();
    if (!provider)
      return resetProvider();
    setBusy(true);
    stale = false;
    status->setText(QObject::tr("Requesting available models…"));
    // A shared transport keeps running after the picker closes. Keep the
    // borrowed provider alive until the model list has been constructed.
    watcher->setFuture(
        provider->get_models(*provider, *global)
            .then([keepAlive = provider](std::vector<ModelSpec> result) {
              return result;
            }));
  } catch (...) {
    setBusy(false);
    status->setText(QObject::tr("Could not start the model request."));
  }
}

void ModelPickerElements::onFinished() {
  setBusy(false);
  if (stale) {
    resetProvider();
    return;
  }
  try {
    auto future = watcher->future();
    future.waitForFinished();
    if (future.isCanceled() || !future.resultCount()) {
      status->setText(QObject::tr("Request canceled."));
      return;
    }
    models = future.result();
    QStringList ids;
    for (const auto &entry : models)
      ids.append(QString::fromUtf8(entry.id));
    ids.removeDuplicates();
    ids.sort();
    const auto current = model->currentText();
    model->clear();
    model->addItems(ids);
    if (!current.isEmpty())
      model->setCurrentText(current);
    status->setText(
        ids.isEmpty() ? QObject::tr("No models returned. Enter an ID manually.")
                      : QObject::tr("Models loaded (%1).").arg(ids.size()));
  } catch (const CredentialError &) {
    status->setText(
        QObject::tr("Unlock the system keychain and load models again."));
  } catch (const LLMException &error) {
    if (usesAccount()) {
      status->setText(QObject::tr("Could not load ChatGPT models. Check your "
                                  "connection and plan access."));
      ChatGPTAccount::instance().checkPermission();
    } else {
      status->setText(fetchError(error.error()));
    }
  } catch (...) {
    status->setText(QObject::tr("Could not load models."));
  }
}

void ModelPickerElements::onApply() {
  const auto text = model->currentText().trimmed();
  if (text.isEmpty() || !apply->isEnabled())
    return;
  if (!provider)
    provider = createProvider();
  if (!provider)
    return resetProvider();
  const auto id = text.toStdString();
  const auto found = std::ranges::find(models, id, &ModelSpec::id);
  if (found != models.end()) {
    selection.emplace(provider, *found);
  } else {
    ModelSpec spec{id, text, *provider};
    spec.providerId = provider->id;
    selection.emplace(provider, std::move(spec));
  }
  if (usesAccount() || provider->id == "env-deepseek") {
    selection->spec.capabilities.streaming = true;
    selection->spec.capabilities.tools = true;
  }
  picker->accept();
}

void ModelPickerElements::restore(const ModelSpec &current) {
  model->setEditText(QString::fromUtf8(current.id));
  // Keep discovered capabilities without borrowing the previous provider.
  provider = createProvider();
  if (provider)
    models.push_back({current.id, current.name, *provider, current.capabilities,
                      current.context_window, current.max_output_tokens,
                      provider->id});
}

void ModelPickerElements::onClear() {
  selection.reset();
  picker->accept();
}

ModelPicker::ModelPicker(GlobalContext &global, const ModelSpec *current,
                         QWidget *parent)
    : QDialog(parent) {
  auto &ui = reflected.wrapped_object();
  ui.global = &global;
  ui.picker = this;
  ui.watcher = &watcher;
  setObjectName("modelPicker");
  setWindowTitle(tr("Choose model"));
  setStyleSheet(R"(
    QDialog { background: palette(base); }
    QLabel { font-size: 14px; font-weight: 600; }
    QLabel#modelStatus, QLabel#modelEndpoint { font-size: 13px; font-weight: normal; }
    QComboBox { background: palette(alternate-base); border: 1px solid palette(midlight);
      border-radius: 8px; padding: 0 10px; min-height: 38px; font-size: 14px; }
    QComboBox:focus, QComboBox:hover { border-color: #6579e6; }
    QComboBox::drop-down { border: none; width: 30px; }
    QComboBox QLineEdit { border: none; background: transparent; }
    QPushButton { border: 1px solid palette(midlight); border-radius: 8px;
      padding: 0 12px; min-height: 36px; font-size: 14px; font-weight: 600; }
    QPushButton:hover, QPushButton:focus { border-color: #6579e6; }
    QPushButton#loadModels, QPushButton#clearModel { border: none; padding: 0; color: #5367dc; }
    QPushButton#applyModel { background: #5367dc; color: white; border: none; }
    QPushButton#applyModel:hover, QPushButton#applyModel:focus { background: #4153b8; }
    QPushButton#applyModel:disabled { background: palette(midlight); color: palette(placeholder-text); }
  )");
  auto *form = new QVBoxLayout(this);
  form->setContentsMargins(20, 18, 20, 20);
  form->setSpacing(9);
  auto button = [this](const QString &name, const QString &label) {
    auto *item = new QPushButton(label, this);
    item->setObjectName(name);
    item->setAutoDefault(false);
    item->setCursor(Qt::PointingHandCursor);
    return item;
  };
  auto *providerRow = new QHBoxLayout;
  providerRow->addWidget(new QLabel(tr("Provider"), this));
  ui.endpoint = new QLabel(this);
  ui.endpoint->setObjectName("modelEndpoint");
  ui.endpoint->setTextFormat(Qt::PlainText);
  ui.endpoint->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  ui.endpoint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  providerRow->addWidget(ui.endpoint, 1);
  form->addLayout(providerRow);
  ui.api = new PreferenceCombo(this);
  ui.api->setObjectName("modelProvider");
  ui.api->setAccessibleName(tr("Provider"));
  ui.api->addItem(tr("OpenAI Responses"),
                  QVariant::fromValue(ProviderAPIType::ResponseAPI));
  ui.api->addItem(tr("Gemini"),
                  QVariant::fromValue(ProviderAPIType::GeminiAPI));
  auto &account = ChatGPTAccount::instance();
  ui.api->addItem(tr("ChatGPT"), QString::fromUtf8(ChatGPTAccount::providerId));
  ui.environment = ProviderSettings::fromEnvironment(global);
  if (ui.environment) {
    const auto &connection = ui.environment->provider;
    ui.api->addItem(
        connection
            ? tr("Environment · %1").arg(QString::fromUtf8(connection->name))
            : tr("Environment"),
        QStringLiteral("environment"));
  }
  if (ui.environment &&
      (!current || (ui.environment->provider &&
                    current->providerId == ui.environment->provider->id)))
    ui.api->setCurrentIndex(ui.api->count() - 1);
  else if (current ? current->providerId == ChatGPTAccount::providerId
                   : account.available() || account.restoring())
    ui.api->setCurrentIndex(
        ui.api->findData(QString::fromUtf8(ChatGPTAccount::providerId)));
  else if (current)
    ui.api->setCurrentIndex(ui.api->findData(
        QVariant::fromValue(current->Provider.protocol == "gemini"
                                ? ProviderAPIType::GeminiAPI
                                : ProviderAPIType::ResponseAPI)));
  form->addWidget(ui.api);
  auto *modelRow = new QHBoxLayout;
  modelRow->addWidget(new QLabel(tr("Model ID"), this));
  modelRow->addStretch();
  ui.fetch = button("loadModels", tr("Load models"));
  modelRow->addWidget(ui.fetch);
  form->addLayout(modelRow);
  ui.model = new PreferenceCombo(this);
  ui.model->setObjectName("modelId");
  ui.model->setAccessibleName(tr("Model ID"));
  ui.model->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  ui.model->setEditable(true);
  ui.model->setInsertPolicy(QComboBox::NoInsert);
  ui.model->lineEdit()->setPlaceholderText(tr("Enter an ID or load models"));
  form->addWidget(ui.model);
  ui.status = new QLabel(this);
  ui.status->setObjectName("modelStatus");
  ui.status->setWordWrap(true);
  ui.status->setTextFormat(Qt::PlainText);
  form->addWidget(ui.status);
  form->addSpacing(8);
  auto *footer = new QHBoxLayout;
  auto *clear = button("clearModel", tr("Clear"));
  clear->setVisible(current != nullptr);
  footer->addWidget(clear);
  footer->addStretch();
  auto *cancel = button("cancelModel", tr("Cancel"));
  footer->addWidget(cancel);
  ui.apply = button("applyModel", tr("Select"));
  ui.apply->setDefault(true);
  footer->addWidget(ui.apply);
  form->addLayout(footer);
  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
  connect(clear, &QPushButton::clicked, this, [this] { reflected.onClear(); });
  connect(ui.api, &QComboBox::currentIndexChanged, this,
          [this] { reflected.onProviderChanged(); });
  connect(ui.model, &QComboBox::currentTextChanged, this,
          [this] { reflected.onModelEdited(); });
  connect(ui.fetch, &QPushButton::clicked, this,
          [this] { reflected.onFetch(); });
  connect(&watcher, &ModelWatcher::finished, this,
          [this] { reflected.onFinished(); });
  connect(ui.apply, &QPushButton::clicked, this,
          [this] { reflected.onApply(); });
  connect(&account, &ChatGPTAccount::changed, this,
          [this] { reflected.onAccountChanged(); });
  for (auto type : {ProviderAPIType::ResponseAPI, ProviderAPIType::GeminiAPI})
    connect(&ProviderSettings::forApi(type), &ProviderSettings::changed, this,
            [this, type] { reflected.onProfileChanged(type); });
  setFixedWidth(std::clamp(parent ? parent->width() - 24 : 400, 280, 400));
  reflected.onProviderChanged();
  if (current)
    reflected.restore(*current);
}
} // namespace lyra::desktop

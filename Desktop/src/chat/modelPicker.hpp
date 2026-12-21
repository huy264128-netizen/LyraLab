#pragma once

#include "app/providerSettings.hpp"
#include "context/sessionManager.hpp"
#include <QDialog>
#include <QFutureWatcher>

class QComboBox;
class QLabel;
class QPushButton;

namespace lyra::desktop {
class ModelPicker;
using ModelWatcher = QFutureWatcher<std::vector<ModelSpec>>;

struct ModelPickerElements {
  GlobalContext *global = nullptr;
  ModelPicker *picker = nullptr;
  QComboBox *api = nullptr;
  QComboBox *model = nullptr;
  QLabel *endpoint = nullptr;
  QLabel *status = nullptr;
  QPushButton *fetch = nullptr;
  QPushButton *apply = nullptr;
  ModelWatcher *watcher = nullptr;
  std::optional<EnvironmentProvider> environment;
  std::shared_ptr<Provider> provider;
  std::vector<ModelSpec> models;
  std::optional<ChatModel> selection;
  bool stale = false;

  void onProviderChanged();
  void onProfileChanged(ProviderAPIType type);
  void onAccountChanged();
  void restore(const ModelSpec &current);
  void onModelEdited();
  void onFetch();
  void onFinished();
  void onApply();
  void onClear();

private:
  bool usesAccount() const;
  ProviderSettings &settings() const;
  std::shared_ptr<Provider> createProvider() const;
  bool usesEnvironment() const;
  bool connectionReady() const;
  void invalidate();
  void resetProvider();
  void setBusy(bool busy);
};

using ReflectedModelPickerElements = maotl::reflectable<ModelPickerElements>;

class ModelPicker final : public QDialog {
  Q_OBJECT
public:
  explicit ModelPicker(GlobalContext &global, const ModelSpec *current,
                       QWidget *parent);
  const std::optional<ChatModel> &selection() const {
    return reflected.wrapped_object().selection;
  }

private:
  ModelWatcher watcher;
  ReflectedModelPickerElements reflected{};
};
} // namespace lyra::desktop

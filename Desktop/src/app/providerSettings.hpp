#pragma once

#include "agent/types/providerTypes.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QFrame>
#include <memory>
#include <optional>

class QLabel;
class QLineEdit;
class QPushButton;

namespace lyra::desktop {

struct ProviderProfile {
  std::string baseUrl;
  std::string apiKey;
  bool operator==(const ProviderProfile &) const = default;
};

// A picker-local connection. The key is bound in GlobalContext, never in
// the editable profile or the model metadata.
struct EnvironmentProvider {
  std::shared_ptr<Provider> provider;
  std::string baseUrl;
  std::string modelId;
  QString error;
};

// One profile per API, shared by every settings tab in this process.
class ProviderSettings final : public QObject {
  Q_OBJECT
public:
  explicit ProviderSettings(ProviderAPIType type);
  static ProviderSettings &forApi(ProviderAPIType type);

  static std::optional<EnvironmentProvider>
  fromEnvironment(GlobalContext &global);

  const ProviderAPIType type;
  QString defaultUrl() const;
  std::string providerId() const;
  std::shared_ptr<Provider> createProvider(GlobalContext &global) const;
  const ProviderProfile &profile() const { return saved; }
  void save(ProviderProfile profile);
  void loadKey();
  bool busy() const { return pending; }
  bool ready() const { return !pending && !readFailed; }
  QString notice() const { return message; }

signals:
  void changed();

private:
  QString group() const;
  std::string keyName() const;
  ProviderProfile saved;
  QString message;
  bool pending = false;
  bool readFailed = false;
  bool hasKey = false;
};

struct ProviderEditorElements {
  ProviderSettings *settings = nullptr;
  QLineEdit *url = nullptr;
  QLineEdit *key = nullptr;
  QPushButton *reset = nullptr;
  QPushButton *save = nullptr;
  QPushButton *revert = nullptr;
  QLabel *status = nullptr;
  bool edited = false;

  void reload();
  void onRevert();
  void onReset();
  void onProfileChanged();
  void onEdit();
  void onEndpointChanged();
  void onSave();

private:
  ProviderProfile draft() const;
  void showStatus(const QString &message);
  void updateControls();
  bool validate();
};

using ReflectedProviderEditorElements =
    maotl::reflectable<ProviderEditorElements>;

class ProviderEditor final : public QFrame {
public:
  explicit ProviderEditor(ProviderAPIType type, QWidget *parent);

private:
  ReflectedProviderEditorElements reflected{};
};

} // namespace lyra::desktop

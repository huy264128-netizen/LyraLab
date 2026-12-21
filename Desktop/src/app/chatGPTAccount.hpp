#pragma once

#include <QFutureWatcher>
#include <QUrl>
#include <memory>

namespace lyra {
struct GlobalContext;
}
namespace lyra::desktop {
class ChatGPTOAuth;
struct Provider;

// All windows and account-backed providers share one credential lock.
class ChatGPTAccount final : public QObject {
  Q_OBJECT
public:
  ChatGPTAccount();
  static ChatGPTAccount &instance();
  static constexpr auto providerId = "chatgpt-account";

  bool signedIn() const;
  bool available() const;
  bool restoring() const { return operation == Operation::Restore; }
  bool busy() const { return operation != Operation::Idle; }
  QString accountName() const;
  QString notice() const { return message; }
  QUrl beginLogin(QObject *tab);
  void cancelLogin();
  void signOut();
  std::shared_ptr<Provider> createProvider(GlobalContext &global) const;
  void checkPermission();

signals:
  void changed();
  void loginFinished();

private:
  enum class Operation { Idle, Restore, Login, Logout };
  bool openAccount();
  void finish(QString notice);

  std::shared_ptr<ChatGPTOAuth> auth;
  QFutureWatcher<bool> restore;
  QFutureWatcher<QString> login;
  QFutureWatcher<bool> logout;
  Operation operation = Operation::Idle;
  QString message;
  QMetaObject::Connection tabClosed;
  bool canceled = false;
};
} // namespace lyra::desktop

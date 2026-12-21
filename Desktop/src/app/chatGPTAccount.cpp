#include "chatGPTAccount.hpp"
#include "agent/providers/responsesAPIProvider.hpp"
#include "auth/chatGPTOAuth.hpp"
#include "auth/credentialStore.hpp"
#include <QApplicationStatic>
#include <QFileInfo>
#include <QStandardPaths>

namespace lyra::desktop {
namespace {
Q_APPLICATION_STATIC(ChatGPTAccount, account)

ChatGPTOAuth::Config storage() {
  const auto path =
      QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
  if (path.isEmpty())
    return {};
  return {path + "/oauth-account.json", path + "/oauth-host.json"};
}
} // namespace

ChatGPTAccount &ChatGPTAccount::instance() { return *account; }

ChatGPTAccount::ChatGPTAccount() {
  connect(&restore, &QFutureWatcher<bool>::finished, this, [this] {
    try {
      restore.result();
      finish({});
    } catch (...) {
      auth.reset();
      finish(tr("Cannot restore ChatGPT credentials. Unlock the system "
                "keychain and try again."));
    }
  });
  // Don't create a host identity just because someone opened Settings.
  if (QFileInfo::exists(storage().credentialFile))
    openAccount();
  connect(&login, &QFutureWatcher<QString>::finished, this, [this] {
    disconnect(tabClosed);
    try {
      login.future().waitForFinished();
      finish({});
    } catch (const CredentialError &) {
      finish(tr(
          "Could not save sign-in. Unlock the system keychain and try again."));
    } catch (...) {
      finish(canceled ? QString{}
                      : tr("Sign-in failed or timed out. Try again."));
    }
  });
  connect(&logout, &QFutureWatcher<bool>::finished, this, [this] {
    try {
      const bool revoked = logout.result();
      finish(revoked ? tr("Signed out.")
                     : tr("Signed out locally. Remote revocation could not be "
                          "confirmed."));
    } catch (const CredentialError &) {
      finish(tr("Could not remove the saved token. Unlock the system keychain "
                "and retry sign-out."));
    } catch (...) {
      finish(tr("Could not sign out. Please try again."));
    }
  });
}

bool ChatGPTAccount::openAccount() {
  if (!auth) {
    try {
      auth = std::make_shared<ChatGPTOAuth>(storage());
      auto pending = auth->restored();
      if (!pending.isFinished() || pending.isCanceled()) {
        operation = Operation::Restore;
        message = tr("Reading the system keychain…");
        restore.setFuture(pending);
        return false;
      }
    } catch (...) {
      message = tr("Cannot open ChatGPT credentials. Check file permissions or "
                   "close other instances.");
      return false;
    }
  }
  return true;
}

bool ChatGPTAccount::signedIn() const { return auth && auth->isSignedIn(); }

bool ChatGPTAccount::available() const {
  return !busy() && signedIn() && auth->hasPlanPermission();
}

QString ChatGPTAccount::accountName() const {
  return signedIn() ? auth->accountName() : QString{};
}

void ChatGPTAccount::finish(QString notice) {
  const bool wasLogin = operation == Operation::Login;
  operation = Operation::Idle;
  message = std::move(notice);
  if (wasLogin)
    emit loginFinished();
  emit changed();
}

QUrl ChatGPTAccount::beginLogin(QObject *tab) {
  if (busy() || available())
    return {};
  if (!openAccount() || available()) {
    emit changed();
    return {};
  }
  try {
    auto attempt = auth->beginLogin(signedIn());
    operation = Operation::Login;
    canceled = false;
    message = tr("Waiting for ChatGPT sign-in…");
    tabClosed =
        connect(tab, &QObject::destroyed, this, &ChatGPTAccount::cancelLogin);
    login.setFuture(attempt.completion);
    emit changed();
    return attempt.authorizationUrl;
  } catch (...) {
    finish(
        tr("Cannot start sign-in. Check that local connections are allowed."));
    return {};
  }
}

void ChatGPTAccount::cancelLogin() {
  if (operation == Operation::Login && !login.future().isFinished()) {
    canceled = true;
    auth->cancelLogin();
  }
}

void ChatGPTAccount::signOut() {
  if (busy() || !signedIn())
    return;
  try {
    operation = Operation::Logout;
    message = tr("Signing out…");
    logout.setFuture(auth->signOut());
    emit changed();
  } catch (...) {
    finish(tr("Could not sign out. Please try again."));
  }
}

void ChatGPTAccount::checkPermission() {
  // A rejected refresh can invalidate saved credentials during model discovery.
  if (!busy() && !available())
    finish(tr("ChatGPT access expired. Authorize again to load models."));
}

std::shared_ptr<Provider>
ChatGPTAccount::createProvider(GlobalContext &global) const {
  if (!available())
    return {};
  return ownProvider(
      makeResponsesProvider(global, {.name = "ChatGPT",
                                     .baseUrl = auth->resource(),
                                     .authentication = OAuthAuth{auth},
                                     .providerId = providerId}));
}
} // namespace lyra::desktop

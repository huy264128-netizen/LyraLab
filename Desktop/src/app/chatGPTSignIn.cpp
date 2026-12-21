#include "chatGPTSignIn.hpp"
#include "chatGPTAccount.hpp"
#include <QBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>

namespace lyra::desktop {
void ChatGPTSignInElements::onLogin() { emit card->signInRequested(); }

void ChatGPTSignInElements::onLogout() { ChatGPTAccount::instance().signOut(); }

void ChatGPTSignInElements::sync() {
  const auto &account = ChatGPTAccount::instance();
  const bool connected = account.signedIn();
  identity->setText(connected ? account.accountName()
                              : ChatGPTSignIn::tr("ChatGPT"));
  QString info = account.notice();
  if (info.isEmpty()) {
    if (account.available())
      info = ChatGPTSignIn::tr("Connected. Choose ChatGPT in chat.");
    else if (connected)
      info = ChatGPTSignIn::tr("Allow access to use models from your plan.");
    else
      info = ChatGPTSignIn::tr("Use your ChatGPT plan without an API key.");
  }
  login->setText(connected ? ChatGPTSignIn::tr("Allow plan access")
                           : ChatGPTSignIn::tr("Continue with ChatGPT"));
  login->setVisible(!connected || (!account.available() && !account.busy()));
#ifdef LYRALAB_HAS_BROWSER
  login->setEnabled(!account.busy());
#else
  login->setDisabled(true);
  if (!account.available() && !account.busy())
    info =
        ChatGPTSignIn::tr("Sign-in requires a build with the LyraLab browser.");
#endif
  logout->setVisible(connected);
  logout->setEnabled(!account.busy());
  status->setText(info);
}

ChatGPTSignIn::ChatGPTSignIn(QWidget *parent) : QFrame(parent) {
  auto &ui = reflected.wrapped_object();
  ui.card = this;
  setObjectName("chatGPTAccount");
  setStyleSheet(R"(
    QFrame#chatGPTAccount { background: palette(base); border-radius: 14px; }
    QLabel { font-size: 15px; font-weight: 600; }
    QLabel#chatGPTStatus { font-size: 13px; font-weight: normal; }
    QPushButton { padding: 0 14px; min-height: 38px; border-radius: 9px;
      border: 1px solid palette(midlight); font-size: 14px; font-weight: 600; }
    QPushButton:hover, QPushButton:focus { border-color: #6579e6; }
    QPushButton#chatGPTLogin { color: white; background: #191919; border: none; }
    QPushButton#chatGPTLogin:hover, QPushButton#chatGPTLogin:focus { background: #393939; }
    QPushButton:disabled, QPushButton#chatGPTLogin:disabled {
      background: palette(midlight); color: palette(placeholder-text); }
  )");
  ui.row = new QBoxLayout(QBoxLayout::TopToBottom, this);
  ui.row->setContentsMargins(20, 16, 20, 16);
  ui.row->setSpacing(12);
  auto *description = new QVBoxLayout;
  description->setSpacing(4);
  ui.identity = new QLabel(this);
  ui.identity->setTextFormat(Qt::PlainText);
  ui.identity->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  description->addWidget(ui.identity);
  ui.status = new QLabel(this);
  ui.status->setObjectName("chatGPTStatus");
  ui.status->setTextFormat(Qt::PlainText);
  ui.status->setWordWrap(true);
  description->addWidget(ui.status);
  ui.row->addLayout(description, 1);
  ui.login = new QPushButton(this);
  ui.login->setObjectName("chatGPTLogin");
  ui.logout = new QPushButton(tr("Sign out"), this);
  ui.logout->setObjectName("chatGPTLogout");
  for (auto *button : {ui.login, ui.logout}) {
    button->setCursor(Qt::PointingHandCursor);
    ui.row->addWidget(button);
  }
  connect(ui.login, &QPushButton::clicked, this,
          [this] { reflected.onLogin(); });
  connect(ui.logout, &QPushButton::clicked, this,
          [this] { reflected.onLogout(); });
  connect(&ChatGPTAccount::instance(), &ChatGPTAccount::changed, this,
          [this] { reflected.sync(); });
  reflected.sync();
}

void ChatGPTSignIn::resizeEvent(QResizeEvent *event) {
  QFrame::resizeEvent(event);
  reflected.wrapped_object().row->setDirection(event->size().width() >= 560
                                                   ? QBoxLayout::LeftToRight
                                                   : QBoxLayout::TopToBottom);
}
} // namespace lyra::desktop

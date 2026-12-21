#pragma once

#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QFrame>

class QBoxLayout;
class QLabel;
class QPushButton;

namespace lyra::desktop {
class ChatGPTSignIn;

struct ChatGPTSignInElements {
  ChatGPTSignIn *card = nullptr;
  QBoxLayout *row = nullptr;
  QLabel *identity = nullptr;
  QLabel *status = nullptr;
  QPushButton *login = nullptr;
  QPushButton *logout = nullptr;

  void onLogin();
  void onLogout();
  void sync();
};
using ReflectedChatGPTSignInElements =
    maotl::reflectable<ChatGPTSignInElements>;

class ChatGPTSignIn final : public QFrame {
  Q_OBJECT
public:
  explicit ChatGPTSignIn(QWidget *parent);

signals:
  void signInRequested();

private:
  void resizeEvent(QResizeEvent *event) override;
  ReflectedChatGPTSignInElements reflected{};
};
} // namespace lyra::desktop

#pragma once

#include "context/sessionManager.hpp"
#include "window/window.hpp"
#include <QElapsedTimer>
#include <QTimer>
#include <QToolButton>
#include <QUuid>

class QMenu;

namespace lyra::desktop {

class SessionButton;

struct ChatWindowElements {
  Window *window = nullptr;
  SessionButton *sessions = nullptr;
  QMenu *menu = nullptr;
  QTimer *animation = nullptr;
  QElapsedTimer elapsed;
  QList<QAction *> processing;

  void refreshSessions();
  void newSession();
  void selectSession(QUuid id);
  void animateProcessing(bool updateMenu);
};

using ReflectedChatWindowElements = maotl::reflectable<ChatWindowElements>;

// Session navigation can be hosted alongside other page-specific controls.
class SessionButton final : public QToolButton {
public:
  SessionButton(Window &window, QToolBar *bar, QTabWidget *tabs,
                SessionManager &catalog);
  void attach(Page *page);

private:
  friend struct ChatWindowElements;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  SessionManager &catalog;
  QTimer animation;
  ReflectedChatWindowElements reflected{};
};

class ChatWindow final : public Window {
public:
  explicit ChatWindow(GlobalContext &global);

private:
  std::unique_ptr<Page> makePage(PageType type) override;
  bool acceptsPage(const Page &page) const override;
  void pageAttached(Page *page) override { sessions->attach(page); }
  SessionManager &catalog;
  SessionButton *sessions;
};

} // namespace lyra::desktop

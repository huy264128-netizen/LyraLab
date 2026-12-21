#include "chatWindow.hpp"
#include "chatPage.hpp"
#include "context/globalContext.hpp"
#include <QAction>
#include <QMenu>
#include <QPainter>
#include <QShortcut>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <algorithm>

namespace lyra::desktop {
namespace {

QIcon processingIcon(qint64 elapsed, bool dark) {
  QPixmap frame(60, 60);
  frame.fill(Qt::transparent);
  QPainter p(&frame);
  p.setRenderHint(QPainter::Antialiasing);
  p.scale(3, 3);
  p.translate(10, 10);
  p.rotate((elapsed % 900) * 0.4);
  const QColor accent(dark ? "#a9b8ff" : "#485ed6");
  QColor tail = accent;
  tail.setAlpha(36);
  QConicalGradient gradient(0, 0, 0);
  gradient.setColorAt(0, accent);
  gradient.setColorAt(1, tail);
  p.setPen(QPen(gradient, 2.5, Qt::SolidLine, Qt::RoundCap));
  p.drawArc(QRectF(-7, -7, 14, 14), 5 * 16, 320 * 16);
  p.end();
  return QIcon(frame);
}

} // namespace

void ChatWindowElements::animateProcessing(bool updateMenu) {
  const auto icon = processingIcon(
      elapsed.elapsed(), sessions->palette().base().color().lightness() < 128);
  sessions->setIcon(icon);
  if (updateMenu)
    for (auto *action : processing)
      action->setIcon(icon);
}

void ChatWindowElements::refreshSessions() {
  processing.clear();
  const auto *active = qobject_cast<ChatPage *>(window->currentPage());
  if (!active) {
    animation->stop();
    return;
  }
  const auto &ids = sessions->catalog.sessionIds();
  const auto chat = pageIcon(PageType::Chat);
  const int width = std::clamp(window->width() - 180, 100, 220);
  auto actions = menu->actions();
  // Keep the new-session action and separator fixed above the open sessions.
  while (actions.size() > ids.size() + 2) {
    auto *action = actions.takeLast();
    menu->removeAction(action);
    action->deleteLater();
  }
  int index = 2;
  for (const auto id : ids) {
    const auto *entry = sessions->catalog.find(id);
    auto *action =
        index < actions.size() ? actions[index] : menu->addAction(QString{});
    ++index;
    action->setData(id);
    const bool current = active->sessionId() == id;
    const bool busy = sessions->catalog.status(id) == SessionStatus::Processing;
    auto font = menu->font();
    font.setBold(current);
    action->setFont(font);
    auto title =
        QFontMetrics(font).elidedText(entry->title, Qt::ElideRight, width);
    title.replace('&', "&&");
    if (current)
      title += QStringLiteral("  ✓");
    if (busy) {
      title += QObject::tr("\tProcessing");
      processing.append(action);
    } else {
      action->setIcon(chat);
    }
    action->setText(title);
    action->setToolTip(entry->title);
  }
  const auto count = processing.size();
  const auto label = count ? QObject::tr("Sessions · %1 processing").arg(count)
                           : QObject::tr("Sessions");
  sessions->setToolTip(label);
  sessions->setAccessibleName(label);
  if (!count || !sessions->isVisible()) {
    animation->stop();
    sessions->setIcon(chat);
    return;
  }
  if (!animation->isActive()) {
    elapsed.start();
    animation->start();
  }
  sessions->reflected.animateProcessing(true);
}

void ChatWindowElements::newSession() {
  sessions->reflected.selectSession(sessions->catalog.createSession());
}

void ChatWindowElements::selectSession(QUuid id) {
  if (auto *page = qobject_cast<ChatPage *>(window->currentPage()))
    page->bindSession(id);
}

ChatWindow::ChatWindow(GlobalContext &global) : catalog(global.sessions) {
  setWindowTitle(tr("LyraLab Chat"));
  resize(920, 680);
  auto *add = newPageAction();
  add->setText(tr("New tab"));
  add->setShortcut(QKeySequence::AddTab);
  add->setVisible(true);
  connect(add, &QAction::triggered, this,
          [this] { createPage(PageType::Chat); });
  connect(new QShortcut(QKeySequence::Close, this), &QShortcut::activated, this,
          [this] {
            if (auto *page = currentPage())
              closePage(page->pageId());
          });

  sessions = new SessionButton(*this, navigationBar(), tabWidget(), catalog);
  createPage(PageType::Chat);
}

SessionButton::SessionButton(Window &window, QToolBar *bar, QTabWidget *tabs,
                             SessionManager &manager)
    : QToolButton(bar), catalog(manager) {
  auto &ui = reflected.wrapped_object();
  ui.window = &window;
  ui.animation = &animation;
  animation.setInterval(33);
  connect(&animation, &QTimer::timeout, this,
          [this, &ui] { reflected.animateProcessing(ui.menu->isVisible()); });
  ui.sessions = this;
  ui.sessions->setObjectName("sessionMenuButton");
  ui.sessions->setText(tr("Sessions  ▾"));
  ui.sessions->setIconSize({18, 18});
  ui.sessions->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  ui.sessions->setPopupMode(QToolButton::InstantPopup);
  ui.sessions->setCursor(Qt::PointingHandCursor);
  ui.sessions->setStyleSheet(R"(
    QToolButton { background: palette(alternate-base); border-radius: 12px;
      padding: 7px 10px; font-weight: 600; }
    QToolButton:hover, QToolButton:focus, QToolButton:pressed { background: palette(midlight); }
  )");
  ui.menu = new QMenu(ui.sessions);
  ui.menu->setObjectName("sessionMenu");
  ui.menu->setStyleSheet(R"(
    QMenu { background: palette(base); color: palette(text); padding: 6px; min-width: 220px;
      border: 1px solid palette(mid); border-radius: 12px; }
    QMenu::item { padding: 10px 14px 10px 16px; border-radius: 7px; }
    QMenu::item:selected { background: palette(alternate-base); }
    QMenu::separator { height: 1px; margin: 5px 10px; background: palette(midlight); }
    QMenu::icon { left: 8px; }
  )");
  ui.menu->addAction(symbolIcon(Symbol::Add), tr("New chat"), QKeySequence::New,
                     this, [this] { reflected.newSession(); });
  ui.menu->addSeparator();
  ui.sessions->setMenu(ui.menu);
  auto *action = bar->addWidget(this);
  action->setVisible(false);
  const auto refresh = [this] { reflected.refreshSessions(); };
  connect(ui.menu, &QMenu::aboutToShow, this, refresh);
  connect(ui.menu, &QMenu::triggered, this, [this](QAction *action) {
    if (const auto id = action->data().toUuid(); !id.isNull())
      reflected.selectSession(id);
  });
  connect(tabs, &QTabWidget::currentChanged, this, [this, action, &window] {
    action->setVisible(qobject_cast<ChatPage *>(window.currentPage()) !=
                       nullptr);
    reflected.refreshSessions();
  });
  connect(&catalog.notifications(), &SessionEvents::catalogChanged, this,
          refresh);
}

void SessionButton::showEvent(QShowEvent *event) {
  QToolButton::showEvent(event);
  reflected.refreshSessions();
}

void SessionButton::hideEvent(QHideEvent *event) {
  animation.stop();
  QToolButton::hideEvent(event);
}

void SessionButton::attach(Page *page) {
  // Window::take disconnects the old window when transferring a tab.
  if (auto *chat = qobject_cast<ChatPage *>(page))
    connect(chat, &ChatPage::bindingChanged, reflected.wrapped_object().window,
            [this] { reflected.refreshSessions(); });
}

std::unique_ptr<Page> ChatWindow::makePage(PageType type) {
  if (type == PageType::Chat)
    return std::make_unique<ChatPage>(catalog);
  return {};
}

bool ChatWindow::acceptsPage(const Page &page) const {
  auto *chat = qobject_cast<const ChatPage *>(&page);
  return chat && chat->usesCatalog(catalog);
}

} // namespace lyra::desktop

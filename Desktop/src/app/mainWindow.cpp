#include "app/mainWindow.hpp"

#include "app/chatGPTAccount.hpp"
#include "app/settingsPage.hpp"
#include "app/startPage.hpp"
#include "chat/chatPage.hpp"
#include "chat/chatWindow.hpp"
#include "context/globalContext.hpp"
#include "office/officeWindow.hpp"
#ifdef LYRALAB_HAS_BROWSER
#include "browser/browserWindow.hpp"
#include "browser/page.hpp"
#endif
#include <QAction>
#include <QGuiApplication>
#include <QMenu>
#include <QScreen>
#include <QShortcut>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>

namespace lyra::desktop {

void MainWindowElements::onNewTab() { window->createPage(PageType::Start); }

void MainWindowElements::onSettings() {
  for (auto id : window->pageIds()) {
    if (window->findPage(id)->pageType() == PageType::Settings) {
      window->activatePage(id);
      return;
    }
  }
  window->createPage(PageType::Settings);
}

void MainWindowElements::onSignIn(PageId settings) {
#ifdef LYRALAB_HAS_BROWSER
  auto &account = ChatGPTAccount::instance();
  if (account.busy() || account.available())
    return;
  auto page = window->makePage(PageType::Web);
  if (!page)
    return;
  page->markAuthorization();
  const auto url = account.beginLogin(page.get());
  if (url.isEmpty())
    return;
  auto *tab = page.get();
  // The tab may be moved between windows while the user signs in.
  QObject::connect(
      &account, &ChatGPTAccount::loginFinished, tab,
      [tab, settings] {
        auto *owner = qobject_cast<Window *>(tab->window());
        if (!owner || !owner->findPage(tab->pageId()))
          return;
        if (owner->currentPage() == tab)
          owner->activatePage(settings);
        owner->closePage(tab->pageId());
      },
      Qt::SingleShotConnection);
  if (window->addPage(std::move(page)))
    browser->submit(url.toString(QUrl::FullyEncoded));
#endif
}

void MainWindowElements::onCloseTab() {
  window->requestCloseTab(window->tabWidget()->currentIndex());
}

void MainWindowElements::onFocusAddress() {
#ifdef LYRALAB_HAS_BROWSER
  window->showPagePicker(false);
  if (auto *start = qobject_cast<StartPage *>(window->currentPage()))
    start->focusAddress();
  else
    browser->focusAddress();
#endif
}

void MainWindowElements::onPageChanged() {
  auto *page = window->currentPage();
  if (!page || window->isClosed())
    return;
  window->navigationBar()->setVisible(page->pageType() == PageType::Chat ||
                                      page->pageType() == PageType::Web);
  if (auto *settings = qobject_cast<SettingsPage *>(page))
    settings->selectLayout(window->windowLayout());
  if (page->pageType() != PageType::Web)
    window->setWindowTitle(page->pageTitle() + QStringLiteral(" — LyraLab"));
}

void MainWindowElements::onOpenPage(StartPage *start, PageType type,
                                    QString address) {
  if (start && window->currentPage() != start)
    return;
  auto *tabs = window->tabWidget();
  const auto index = start ? tabs->indexOf(start) : -1;
  const auto original = start ? start->pageId() : 0;
  const auto id = window->createPage(type);
  if (!id)
    return;
  if (start) {
    // Only a choice made inside a start page replaces its original tab.
    tabs->tabBar()->moveTab(tabs->indexOf(window->findPage(id)), index);
    window->closePage(original);
  }
#ifdef LYRALAB_HAS_BROWSER
  if (type == PageType::Web) {
    if (address.isEmpty())
      browser->focusAddress();
    else
      browser->submit(address);
  }
#endif
}

MainWindow::MainWindow(GlobalContext &context, std::optional<PageType> initial,
                       WindowLayout layout)
    : Window(layout), global(context) {
  auto &ui = reflected.wrapped_object();
  ui.window = this;
  ui.sessions =
      new SessionButton(*this, navigationBar(), tabWidget(), global.sessions);
#ifdef LYRALAB_HAS_BROWSER
  ui.browser = new browser::BrowserNavigation(*this, navigationBar(),
                                              tabWidget(), uriField());
  ui.browser->setParent(this);
  connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_L), this),
          &QShortcut::activated, this, [this] { reflected.onFocusAddress(); });
#endif
  auto *settings =
      new QAction(pageIcon(PageType::Settings), tr("Settings"), this);
  settings->setObjectName("openSettings");
  settings->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
  connect(settings, &QAction::triggered, this,
          [this] { reflected.onSettings(); });
  addMenuAction(settings);
  auto *types = new QMenu(this);
  // Keep icon and text order independent of which edge anchors the popup.
  types->setLayoutDirection(layoutDirection());
  types->setStyleSheet(R"(
    QMenu { background: palette(base); color: palette(text); padding: 5px;
            border: 1px solid palette(mid); border-radius: 10px; }
    QMenu::item { padding: 14px 20px 14px 20px; border-radius: 6px; }
    QMenu::icon { left: 10px; }
    QMenu::item:selected { background: palette(midlight); }
  )");
  for (const auto &choice : StartPage::choices()) {
    auto *action = types->addAction(pageIcon(choice.type), choice.label);
    action->setData(static_cast<int>(choice.type));
    connect(action, &QAction::triggered, this, [this, type = choice.type] {
      reflected.onOpenPage(nullptr, type, QString{});
    });
  }
  setNewPageMenu(types);
  auto *add = newPageAction();
  add->setText(tr("New tab"));
  add->setVisible(true);
  add->setShortcut(QKeySequence::AddTab);
  connect(add, &QAction::triggered, this, [this] { reflected.onNewTab(); });
  connect(new QShortcut(QKeySequence::Close, this), &QShortcut::activated, this,
          [this] { reflected.onCloseTab(); });
  connect(this, &Window::windowLayoutChanged, this,
          [this] { reflected.onPageChanged(); });
  connect(tabWidget(), &QTabWidget::currentChanged, this,
          [this] { reflected.onPageChanged(); });

  resize(1120, 760);
  if (initial)
    createPage(*initial);
}

bool MainWindow::canTransferTo(const Window *target) const {
  auto &windows = global.windows;
  return windows.findWindow(windowId()) == this &&
         (!target || windows.findWindow(target->windowId()) == target);
}

void MainWindow::transferPage(PageId id, Window *target, int index,
                              QPoint position) {
  reflected.onTransferTab(id, target, index, position);
}

void MainWindowElements::onTransferTab(PageId id, Window *target, int index,
                                       QPoint position) {
  auto &windows = window->global.windows;
  if (!window->canTransferTo(target) || windows.windowOf(id) != window)
    return;
  const bool detach = !target;
  if (detach) {
    if (window->tabWidget()->count() < 2)
      return;
    auto next = std::make_unique<MainWindow>(window->global, std::nullopt,
                                             window->windowLayout());
    auto *screen = QGuiApplication::screenAt(position);
    const auto bounds =
        (screen ? screen : window->screen())->availableGeometry();
    const auto size = window->normalGeometry().size().boundedTo(bounds.size());
    next->resize(size);
    if (!QGuiApplication::platformName().startsWith("wayland")) {
      next->move(qBound(bounds.left(), position.x() - 80,
                        bounds.right() + 1 - size.width()),
                 qBound(bounds.top(), position.y() - 22,
                        bounds.bottom() + 1 - size.height()));
    }
    target = windows.findWindow(windows.addWindow(std::move(next)));
    if (!target)
      return;
  }
  const auto owner = target->windowId();
  if (windows.movePageAt(id, owner, index))
    windows.activateWindow(owner);
  else if (detach)
    windows.closeWindow(owner);
}

std::unique_ptr<Page> MainWindow::makePage(PageType type) {
  switch (type) {
  case PageType::Settings:
    return std::make_unique<SettingsPage>();
  case PageType::Start:
    return std::make_unique<StartPage>();
  case PageType::Chat:
    return std::make_unique<ChatPage>(global.sessions);
#ifdef LYRALAB_HAS_BROWSER
  case PageType::Web:
    return std::unique_ptr<Page>(browser::Page::create(tabWidget()));
#endif
  default:
    return makeOfficePage(type);
  }
}

bool MainWindow::acceptsPage(const Page &page) const {
  if (const auto *chat = qobject_cast<const ChatPage *>(&page))
    return chat->usesCatalog(global.sessions);
#ifdef LYRALAB_HAS_BROWSER
  if (qobject_cast<const browser::Page *>(&page))
    return true;
#endif
  return qobject_cast<const SettingsPage *>(&page) ||
         qobject_cast<const StartPage *>(&page) ||
         OfficeWindow::supports(page.pageType());
}

void MainWindow::pageAttached(Page *page) {
  auto &ui = reflected.wrapped_object();
  if (auto *settings = qobject_cast<SettingsPage *>(page)) {
    connect(settings, &SettingsPage::signInRequested, this,
            [this, settings] { reflected.onSignIn(settings->pageId()); });
    connect(settings, &SettingsPage::layoutRequested, this,
            &Window::setWindowLayout);
  } else if (auto *start = qobject_cast<StartPage *>(page)) {
    connect(start, &StartPage::openRequested, this,
            [this, start](PageType type, const QString &address) {
              reflected.onOpenPage(start, type, address);
            });
  } else if (page->pageType() == PageType::Chat) {
    ui.sessions->attach(page);
  }
#ifdef LYRALAB_HAS_BROWSER
  else if (auto *web = qobject_cast<browser::Page *>(page)) {
    ui.browser->attach(web);
    return;
  }
#endif
  connect(page, &QWidget::windowTitleChanged, this, [this, page] {
    if (currentPage() == page)
      reflected.onPageChanged();
  });
}

void MainWindow::requestCloseTab(int index) {
#ifdef LYRALAB_HAS_BROWSER
  if (qobject_cast<browser::Page *>(tabWidget()->widget(index))) {
    reflected.wrapped_object().browser->closeTab(index);
    return;
  }
#endif
  Window::requestCloseTab(index);
}

void MainWindow::submitUri(const QString &text) {
#ifdef LYRALAB_HAS_BROWSER
  if (qobject_cast<browser::Page *>(currentPage())) {
    reflected.wrapped_object().browser->submit(text);
    return;
  }
#endif
  Window::submitUri(text);
}

} // namespace lyra::desktop

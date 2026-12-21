#include "browserWindow.hpp"
#include "address.hpp"
#include "page.hpp"

#include <QAction>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QShortcut>
#include <QStatusBar>

#include <QTabWidget>
#include <QToolBar>

namespace lyra::desktop::browser {
namespace {
Page *current(QTabWidget *tabs) {
  return qobject_cast<Page *>(tabs->currentWidget());
}
} // namespace

#ifndef LYRALAB_USE_WEBVIEW
CdpTools BrowserElements::currentCdp() const {
  auto *page = current(tabs);
  return CdpTools(page ? &page->cdpChannel() : nullptr);
}
#endif

void BrowserElements::newTab(QUrl url) {
  if (!window->createPage(PageType::Web))
    return;
  if (url.isEmpty())
    navigation->reflected.focusAddress();
  else
    navigation->reflected.navigate(url);
}

void BrowserElements::closeTab(int index) {
  if (auto *page = qobject_cast<Page *>(tabs->widget(index))) {
    if (page->pinned)
      window->statusBar()->showMessage(
          QObject::tr("Unpin this tab to close it"), 3000);
    else
      window->closePage(page->pageId());
  }
}

void BrowserElements::navigate(QUrl url) {
  auto *page = current(tabs);
  if (!page)
    return;
  if (!page->requestPageUri(url)) {
    window->statusBar()->showMessage(
        QObject::tr("Enter an HTTP or HTTPS address"), 4000);
    return;
  }
  address->setText(page->displayUri().toDisplayString());
  page->setFocus();
}

void BrowserElements::goBack() {
  if (auto *page = current(tabs))
    page->back();
}

void BrowserElements::goForward() {
  if (auto *page = current(tabs))
    page->forward();
}

void BrowserElements::reloadOrStop() {
  if (auto *page = current(tabs)) {
    if (page->loading)
      page->stop();
    else
      page->reload();
  }
}

void BrowserElements::focusAddress() {
  if (!current(tabs))
    return;
  window->showPagePicker(false);
  address->setFocus();
  address->selectAll();
}

void BrowserElements::syncPage(Page *page) {
  if (page != current(tabs))
    return;
  if (active != page) {
    if (finder)
      finder->close();
    if (fullscreen)
      navigation->reflected.onFullscreen(fullscreen.data(), false);
    active = page;
  }
  for (auto *action : shortcuts)
    action->setEnabled(page || action->objectName() == "reopen");
  for (auto *action : {back, forward, refresh, options})
    action->setVisible(page != nullptr);
  if (!page)
    return;

  options->setText(page->automationPaused() ? QObject::tr("Page tools paused")
                                            : QObject::tr("Browser menu"));
  window->setWindowTitle(
      (page->privateMode ? QObject::tr("[Private] ") : QString{}) +
      (page->pinned ? QObject::tr("[Pinned] ") : QString{}) +
      (page->muted     ? QObject::tr("[Muted] ")
       : page->audible ? QObject::tr("[Playing] ")
                       : QString{}) +
      page->pageTitle() + QStringLiteral(" — LyraLab Browser"));
  back->setEnabled(page->canGoBack);
  forward->setEnabled(page->canGoForward);
  refresh->setEnabled(!page->pageUri().isEmpty());
  refresh->setIcon(symbolIcon(page->loading ? Symbol::Stop : Symbol::Reload));
  refresh->setText(page->loading ? QObject::tr("Stop") : QObject::tr("Reload"));
}

BrowserNavigation::BrowserNavigation(Window &window, QToolBar *bar,
                                     QTabWidget *tabs, QLineEdit *address) {
  auto &ui = reflected.wrapped_object();
  ui.window = &window;
  ui.navigation = this;
  ui.tabs = tabs;
  bar->setIconSize(QSize(20, 20));
  ui.back = bar->addAction(symbolIcon(Symbol::Back), tr("Back"));
  ui.forward = bar->addAction(symbolIcon(Symbol::Forward), tr("Forward"));
  ui.refresh = bar->addAction(symbolIcon(Symbol::Reload), tr("Reload"));
  ui.back->setShortcuts(QKeySequence::Back);
  ui.forward->setShortcuts(QKeySequence::Forward);
  ui.refresh->setShortcuts(QKeySequence::Refresh);
  ui.address = address;
  ui.address->setPlaceholderText(tr("Address or ? search"));
  setupMenu(bar);
  connect(ui.back, &QAction::triggered, this, [this] { reflected.goBack(); });
  connect(ui.forward, &QAction::triggered, this,
          [this] { reflected.goForward(); });
  connect(ui.refresh, &QAction::triggered, this,
          [this] { reflected.reloadOrStop(); });
  connect(ui.tabs, &QTabWidget::currentChanged, this,
          [this, &ui](int) { reflected.syncPage(current(ui.tabs)); });
  reflected.syncPage(current(tabs));
}

BrowserWindow::BrowserWindow(const QList<QUrl> &urls)
    : navigation(*this, navigationBar(), tabWidget(), uriField()) {
  resize(1180, 800);
  auto *add = newPageAction();
  add->setVisible(true);
  add->setToolTip(tr("New tab"));
  add->setShortcut(QKeySequence::AddTab);
  connect(add, &QAction::triggered, this, [this] { navigation.open({}); });
  connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_L), this),
          &QShortcut::activated, this, [this] { navigation.focusAddress(); });
  connect(new QShortcut(QKeySequence::Close, this), &QShortcut::activated, this,
          [this] { requestCloseTab(tabWidget()->currentIndex()); });
  if (urls.isEmpty())
    navigation.open({});
  for (const auto &url : urls)
    navigation.open(url);
}

void BrowserNavigation::submit(const QString &text) {
  reflected.navigate(userAddress(text));
}

std::unique_ptr<desktop::Page> BrowserWindow::makePage(PageType type) {
  if (type != PageType::Web)
    return {};
  return std::unique_ptr<desktop::Page>(Page::create(tabWidget()));
}

bool BrowserWindow::acceptsPage(const desktop::Page &page) const {
  return qobject_cast<const Page *>(&page) != nullptr;
}

void BrowserWindow::pageAttached(desktop::Page *base) {
  navigation.attach(static_cast<Page *>(base));
}

void BrowserNavigation::attach(Page *page) {
  auto *window = reflected.wrapped_object().window;
  connect(page, &Page::changed, window, [this, page] {
    reflected.onVisited(page);
    reflected.syncPage(page);
  });
  // Window::take disconnects the window before onClosing. Rebind the
  // observer on transfers so reopen belongs only to the last owner.
  disconnect(page->closeObserver);
  page->closeObserver = connect(page, &Page::closingTab, this,
                                [this, page] { reflected.onClosed(page); });
  connect(page, &Page::fullscreenRequested, window, [this, page](bool enabled) {
    reflected.onFullscreen(page, enabled);
  });
  connect(page, &Page::findResult, window, [this, page](const QString &count) {
    auto &ui = reflected.wrapped_object();
    if (ui.finder && ui.active == page)
      ui.matches->setText(count);
  });
  connect(page, &Page::childRequested, window,
          [window, page](bool background, Page *&child) {
            auto next = std::unique_ptr<Page>(page->relatedTab());
            if (!next)
              return;
            if (page->isAuthorization())
              next->markAuthorization();
            QPointer previous(window->currentPage());
            auto id = window->addPage(std::move(next));
            if (background && previous)
              window->activatePage(previous->pageId());
            child = qobject_cast<Page *>(window->findPage(id));
          });
  connect(page, &Page::closeRequested, window,
          [window, page] { window->closePage(page->pageId()); });
  connect(page, &Page::newTabRequested, window, [this](const QUrl &url) {
    if (isWebAddress(url))
      reflected.newTab(url);
  });
}

} // namespace lyra::desktop::browser

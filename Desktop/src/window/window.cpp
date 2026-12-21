#include "window.hpp"
#include "pageButton.hpp"
#include <QCloseEvent>
#include <QLabel>
#include <QLineEdit>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>

namespace lyra::desktop {
namespace {
WindowId nextWindowId = 1;

QString tabTitle(const Page &page) {
  return page.pageTitle().replace('&', "&&");
}

QIcon tabIcon(const Page &page) {
  // A widget without its own icon inherits the window/application icon.
  if (page.testAttribute(Qt::WA_SetWindowIcon) && !page.windowIcon().isNull())
    return page.windowIcon();
  return pageIcon(page.pageType());
}
} // namespace

Window::Window(WindowLayout initialLayout) : id(nextWindowId++) {
  auto &ui = reflected.wrapped_object();
  ui.window = this;
  ui.mode = initialLayout;
  ui.tabs = new QTabWidget(this);
  ui.tabs->setDocumentMode(true);
  ui.tabs->setTabsClosable(true);
  ui.tabs->setMovable(true);
  ui.tabs->setElideMode(Qt::ElideRight);
  setupLayout();
  connect(ui.tabs->tabBar(), &QTabBar::tabMoved, this, [this] {
    reflected.wrapped_object().columns = 0;
    refreshPages();
  });
  connect(ui.address, &QLineEdit::returnPressed, this,
          [this] { reflected.onUriSubmitted(); });
  connect(ui.tabs, &QTabWidget::currentChanged, this,
          [this] { reflected.onCurrentChanged(); });
  connect(ui.tabs, &QTabWidget::tabCloseRequested, this,
          [this](int index) { reflected.onCloseRequested(index); });
}

Window::~Window() {
  // QWidget deletes its children after our reflected state has gone away.
  const auto &ui = reflected.wrapped_object();
  disconnect(ui.tabs, nullptr, this, nullptr);
  for (auto *page : ui.pages)
    disconnect(page, nullptr, this, nullptr);
}

QTabWidget *Window::tabWidget() const {
  return reflected.wrapped_object().tabs;
}

QToolBar *Window::navigationBar() const {
  return reflected.wrapped_object().navigation;
}

QLineEdit *Window::uriField() const {
  return reflected.wrapped_object().address;
}

void WindowElements::onCurrentChanged() {
  if (reordering)
    return; // A new index for the same page must not reset the address draft.
  auto *page = window->currentPage();
  const auto mode = page ? page->pageUriMode() : PageUriMode::Hidden;
  const bool visible = mode != PageUriMode::Hidden;
  address->setReadOnly(mode != PageUriMode::Editable);
  address->setClearButtonEnabled(mode == PageUriMode::Editable);
  address->setText(visible ? page->displayUri().toDisplayString() : QString{});
  address->setVisible(visible);
  caption->setVisible(!visible && page);
  const bool showIcon = page && mode != PageUriMode::Editable;
  if (showIcon)
    addressIcon->setPixmap(tabs->tabIcon(tabs->currentIndex()).pixmap(18, 18));
  addressIcon->setVisible(showIcon);
  navigation->setVisible(page && !navigation->actions().empty());
  if (!closing)
    window->refreshPages();
}

void WindowElements::onUriSubmitted() {
  auto *page = window->currentPage();
  if (page && page->pageUriMode() == PageUriMode::Editable)
    window->submitUri(address->text());
}

void Window::submitUri(const QString &text) {
  currentPage()->requestPageUri(QUrl(text.trimmed()));
  reflected.onCurrentChanged();
}

void WindowElements::syncPage(Page *page) {
  const int index = tabs->indexOf(page);
  if (index < 0)
    return;
  tabs->setTabText(index, tabTitle(*page));
  tabs->setTabToolTip(index, page->pageTitle());
  window->refreshTitle(page, index);
  if (page != window->currentPage() ||
      page->pageUriMode() == PageUriMode::Hidden ||
      (address->isModified() && address->hasFocus()))
    return;
  const auto text = page->displayUri().toDisplayString();
  if (address->text() != text)
    address->setText(text);
}

void WindowElements::syncPageIcon(Page *page) {
  const int index = tabs->indexOf(page);
  if (index < 0)
    return;
  const auto icon = tabIcon(*page);
  tabs->setTabIcon(index, icon);
  horizontal->setTabIcon(index, icon);
  if (auto *tile = tiles.value(page->pageId()))
    tile->setIcon(icon);
  if (page == window->currentPage() && !addressIcon->isHidden())
    addressIcon->setPixmap(icon.pixmap(18, 18));
}

Page *Window::findPage(PageId id) const {
  return reflected.wrapped_object().pages.value(id);
}

Page *Window::currentPage() const {
  return qobject_cast<Page *>(tabWidget()->currentWidget());
}

std::vector<PageId> Window::pageIds() const {
  std::vector<PageId> ids;
  auto *tabs = tabWidget();
  for (int i = 0; i < tabs->count(); ++i)
    if (auto *page = qobject_cast<Page *>(tabs->widget(i)))
      ids.push_back(page->pageId());
  return ids;
}

PageId WindowElements::createPage(PageType type) {
  if (closing)
    return 0;
  auto page = window->makePage(type);
  if (!page || page->pageType() != type)
    return 0;
  return window->addPage(std::move(page));
}

PageId WindowElements::addPage(std::unique_ptr<Page> page) {
  if (closing || !page || !window->acceptsPage(*page))
    return 0;
  const auto id = page->pageId();
  window->attach(page.release());
  return id;
}

void Window::selectPage(Page *page) {
  // When picking, the outgoing page was captured before the tabs were hidden.
  // Select its replacement before revealing the stack to avoid a second grab.
  if (page != currentPage()) {
    reflected.captureCurrentPage();
    tabWidget()->setCurrentWidget(page);
  }
  showPagePicker(false);
}

void Window::attach(Page *page, int index) {
  auto &ui = reflected.wrapped_object();
  const auto pageId = page->pageId();
  ui.pages.insert(pageId, page);
  connect(page, &QObject::destroyed, this,
          [this, pageId] { reflected.onPageDestroyed(pageId); });
  const auto sync = [this, page] { reflected.syncPage(page); };
  connect(page, &QWidget::windowTitleChanged, this, sync);
  connect(page, &QWidget::windowIconChanged, this,
          [this, page] { reflected.syncPageIcon(page); });
  connect(page, &Page::pageUriChanged, this, sync);
  pageAttached(page);
  ui.tabs->insertTab(index, page, tabIcon(*page), tabTitle(*page));
  if (ui.pages.contains(pageId)) {
    ui.tabs->setTabToolTip(ui.tabs->indexOf(page), page->pageTitle());
    if (ui.pages.size() == 1)
      arrange();
    else
      refreshPages();
    emit pageAdded(pageId);
  }
  if (ui.pages.contains(pageId))
    selectPage(page);
}

void WindowElements::onPageDestroyed(PageId id) {
  if (pages.remove(id)) {
    if (pages.isEmpty())
      picking = false;
    // destroyed() can precede removal from QTabWidget. A background tab
    // after the current index disappears without emitting currentChanged().
    QTimer::singleShot(0, window, [view = window] {
      if (!view->isClosed())
        view->arrange();
    });
    emit window->pageRemoved(id);
  }
}

Page *Window::take(PageId id) {
  auto &ui = reflected.wrapped_object();
  auto *page = ui.pages.take(id);
  if (page) {
    disconnect(page, nullptr, this, nullptr);
    ui.tabs->removeTab(ui.tabs->indexOf(page));
    if (!ui.closing)
      refreshPages();
  }
  return page;
}

bool Window::moveTo(PageId id, Window &target, int index) {
  auto *page = findPage(id);
  if (!page || reflected.wrapped_object().closing ||
      target.reflected.wrapped_object().closing || !target.acceptsPage(*page))
    return false;
  if (&target == this)
    return activatePage(id);
  // Transfer the actual widget. The target's pageAdded updates the owner
  // index without issuing a removal or revoking the agent.
  if (currentPage() == page)
    reflected.captureCurrentPage();
  target.attach(take(id), index);
  if (reflected.wrapped_object().pages.isEmpty())
    close();
  return true;
}

bool WindowElements::activatePage(PageId id) {
  auto *page = pages.value(id);
  if (closing || !page)
    return false;
  window->selectPage(page);
  return true;
}

void WindowElements::onCloseRequested(int index) {
  window->requestCloseTab(index);
}

void Window::requestCloseTab(int index) {
  if (auto *page = qobject_cast<Page *>(tabWidget()->widget(index)))
    closePage(page->pageId());
}

bool WindowElements::closePage(PageId id) {
  if (!closing) {
    auto *candidate = window->findPage(id);
    if (!candidate || !candidate->canClose())
      return false;
  }
  auto *page = window->take(id);
  if (!page)
    return false;
  emit window->pageRemoved(id);
  page->deleteLater();
  page->onClosing();
  if (!closing && pages.isEmpty())
    window->close();
  return true;
}

void Window::closeEvent(QCloseEvent *event) {
  QMainWindow::closeEvent(event);
  auto &ui = reflected.wrapped_object();
  if (!event->isAccepted() || ui.closing)
    return;
  for (const auto pageId : ui.pages.keys()) {
    auto *page = findPage(pageId);
    if (page && !page->canClose()) {
      event->ignore();
      return;
    }
  }
  ui.closing = true;
  for (const auto pageId : ui.pages.keys())
    closePage(pageId);
  emit closed();
}

} // namespace lyra::desktop

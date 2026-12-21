#include "app/mainWindow.hpp"
#include "context/globalContext.hpp"
#include "windowSettings.hpp"

#include "app/chatGPTAccount.hpp"
#include "app/settingsPage.hpp"
#include "app/startPage.hpp"
#include "chat/chatPage.hpp"
#include "office/wordPage.hpp"
#include "window/preferences.hpp"
#include <QApplication>
#ifdef LYRALAB_HAS_BROWSER
#include "browser/browserWindow.hpp"
#include "browser/page.hpp"
#endif
#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QToolBar>
#include <QToolButton>
#include <QUrlQuery>

using namespace lyra::desktop;

namespace {
#ifdef LYRALAB_HAS_BROWSER
QUrl requested;
void interceptNavigation(browser::BrowserElements &, QUrl url) {
  requested = url;
}
#endif

class TestPage final : public TypedPage<PageType::Chat> {
public:
  explicit TestPage(PageUriMode mode) : TypedPage(nullptr, mode) {
    updatePageUri(QUrl("lyra://chat/1"));
  }
  using Page::updatePageUri;
};

bool verifyPageMenu(Window &window, const QString &name) {
  QApplication::processEvents();
  auto *plus = window.findChild<QToolButton *>(name);
  auto *arrow = window.findChild<QToolButton *>(name + "Type");
  if (!plus || !plus->isVisible() || !arrow || !arrow->isVisible() ||
      arrow->popupMode() != QToolButton::InstantPopup || !arrow->menu() ||
      arrow->mapTo(&window, QPoint()).x() <=
          plus->mapTo(&window, plus->rect().topRight()).x())
    return false;
  const auto actions = arrow->menu()->actions();
  const auto choices = StartPage::choices();
  if (actions.size() != choices.size() || actions.isEmpty())
    return false;
  for (int i = 0; i < actions.size(); ++i)
    if (actions[i]->text() != choices[i].label ||
        actions[i]->data().toInt() != static_cast<int>(choices[i].type))
      return false;
  auto expected = window.pageIds();
  actions.last()->trigger();
  auto *page = window.currentPage();
  if (!page || page->pageType() != choices.last().type ||
      window.isPagePickerVisible())
    return false;
  expected.push_back(page->pageId());
  return window.pageIds() == expected && window.closePage(page->pageId());
}

int verifySettings(Window &window, QPlainTextEdit *input) {
  auto *chat = window.currentPage();
  const auto original = window.pageIds();
  auto *menu = window.findChild<QToolButton *>("layoutMenu")->menu();
  auto *action = window.findChild<QAction *>("openSettings");
  if (!action || !menu->actions().contains(action))
    return 41;
  action->trigger();
  QApplication::processEvents();
  auto *settings = qobject_cast<SettingsPage *>(window.currentPage());
  if (!settings || settings->pageUriMode() != PageUriMode::Hidden ||
      window.pageIds().size() != original.size() + 1)
    return 42;
  auto *layouts = settings->findChild<QButtonGroup *>();
  auto *startup = settings->findChild<QComboBox *>("startupPage");
  auto *shortcut = settings->findChild<QComboBox *>("sendShortcut");
  auto *previews = settings->findChild<QCheckBox *>("tabPreviews");
  if (!layouts || !startup || !shortcut || !previews ||
      layouts->checkedId() != static_cast<int>(window.windowLayout()) ||
      startup->currentIndex() || shortcut->currentIndex() ||
      !previews->isChecked())
    return 43;

  window.resize(320, 640);
  QApplication::processEvents();
  auto *scroll = settings->findChild<QScrollArea *>();
  if (!scroll || scroll->horizontalScrollBar()->maximum() != 0)
    return 44;
  auto *sections = settings->findChild<QTabBar *>("settingsSections");
  auto *gemini = settings->findChild<QPushButton *>("gemini");
  auto *editor = settings->findChild<QWidget *>("geminiEditor");
  if (!sections || !gemini || !editor || gemini->isVisible())
    return 51;
  sections->setCurrentIndex(1);
  QApplication::processEvents();
  auto *login = settings->findChild<QPushButton *>("chatGPTLogin");
  auto *logout = settings->findChild<QPushButton *>("chatGPTLogout");
  if (!login || !login->isVisible() || !logout || logout->isVisible() ||
      scroll->horizontalScrollBar()->maximum() != 0)
    return 53;
#ifdef LYRALAB_HAS_BROWSER
  // Intercept before the engine makes an external request. The authorization
  // listener, normal Web tab, and window lifecycle are real.
  using Navigate = void(browser::BrowserElements &, QUrl);
  const auto &hooks = browser::ReflectedBrowserElements::reflection_info;
  if (!hooks.replace_method<Navigate>("navigate", interceptNavigation))
    return 54;
  auto open = [&] {
    requested.clear();
    login->click();
    auto *tab = qobject_cast<browser::Page *>(window.currentPage());
    return tab && tab->isAuthorization() && !login->isEnabled() &&
           requested.host() == "auth.openai.com" &&
           requested.path() == "/api/accounts/authorize";
  };
  if (!open() || !window.closePage(window.currentPage()->pageId()) ||
      !QTest::qWaitFor([&] { return login->isEnabled(); }, 1500))
    return 55;
  window.activatePage(settings->pageId());
  if (!open() || !hooks.restore_method<Navigate>("navigate"))
    return 56;
  const auto loginId = window.currentPage()->pageId();
  const QUrlQuery query(requested);
  const QUrl redirect(query.queryItemValue("redirect_uri", QUrl::FullyDecoded));
  QTcpSocket socket;
  socket.connectToHost(redirect.host(), redirect.port());
  if (!socket.waitForConnected(1000))
    return 57;
  socket.write("GET /auth/callback?error=access_denied&state=" +
               query.queryItemValue("state").toUtf8() +
               " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  if (!QTest::qWaitFor([&] { return login->isEnabled(); }, 1500) ||
      window.findPage(loginId) || window.currentPage() != settings ||
      settings->findChild<QLabel *>("chatGPTStatus")->text().isEmpty() ||
      ChatGPTAccount::instance().signedIn())
    return 58;
#else
  if (login->isEnabled())
    return 59;
#endif
  gemini->click();
  QApplication::processEvents();
  if (!editor->isVisible() || startup->isVisible() ||
      scroll->horizontalScrollBar()->maximum() != 0)
    return 52;
  sections->setCurrentIndex(0);
  layouts->button(static_cast<int>(WindowLayout::Horizontal))->click();
  if (window.windowLayout() != WindowLayout::Horizontal ||
      preferredWindowLayout() != WindowLayout::Horizontal)
    return 45;
  window.setWindowLayout(WindowLayout::LargeMobile);
  if (layouts->checkedId() != static_cast<int>(WindowLayout::LargeMobile))
    return 46;

  QTest::keyClick(startup, Qt::Key_Down);
  QTest::keyClick(shortcut, Qt::Key_Down);
  previews->click();
  if (preferences().startupPage() != PageType::Chat ||
      !preferences().ctrlEnterToSend() || preferences().tabPreviews())
    return 47;
  window.activatePage(chat->pageId());
  QTest::keyClick(&window, Qt::Key_Comma, Qt::ControlModifier);
  if (window.currentPage() != settings ||
      !window.closePage(settings->pageId()) || window.pageIds() != original ||
      input->toPlainText() != "keep this draft")
    return 48;
  window.activatePage(chat->pageId());
  input->moveCursor(QTextCursor::End);
  QTest::keyClick(input, Qt::Key_Return);
  if (input->toPlainText() != "keep this draft\n")
    return 49;
  QTest::keyClick(input, Qt::Key_Return, Qt::ControlModifier);
  return input->toPlainText().isEmpty() ? 0 : 50;
}

bool verifyUriModes(Window &window, Page &hidden) {
  auto *address = window.findChild<QLineEdit *>();
  auto *caption = window.findChild<QLabel *>("pageCaption");
  auto *icon = window.findChild<QLabel *>("addressIcon");
  auto *tabs = window.findChild<QTabWidget *>();
  const QUrl target("lyra://chat/2");
  if (!address || !tabs || address->isVisible() || !caption || !icon ||
      !icon->isVisible() || icon->pixmap().isNull() || !caption->isVisible() ||
      caption->text() != hidden.pageTitle() ||
      hidden.pageUriMode() != PageUriMode::Hidden ||
      hidden.pageTitle().contains("chat") || hidden.requestPageUri(target))
    return false;

  const auto editable =
      window.addPage(std::make_unique<TestPage>(PageUriMode::Editable));
  if (!editable || !address->isVisible() || address->isReadOnly() ||
      caption->isVisible() || icon->isVisible() ||
      address->minimumHeight() != caption->minimumHeight() ||
      address->text() != "lyra://chat/1")
    return false;
  address->setText(target.toString());
  emit address->returnPressed();
  auto *page = window.currentPage();
  if (page->pageId() != editable || page->pageType() != PageType::Chat ||
      page->pageUri() != target || page->requestPageUri(QUrl{}))
    return false;

  auto readOnly = std::make_unique<TestPage>(PageUriMode::ReadOnly);
  auto *view = readOnly.get();
  if (!window.addPage(std::move(readOnly)) || !address->isVisible() ||
      !address->isReadOnly() || address->isClearButtonEnabled() ||
      caption->isVisible() || !icon->isVisible() ||
      view->requestPageUri(target) || view->pageUri() != QUrl("lyra://chat/1"))
    return false;
  view->updatePageUri(target);
  page->setWindowTitle("A & B");
  if (address->text() != target.toString() ||
      tabs->tabText(tabs->indexOf(page)) != "A && B")
    return false;
  if (!window.activatePage(hidden.pageId()) || address->isVisible() ||
      !address->text().isEmpty() || !caption->isVisible())
    return false;
  view->updatePageUri(QUrl("lyra://chat/3"));
  return address->text().isEmpty() && window.activatePage(editable) &&
         !address->isReadOnly() && !icon->isVisible() &&
         address->isClearButtonEnabled() &&
         address->text() == target.toString();
}

bool verifyTabTransfer(lyra::GlobalContext &global, Window &window,
                       Page *page) {
  auto &windows = global.windows;
  const auto id = page->pageId();
  window.setWindowLayout(WindowLayout::Horizontal);
  window.move(10, 10);
  window.resize(700, 500);
  QApplication::processEvents();
  auto *bar = window.findChild<QTabBar *>("horizontalTabs");
  auto *tabs = window.findChild<QTabWidget *>();
  const auto origin = bar->tabRect(tabs->indexOf(page)).center();
  auto drag = [](QWidget *source, QPoint start, QPoint end) {
    QTest::mousePress(source, Qt::LeftButton, {}, start);
    QTest::mouseMove(source, end);
    QTest::mouseRelease(source, Qt::LeftButton, {}, end);
    QApplication::processEvents();
  };
  // A small slip across the bottom edge is still a strip gesture.
  drag(bar, origin, {origin.x(), bar->height() + 4});
  if (windows.windowOf(id) != &window || windows.windowIds().size() != 1)
    return false;
  const QPoint outside(origin.x(), bar->height() + 100);
  QTest::mousePress(bar, Qt::LeftButton, {}, origin);
  QTest::mouseMove(bar, outside);
  QTest::keyClick(&window, Qt::Key_Escape);
  QTest::mouseRelease(bar, Qt::LeftButton, {}, outside);
  if (windows.windowOf(id) != &window || windows.windowIds().size() != 1)
    return false;
  drag(bar, origin, outside);
  QPointer<Window> detached = windows.windowOf(id);
  if (!detached || detached == &window || !detached->isVisible() ||
      detached->pageIds() != std::vector<PageId>{id} ||
      detached->currentPage() != page || window.findPage(id))
    return false;
  // A single tab can be merged, but detaching it again creates no window.
  auto *single = detached->findChild<QTabBar *>("horizontalTabs");
  const auto center = single->tabRect(0).center();
  drag(single, center, {center.x(), single->height() + 100});
  if (windows.windowOf(id) != detached || windows.windowIds().size() != 2)
    return false;
  detached->setWindowLayout(WindowLayout::Vertical);
  detached->move(400, 160);
  QApplication::processEvents();
  auto *viewport = detached->findChild<QWidget *>("pageSwitcher")
                       ->findChild<QScrollArea *>()
                       ->viewport();
  auto *tile = viewport->childAt(40, 20);
  if (!tile)
    return false;
  auto expected = window.pageIds();
  expected.insert(expected.begin() + 1, id);
  const auto second = bar->tabRect(1);
  const auto target =
      bar->mapToGlobal(QPoint(second.left() + 8, second.center().y()));
  drag(tile, tile->rect().center(), tile->mapFromGlobal(target));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  return !detached && windows.windowIds().size() == 1 &&
         windows.windowOf(id) == &window && window.currentPage() == page &&
         window.pageIds() == expected;
}
} // namespace

int main(int argc, char **argv) {
  qputenv("QT_WIDGETS_RHI", "1");
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  QTemporaryDir root;
  if (!root.isValid())
    return 1;
  isolateWindowSettings(root);
  {
    Window previous;
    previous.setWindowLayout(WindowLayout::Vertical);
  }
  lyra::GlobalContext global{ResourceManager{root.path()}};
  auto &windows = global.windows;
  {
    Window generic;
    generic.show();
    generic.addPage(std::make_unique<TestPage>(PageUriMode::Hidden));
    if (!verifyUriModes(generic, *generic.currentPage()))
      return 8;
  }
  const auto id = windows.addWindow(std::make_unique<MainWindow>(global));
  QPointer<Window> window = windows.findWindow(id);
  if (!window || !windows.activateWindow(id) || !window->isVisible())
    return 2;
  auto *start = qobject_cast<StartPage *>(window->currentPage());
  if (!start || window->pageIds().size() != 1 ||
      window->windowLayout() != WindowLayout::Vertical)
    return 3;
  const auto startId = start->pageId();
  if (!verifyPageMenu(*window, "newFromPicker"))
    return 36;
  window->setWindowLayout(WindowLayout::Horizontal);
  if (!verifyPageMenu(*window, "newTab"))
    return 37;
  window->setWindowLayout(WindowLayout::LargeMobile);
  if (!verifyPageMenu(*window, "newPage"))
    return 38;
  window->setWindowLayout(WindowLayout::Mobile);
  window->resize(320, 600);
  if (!verifyPageMenu(*window, "newPage") || window->width() != 320)
    return 39;
  window->showPagePicker(true);
  if (!verifyPageMenu(*window, "newFromPicker") ||
      window->currentPage() != start)
    return 40;
  window->resize(1120, 760);
  window->setWindowLayout(WindowLayout::Vertical);
  app.processEvents();
  QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
  if (window->pageIds().size() != 2 || window->currentPage() == start)
    return 32;
  QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier);
  if (window->pageIds().size() != 1 || window->currentPage() != start)
    return 33;
  auto *caption = window->findChild<QLabel *>("pageCaption");
  auto *icon = window->findChild<QLabel *>("addressIcon");
  if (!caption || !caption->isVisible() || !icon || !icon->isVisible() ||
      icon->pixmap().toImage() !=
          pageIcon(PageType::Start).pixmap(18, 18).toImage() ||
      caption->text() != start->pageTitle() ||
      window->findChild<QToolButton *>("helperMenu") ||
      window->findChild<QAction *>("helperStatus") ||
      window->findChild<QToolBar *>()->isVisible())
    return 4;
  auto *chat = start->findChild<QToolButton *>("newChat");
  if (!chat || !chat->isVisible())
    return 10;
  chat->click();
  app.processEvents();
  QPointer<Page> page = window->currentPage();
  if (!qobject_cast<ChatPage *>(page.data()) || windows.findPage(startId) ||
      icon->pixmap().toImage() !=
          pageIcon(PageType::Chat).pixmap(18, 18).toImage() ||
      window->pageIds().size() != 1 || windows.windowIds().size() != 1)
    return 11;
  const auto pageId = page->pageId();
  auto *sessions = window->findChild<QToolButton *>("sessionMenuButton");
  auto *input = page->findChild<QPlainTextEdit *>("chatInput");
  // The first chat reveals the previously hidden toolbar on a layout pass.
  if (!sessions || !input ||
      !QTest::qWaitFor([&] { return sessions->isVisible(); }, 500))
    return 12;
  input->setPlainText("keep this draft");
  auto *add = window->findChild<QToolButton *>("newFromPicker");
  if (!add || !add->isVisible())
    return 13;
  add->click();
  auto *home = qobject_cast<StartPage *>(window->currentPage());
  if (!home || window->pageIds().size() != 2)
    return 14;
  auto *word = home->findChild<QToolButton *>("newWord");
  if (!word)
    return 15;
  const auto middle = home->pageId();
  const auto last = windows.createPage(id, PageType::Pdf);
  if (!last || !windows.activatePage(middle))
    return 16;
  word->click();
  app.processEvents();
  auto *editor = qobject_cast<WordPage *>(window->currentPage());
  if (!editor || sessions->isVisible() ||
      window->pageIds() != std::vector<PageId>{pageId, editor->pageId(), last})
    return 17;
  for (auto type : {PageType::Spreadsheet, PageType::Presentation})
    if (!windows.createPage(id, type))
      return 18;

  window->setWindowLayout(WindowLayout::Mobile);
  window->resize(390, 720);
  window->showPagePicker(true);
  app.processEvents();
  if (!window->isPagePickerVisible() || !add->isVisible())
    return 19;
  add->click();
  app.processEvents();
  auto *mobile = qobject_cast<StartPage *>(window->currentPage());
  if (!mobile || window->isPagePickerVisible() || window->width() != 390)
    return 20;
#ifdef LYRALAB_HAS_BROWSER
  auto *web = mobile->findChild<QToolButton *>("newWeb");
  auto *field = mobile->findChild<QLineEdit *>("startAddress");
  if (!web || !field || !web->isVisible())
    return 21;
  field->setText("file:///tmp/blocked");
  emit field->returnPressed();
  if (window->currentPage() != mobile)
    return 22;
  using Navigate = void(lyra::desktop::browser::BrowserElements &, QUrl);
  const auto &hooks =
      lyra::desktop::browser::ReflectedBrowserElements::reflection_info;
  if (!hooks.replace_method<Navigate>("navigate", interceptNavigation))
    return 34;
  field->setText("example.org/guide");
  emit field->returnPressed();
  if (!hooks.restore_method<Navigate>("navigate") ||
      requested != QUrl("https://example.org/guide"))
    return 35;
  app.processEvents();
  auto *browser =
      qobject_cast<lyra::desktop::browser::Page *>(window->currentPage());
  auto *controls = window->findChild<QWidget *>("controls");
  auto *address = controls->findChild<QLineEdit *>();
  if (!browser || !address->isVisible() || sessions->isVisible() ||
      !window->findChild<QToolBar *>()->isVisible())
    return 23;
  const auto webId = browser->pageId();
  if (!windows.activatePage(editor->pageId()) || address->isVisible())
    return 24;
  browser->setWindowTitle("Background");
  if (window->windowTitle().contains("Background") ||
      window->findChild<QToolBar *>()->isVisible())
    return 25;
  if (!windows.activatePage(webId) || !address->isVisible() ||
      !window->windowTitle().startsWith("Background"))
    return 26;
#else
  if (mobile->findChild<QToolButton *>("newWeb") ||
      windows.createPage(id, PageType::Web))
    return 27;
#endif
  if (!windows.activatePage(pageId))
    return 28;
  if (!QTest::qWaitFor([&] { return sessions->isVisible(); }, 500))
    return 30;
  if (input->toPlainText() != "keep this draft" ||
      windows.windowIds().size() != 1)
    return 31;
  if (!verifyTabTransfer(global, *window, page) ||
      input->toPlainText() != "keep this draft")
    return 60;
  window->setWindowLayout(WindowLayout::Mobile);
  if (auto result = verifySettings(*window, input))
    return result;
  for (auto tab : window->pageIds())
    if (windows.windowOf(tab) != window)
      return 29;
  if (!windows.closeWindow(id) || windows.findWindow(id) ||
      windows.findPage(pageId) || windows.closePage(pageId))
    return 6;
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  return window || page ? 7 : 0;
}

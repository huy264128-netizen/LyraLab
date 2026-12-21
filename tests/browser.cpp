#include "browser/address.hpp"
#include "browser/browserWindow.hpp"
#include "browser/page.hpp"
#include "session/session.hpp"

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QMenu>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThread>
#ifdef Q_OS_LINUX
#include <QBuffer>
#include <QWebEngineView>
#endif

using namespace lyra::desktop::browser;

static_assert(Page::type == lyra::desktop::PageType::Web);

namespace {
bool waitFor(auto ready) {
  QElapsedTimer timer;
  timer.start();
  while (!ready() && timer.elapsed() < 5000) {
    QCoreApplication::processEvents();
    QThread::msleep(10);
  }
  return ready();
}

QUrl requested;
void intercept(BrowserElements &, QUrl url) { requested = url; }
} // namespace

int main(int argc, char **argv) {
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  if (addressUrl(" example.org/a b ") != QUrl("https://example.org/a%20b") ||
      addressUrl("http://localhost:8123") != QUrl("http://localhost:8123"))
    return 1;
  for (const auto *bad :
       {"", "two words", "file:///etc/passwd", "ftp://example.org",
        "javascript:alert(1)", "https://user@example.org"})
    if (!addressUrl(bad).isEmpty())
      return 2;

  QTemporaryDir root;
  if (!root.isValid())
    return 15;
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root.path());
  if (userAddress("? a+b & c").toEncoded() !=
          "https://duckduckgo.com/?q=a%2Bb%20%26%20c" ||
      !addressUrl("? search").isEmpty())
    return 30;
  lyra::GlobalContext global{lyra::desktop::ResourceManager{root.path()}};
  lyra::session owner(global);
  auto &agent = owner.mainAgent();
  auto &windows = global.windows;
  auto browser = std::make_unique<BrowserWindow>(QList<QUrl>{});
  auto &window = *browser;
  const auto source = windows.addWindow(std::move(browser));
  if (!windows.activateWindow(source))
    return 16;
  auto *tabs = window.findChild<QTabWidget *>();
  auto *address = window.findChild<QLineEdit *>();
  if (!tabs || !address || tabs->count() != 1)
    return 3;

  using Navigate = void(BrowserElements &, QUrl);
  const auto &info = ReflectedBrowserElements::reflection_info;
  if (!info.replace_method<Navigate>("navigate", intercept))
    return 4;
  address->setText("example.org");
  emit address->returnPressed();
  if (!info.restore_method<Navigate>("navigate") ||
      requested != QUrl("https://example.org"))
    return 5;

  auto *first = qobject_cast<Page *>(tabs->currentWidget());
  auto *base = qobject_cast<lyra::desktop::Page *>(tabs->currentWidget());
  if (!first || base != first || base->pageType() != Page::type)
    return 6;
  if (base->pageUriMode() != lyra::desktop::PageUriMode::Editable ||
      !address->isVisible() || address->isReadOnly() ||
      base->requestPageUri(QUrl("file:///tmp/blocked")) ||
      base->requestPageUri(QUrl("https://user@example.org")) ||
      !base->pageUri().isEmpty())
    return 25;
  class Chat final
      : public lyra::desktop::TypedPage<lyra::desktop::PageType::Chat> {};
  const auto chatWindow = windows.createWindow();
  auto *chat = windows.findWindow(chatWindow);
  const auto chatId = chat->addPage(std::make_unique<Chat>());
  if (!windows.acquire(chatId, agent) || windows.movePage(chatId, source) ||
      windows.windowOf(chatId) != chat ||
      windows.findHeldPage(chatId, agent) != chat->currentPage() ||
      !windows.closeWindow(chatWindow))
    return 24;
  const auto firstId = base->pageId();
  if (windows.findPage(firstId) != first || !windows.acquire(firstId, agent) ||
      windows.createPage(source, lyra::desktop::PageType::Chat))
    return 17;
#ifdef Q_OS_LINUX
  auto *view = first->findChild<QWebEngineView *>();
  if (!view)
    return 6;
  QImage favicon(16, 16, QImage::Format_RGB32);
  favicon.fill(Qt::red);
  QBuffer png;
  png.open(QIODevice::WriteOnly);
  favicon.save(&png, "PNG");
  view->setHtml(
      "<link rel='icon' href='data:image/png;base64," +
          QString::fromLatin1(png.data().toBase64()) +
          "'><title>Initial</title><script>document.title='Rendered'</script>",
      QUrl("https://example.org/current"));
#else
  // Test the shell without requiring an installed WebView2 Runtime.
  first->setWindowTitle("Rendered");
#endif
  if (!waitFor(
          [&] { return tabs->tabText(0) == "Rendered" && !first->loading; }))
    return 7;
  if (base->pageTitle() != "Rendered")
    return 26;
#ifdef Q_OS_LINUX
  if (base->pageUri() != QUrl("https://example.org/current") ||
      address->text() != base->pageUri().toDisplayString())
    return 27;
  if (!waitFor([&] {
        return tabs->tabIcon(0).pixmap(16).toImage().pixelColor(8, 8) ==
               Qt::red;
      }))
    return 28;
  auto *options = window.findChild<QAction *>("browserOptions");
  if (!options || !options->menu())
    return 31;
  auto trigger = [&](const QString &name) {
    auto *menu = options->menu();
    emit menu->aboutToShow();
    auto *item = menu->findChild<QAction *>(name);
    if (!item || !item->isEnabled())
      return false;
    item->trigger();
    return true;
  };
  if (!trigger("pin") || !first->pinned)
    return 32;
  emit tabs->tabCloseRequested(0);
  if (tabs->count() != 1 || !trigger("pin") || first->pinned)
    return 33;
  if (!trigger("zoomIn") || view->zoomFactor() <= 1 || !trigger("resetZoom") ||
      view->zoomFactor() != 1)
    return 34;
  if (!trigger("bookmark") || !trigger("saveTabs") ||
      !QSettings()
           .value("browser/bookmarks")
           .toStringList()
           .contains("https://example.org/current") ||
      QSettings().value("browser/savedTabs").toList().size() != 1)
    return 35;
  if (!trigger("pause") || !first->automationPaused() || !trigger("pause") ||
      first->automationPaused())
    return 36;
  if (!trigger("private"))
    return 37;
  auto *isolated = qobject_cast<Page *>(window.currentPage());
  if (!isolated || !isolated->privateMode ||
      isolated->findChild<QWebEngineView *>()->page()->profile() ==
          view->page()->profile())
    return 38;
  if (!window.closePage(isolated->pageId()) || tabs->currentWidget() != first)
    return 39;
  view->setHtml("<title>No icon</title>", QUrl("https://example.net/next"));
  if (!waitFor([&] {
        return first->pageTitle() == "No icon" && !first->loading &&
               tabs->tabIcon(0).pixmap(16).toImage() ==
                   lyra::desktop::pageIcon(Page::type).pixmap(16).toImage();
      }))
    return 29;
#endif

  emit first->newTabRequested(QUrl("file:///tmp/blocked"));
  if (tabs->count() != 1)
    return 8;
  if (!info.replace_method<Navigate>("navigate", intercept))
    return 9;
  emit first->newTabRequested(QUrl("https://example.net"));
  if (!info.restore_method<Navigate>("navigate") || tabs->count() != 2 ||
      tabs->currentIndex() != 1 || requested != QUrl("https://example.net"))
    return 10;
  auto *second = qobject_cast<lyra::desktop::Page *>(tabs->currentWidget());
  if (!second || second->pageType() != Page::type ||
      second->pageId() == firstId || first->pageId() != firstId)
    return 14;
  const auto secondId = second->pageId();
  if (windows.findPage(secondId) != second || !windows.acquire(secondId, agent))
    return 18;
  address->setText("editing");
  first->setWindowTitle("Background");
  if (!waitFor([&] { return tabs->tabText(0) == "Background"; }) ||
      address->text() != "editing")
    return 11;
  emit tabs->tabCloseRequested(1);
  if (tabs->count() != 1 || tabs->currentWidget() != first ||
      !window.windowTitle().startsWith("Background"))
    return 12;
  if (windows.findPage(secondId) || windows.holder(secondId) ||
      agent.heldPageIds().size() != 1)
    return 19;

  const auto target =
      windows.addWindow(std::make_unique<BrowserWindow>(QList<QUrl>{}));
  auto *other = windows.findWindow(target);
  const auto blankId = other->currentPage()->pageId();
  const auto uri = first->pageUri();
  auto *otherAddress = other->findChild<QLineEdit *>();
  if (!windows.movePage(firstId, target) || windows.findWindow(source) ||
      windows.findHeldPage(firstId, agent) != first ||
      first->pageUri() != uri || !otherAddress ||
      otherAddress->text() != uri.toDisplayString() ||
      other->currentPage() != first || !other->isAncestorOf(first))
    return 20;
  first->setWindowTitle("Transferred");
  if (!other->windowTitle().startsWith("Transferred") ||
      !windows.activatePage(blankId) || !otherAddress->text().isEmpty() ||
      other->currentPage()->pageId() != blankId)
    return 21;
  const auto third = windows.createPage(target, lyra::desktop::PageType::Web);
  if (!third || windows.windowOf(third) != other || !windows.closePage(third) ||
      windows.findPage(third))
    return 22;
  if (!other->close() || windows.findWindow(target) ||
      !agent.heldPageIds().empty() || windows.findPage(firstId))
    return 23;
  return 0;
}

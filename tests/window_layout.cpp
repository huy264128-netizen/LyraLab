#include "window/preferences.hpp"
#include "window/window.hpp"
#include "windowSettings.hpp"
#include <QAction>
#include <QApplication>
#include <QHelpEvent>
#include <QLineEdit>
#include <QMenu>
#include <QScrollArea>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>

using namespace lyra::desktop;

namespace {
class TestPage final : public TypedPage<PageType::Web> {
public:
  TestPage() : TypedPage(nullptr, PageUriMode::Editable) {
    setWindowTitle(QStringLiteral("Page %1").arg(pageId()));
    updatePageUri(QUrl(QStringLiteral("https://example.org/%1").arg(pageId())));
  }
};

class DeferredPage final : public TypedPage<PageType::Web> {
public:
  std::vector<ThumbnailCallback> captures;
  void renderThumbnail(QSize, ThumbnailCallback done) override {
    captures.push_back(std::move(done));
  }
};

class TestWindow final : public Window {
public:
  TestWindow() {
    newPageAction()->setVisible(true);
    connect(newPageAction(), &QAction::triggered, this,
            [this] { addPage(std::make_unique<TestPage>()); });
  }
};

QAbstractButton *tileFor(Window &window, PageId id) {
  const auto title = window.findPage(id)->pageTitle();
  auto *switcher = window.findChild<QWidget *>("pageSwitcher");
  for (auto *tile : switcher->findChildren<QAbstractButton *>())
    if (tile->isVisible() && tile->text() == title)
      return tile;
  return nullptr;
}

void hover(QWidget *target, QPoint pos) {
  QHelpEvent event(QEvent::ToolTip, pos, target->mapToGlobal(pos));
  QApplication::sendEvent(target, &event);
}

int verifyLayoutPreference() {
#ifdef Q_OS_ANDROID
  constexpr auto defaultMode = WindowLayout::Mobile;
#else
  constexpr auto defaultMode = WindowLayout::Horizontal;
#endif
  QSettings settings;
  TestWindow original;
  if (original.windowLayout() != defaultMode ||
      settings.contains("window/layout"))
    return 38;
  for (const auto mode : windowLayouts) {
    original.setWindowLayout(mode);
    TestWindow restored;
    if (restored.windowLayout() != mode ||
        settings.value("window/layout", -1).toInt() != static_cast<int>(mode))
      return 39;
    auto *menu = restored.findChild<QToolButton *>("layoutMenu")->menu();
    for (auto *action : menu->actions())
      if (action->isCheckable() &&
          action->isChecked() !=
              (action->data().toInt() == static_cast<int>(mode)))
        return 40;
  }
  {
    TestWindow another;
    another.setWindowLayout(WindowLayout::Vertical);
    if (original.windowLayout() != WindowLayout::LargeMobile)
      return 41;
  }
  if (TestWindow{}.windowLayout() != WindowLayout::Vertical)
    return 42;
  settings.setValue("window/layout", 999);
  if (TestWindow{}.windowLayout() != defaultMode)
    return 43;
  settings.setValue("window/layout", "invalid");
  if (TestWindow{}.windowLayout() != defaultMode)
    return 44;
  settings.remove("window/layout");
  return 0;
}

int verifySpacing() {
  TestWindow window;
  auto *bar = window.findChild<QToolBar *>();
  bar->setIconSize({20, 20});
  auto *back =
      bar->widgetForAction(bar->addAction(symbolIcon(Symbol::Back), "Back"));
  bar->addAction(symbolIcon(Symbol::Forward), "Forward");
  bar->addAction(symbolIcon(Symbol::Reload), "Reload");
  const auto id = window.addPage(std::make_unique<TestPage>());
  window.show();
  auto *address = window.findChild<QLineEdit *>();
  auto *menu = window.findChild<QToolButton *>("layoutMenu");
  auto *picker = window.findChild<QWidget *>("pageSwitcher");
  auto *viewport = picker->findChild<QScrollArea *>()->viewport();
  auto centerY = [&](QWidget *widget) {
    return widget->mapTo(&window, widget->rect().center()).y();
  };
  for (auto mode : windowLayouts) {
    window.setWindowLayout(mode);
    const bool phone = mode == WindowLayout::Mobile;
    const int width = phone ? 320 : 860;
    window.resize(width, 580);
    QApplication::processEvents();
    if (window.width() != width || !back->isVisible() ||
        back->size() != menu->size() || centerY(back) != centerY(menu))
      return 33;
    if (phone) {
      if (address->x() < 8 || address->x() * 2 + address->width() != width ||
          address->height() < 44 || address->geometry().bottom() >= menu->y())
        return 34;
    } else if (centerY(address) != centerY(menu)) {
      return 35;
    }
    if (mode == WindowLayout::Vertical) {
      auto *tile = tileFor(window, id);
      if (!tile || tile->width() != viewport->width() ||
          centerY(picker->findChild<QToolButton *>("newFromPicker")) !=
              centerY(menu))
        return 36;
    }
    if (phone || mode == WindowLayout::LargeMobile) {
      window.showPagePicker(true);
      QApplication::processEvents();
      auto *tile = tileFor(window, id);
      // Even an incomplete first row must keep room for the other columns.
      if (!tile || tile->width() > (viewport->width() + 1) / (phone ? 2 : 4) ||
          tile->findChild<QToolButton *>("closePage")->height() < 44)
        return 37;
      window.showPagePicker(false);
    }
  }
  return 0;
}

bool verifyPageIcons() {
  TestWindow window;
  window.setWindowLayout(WindowLayout::Horizontal);
  window.show();
  const auto id = window.addPage(std::make_unique<TestPage>());
  auto *page = window.currentPage();
  auto *strip = window.findChild<QTabBar *>("horizontalTabs");
  const auto fallback = pageIcon(PageType::Web).pixmap(16).toImage();
  if (strip->tabIcon(0).pixmap(16).toImage() != fallback)
    return false;
  window.addPage(std::make_unique<TestPage>());
  QPixmap mark(16, 16);
  mark.fill(Qt::red);
  page->setWindowIcon(QIcon(mark));
  strip->moveTab(0, 1);
  if (strip->tabIcon(1).pixmap(16).toImage() != mark.toImage() ||
      strip->tabIcon(0).pixmap(16).toImage() != fallback)
    return false;
  for (auto mode : {WindowLayout::Vertical, WindowLayout::Mobile,
                    WindowLayout::LargeMobile}) {
    window.setWindowLayout(mode);
    if (mode != WindowLayout::Vertical)
      window.showPagePicker(true);
    QApplication::processEvents();
    auto *tile = tileFor(window, id);
    if (!tile || tile->icon().pixmap(16).toImage() != mark.toImage())
      return false;
    page->setWindowIcon({});
    if (tile->icon().pixmap(16).toImage() != fallback ||
        strip->tabIcon(1).pixmap(16).toImage() != fallback)
      return false;
    page->setWindowIcon(QIcon(mark));
  }
  return true;
}

int verifyHoverPreviews() {
  TestWindow window;
  window.setWindowLayout(WindowLayout::Horizontal);
  window.resize(720, 480);
  window.show();
  const auto first = window.addPage(std::make_unique<TestPage>());
  auto *page = window.currentPage();
  page->setStyleSheet("background-color: #137650");
  QApplication::processEvents();
  const auto second = window.addPage(std::make_unique<TestPage>());
  auto *next = window.currentPage();
  next->setStyleSheet("background-color: #3346bb");
  QApplication::processEvents();
  const auto cached = page->thumbnail().cacheKey();
  auto *strip = window.findChild<QTabBar *>("horizontalTabs");
  auto *preview = window.findChild<QWidget *>("tabPreview");
  strip->moveTab(0, 1);
  preferences().setTabPreviews(false);
  hover(strip, strip->tabRect(1).center());
  if (preview->isVisible())
    return 47;
  preferences().setTabPreviews(true);
  hover(strip, strip->tabRect(1).center());
  if (!preview->isVisible() ||
      preview->grab().toImage().pixelColor(32, 92) != QColor("#137650") ||
      window.currentPage() != next || !next->thumbnail().isNull())
    return 22;
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(strip, &leave);
  if (preview->isVisible())
    return 23;

  window.setWindowLayout(WindowLayout::Vertical);
  QApplication::processEvents();
  auto *tile = tileFor(window, first);
  if (!tile)
    return 24;
  hover(tile, tile->rect().center());
  if (!preview->isVisible() || page->thumbnail().cacheKey() != cached ||
      preview->grab().toImage().pixelColor(32, 92) != QColor("#137650"))
    return 25;
  tile->click();
  if (preview->isVisible() || next->thumbnail().isNull())
    return 26;

  auto *other = tileFor(window, second);
  if (!other)
    return 27;
  hover(other, other->rect().center());
  const auto sideCache = next->thumbnail().cacheKey();
  if (!preview->isVisible() ||
      preview->grab().toImage().pixelColor(32, 92) != QColor("#3346bb"))
    return 28;
  window.setWindowLayout(WindowLayout::Mobile);
  if (preview->isVisible())
    return 29;
  window.showPagePicker(true);
  QApplication::processEvents();
  if (next->thumbnail().cacheKey() != sideCache ||
      other->grab().toImage().pixelColor(32, 64) != QColor("#3346bb"))
    return 30;
  window.setWindowLayout(WindowLayout::Horizontal);
  QApplication::processEvents();
  hover(strip, strip->tabRect(0).center());
  if (!preview->isVisible())
    return 31;
  window.closePage(second);
  return preview->isVisible() ? 32 : 0;
}

int verifyThumbnails() {
  TestWindow window;
  window.setWindowLayout(WindowLayout::Mobile);
  window.resize(390, 740);
  window.show();
  const auto id = window.addPage(std::make_unique<TestPage>());
  auto *page = window.currentPage();
  page->setStyleSheet("background-color: #137650");
  int captures = 0;
  QObject::connect(page, &Page::thumbnailChanged, &window, [&] { ++captures; });
  QApplication::processEvents();

  auto deferred = std::make_unique<DeferredPage>();
  auto *native = deferred.get();
  const auto next = window.addPage(std::move(deferred));
  if (captures != 1 || page->thumbnail().isNull() ||
      page->thumbnail().height() > 512 || page->thumbnail().width() > 512 ||
      page->thumbnail().pixelColor(3, 3) != QColor("#137650"))
    return 16;
  page->setStyleSheet("background-color: #3346bb");
  page->setWindowTitle("Changed in background");
  window.showPagePicker(true);
  window.showPagePicker(true);
  QApplication::processEvents();
  auto *tile = tileFor(window, id);
  if (!tile || tile->grab().toImage().pixelColor(32, 64) != QColor("#137650") ||
      captures != 1 || native->captures.size() != 1)
    return 17;
  tile->click();
  if (native->captures.size() != 1 || captures != 1)
    return 18;
  window.setWindowLayout(WindowLayout::LargeMobile);
  window.showPagePicker(true);
  if (captures != 2 || page->thumbnail().pixelColor(3, 3) != QColor("#3346bb"))
    return 19;
  window.activatePage(next);
  window.showPagePicker(true);
  if (captures != 2 || native->captures.size() != 2)
    return 20;
  QImage latest(40, 40, QImage::Format_RGB32);
  latest.fill(Qt::red);
  native->captures[1](latest);
  native->captures[0]({});
  if (native->thumbnail().isNull() ||
      native->thumbnail().pixelColor(2, 2) != Qt::red)
    return 21;
  auto late = std::move(native->captures.back());
  window.closePage(next);
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  late({});
  return 0;
}
} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QTemporaryDir root;
  if (!root.isValid())
    return 45;
  isolateWindowSettings(root);
  if (int error = verifyLayoutPreference())
    return error;
  if (int error = verifySpacing())
    return error;
  if (!verifyPageIcons())
    return 46;
  if (int error = verifyHoverPreviews())
    return error;
  if (int error = verifyThumbnails())
    return error;
  TestWindow window;
  window.resize(920, 620);
  window.show();
  window.setWindowLayout(WindowLayout::Horizontal);
  const auto first = window.addPage(std::make_unique<TestPage>());
  const auto second = window.addPage(std::make_unique<TestPage>());
  auto *tabs = window.findChild<QTabWidget *>();
  auto *strip = window.findChild<QTabBar *>("horizontalTabs");
  auto *count = window.findChild<QToolButton *>("pageCount");
  auto *menu = window.findChild<QToolButton *>("layoutMenu")->menu();
  auto *address = window.findChild<QLineEdit *>();
  auto *active = window.currentPage();
  app.processEvents();
  if (!strip->isVisible() || tabs->tabBar()->isVisible() ||
      strip->mapTo(&window, QPoint{}).y() >=
          address->mapTo(&window, QPoint{}).y() ||
      count->isVisible())
    return 1;
  strip->moveTab(1, 0);
  if (window.pageIds() != std::vector<PageId>{second, first} ||
      window.currentPage() != active || strip->currentIndex() != 0)
    return 2;

  address->setText("draft");
  for (auto *action : menu->actions())
    if (action->isCheckable() &&
        action->data().toInt() == int(WindowLayout::Vertical))
      action->trigger();
  app.processEvents();
  auto *tile = tileFor(window, first);
  if (!tile || strip->isVisible() || count->isVisible() ||
      tile->mapTo(&window, QPoint{}).x() >= tabs->x() ||
      address->text() != "draft" ||
      TestWindow{}.windowLayout() != WindowLayout::Vertical)
    return 3;
  tile->click();
  if (window.currentPage() != window.findPage(first))
    return 4;

  for (auto mode : {WindowLayout::Mobile, WindowLayout::LargeMobile}) {
    window.setWindowLayout(mode);
    window.resize(mode == WindowLayout::Mobile ? 320 : 960, 640);
    app.processEvents();
    if (mode == WindowLayout::Mobile && window.width() != 320)
      return 14;
    const auto y = address->mapTo(&window, QPoint{}).y();
    if ((mode == WindowLayout::Mobile ? y <= tabs->y() : y >= tabs->y()) ||
        !count->isVisible() || count->text() != "2" || tile->isVisible() ||
        strip->isVisible() || tabs->width() != window.width())
      return 5;
    count->click();
    app.processEvents();
    if (!window.isPagePickerVisible() || tabs->isVisible() ||
        tileFor(window, first) != tile || !tileFor(window, second))
      return 6;
    window.findChild<QToolButton *>("dismissPicker")->click();
    if (!tabs->isVisible() || window.isPagePickerVisible())
      return 7;
    count->click();
    tileFor(window, second)->click();
    if (window.currentPage() != active || window.isPagePickerVisible())
      return 8;
  }
  count->click();
  window.findPage(first)->setWindowTitle("A & B");
  auto *other = tileFor(window, first);
  if (!other)
    return 9;
  other->findChild<QToolButton *>("closePage")->click();
  if (!window.isPagePickerVisible() || window.findPage(first) ||
      count->text() != "1" || window.currentPage() != active)
    return 10;
  window.findChild<QToolButton *>("newFromPicker")->click();
  if (window.isPagePickerVisible() || window.currentPage() == active ||
      count->text() != "2")
    return 11;
  window.setWindowLayout(WindowLayout::Horizontal);
  app.processEvents();
  auto *close =
      qobject_cast<QToolButton *>(strip->tabButton(0, QTabBar::RightSide));
  if (!close)
    return 12;
  close->click();
  if (window.findPage(second) || strip->count() != 1)
    return 13;
  const auto original = window.currentPage()->pageId();
  window.addPage(std::make_unique<TestPage>());
  auto *background = window.currentPage();
  window.activatePage(original);
  delete background;
  app.processEvents();
  return strip->count() != 1 || count->text() != "1" ? 15 : 0;
}

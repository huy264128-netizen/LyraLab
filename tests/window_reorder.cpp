#include "window/window.hpp"
#include "windowSettings.hpp"
#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QScroller>
#include <QStyleHints>
#include <QTabBar>
#include <QTest>
#include <QToolButton>

using namespace lyra::desktop;

namespace {
class TestPage final : public TypedPage<PageType::Web> {
public:
  TestPage() : TypedPage(nullptr, PageUriMode::Editable) {
    setWindowTitle(QStringLiteral("Tab %1").arg(pageId()));
  }
};
} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QTemporaryDir root;
  if (!root.isValid())
    return 27;
  isolateWindowSettings(root);
  app.styleHints()->setMousePressAndHoldInterval(100);
  Window window;
  window.setWindowLayout(WindowLayout::Vertical);
  window.resize(720, 540);
  window.show();
  for (int i = 0; i < 4; ++i)
    window.addPage(std::make_unique<TestPage>());
  app.processEvents();
  const auto ids = window.pageIds();
  auto *active = window.currentPage();
  auto *address = window.findChild<QLineEdit *>();
  address->setText("draft");
  auto *area = window.findChild<QScrollArea *>();
  auto *viewport = area->viewport();
  auto *ghost = window.findChild<QLabel *>("draggedPage");
  auto *marker = window.findChild<QFrame *>("pageInsertion");
  auto tile = [&](int i) -> QAbstractButton * {
    auto *page = window.findPage(ids[i]);
    for (auto *button : area->findChildren<QAbstractButton *>())
      if (button->text() == page->pageTitle())
        return button;
    return nullptr;
  };
  auto center = [&](int i) {
    return tile(i)->mapTo(&window, tile(i)->rect().center());
  };
  auto waitForDrag = [&] {
    return QTest::qWaitFor([&] { return ghost->isVisible(); }, 1000);
  };
  auto *source = tile(0);
  if (!source || !ghost || !marker || !tile(1) || !tile(2) || !tile(3))
    return 1;

  auto *sourceClose = source->findChild<QToolButton *>("closePage");
  auto *activeClose = tile(3)->findChild<QToolButton *>("closePage");
  QTest::mouseMove(window.windowHandle(), center(3));
  if (sourceClose->isVisible() || !activeClose->isVisible())
    return 22;
  QTest::mouseMove(window.windowHandle(), center(0));
  if (!sourceClose->isVisible() || !activeClose->isVisible())
    return 23;
  QTest::mouseMove(window.windowHandle(),
                   sourceClose->mapTo(&window, sourceClose->rect().center()));
  if (!sourceClose->isVisible())
    return 24;
  QTest::mouseMove(window.windowHandle(), center(1));
  if (sourceClose->isVisible())
    return 25;

  // Drag across the current page without activating the source.
  const auto end = source->mapFrom(&window, center(3));
  QTest::mousePress(source, Qt::LeftButton);
  QTest::mouseMove(source, end);
  if (!ghost->isVisible() || !marker->isVisible() || window.pageIds() != ids)
    return 2;
  QTest::mouseRelease(source, Qt::LeftButton, {}, end);
  app.processEvents();
  const std::vector<PageId> moved{ids[1], ids[2], ids[3], ids[0]};
  if (window.pageIds() != moved || window.currentPage() != active ||
      address->text() != "draft" || ghost->isVisible() ||
      center(0).y() <= center(3).y())
    return 3;

  window.setWindowLayout(WindowLayout::Mobile);
  window.resize(390, 600);
  window.showPagePicker(true);
  app.processEvents();
  if (!sourceClose->isVisible())
    return 26;
  // The same long press works with a mouse. Escape cancels just the drag.
  QTest::mousePress(source, Qt::LeftButton);
  if (!waitForDrag())
    return 19;
  QTest::mouseMove(source, source->mapFrom(&window, center(2)));
  QTest::keyClick(&window, Qt::Key_Escape);
  QTest::mouseRelease(source, Qt::LeftButton);
  if (ghost->isVisible() || !window.isPagePickerVisible() ||
      window.pageIds() != moved)
    return 20;
  auto *device = QTest::createTouchDevice();
  auto touch = QTest::touchEvent(window.windowHandle(), device, false);
  // Moving too early must not arm a reorder or select the page.
  touch.press(0, center(0)).commit();
  touch.move(0, center(1)).commit();
  QTest::qWait(130);
  if (ghost->isVisible())
    return 4;
  touch.release(0, center(1)).commit();
  if (!window.isPagePickerVisible() || window.pageIds() != moved)
    return 5;
  QScroller::scroller(viewport)->stop();
  touch.press(0, center(0)).commit();
  if (!waitForDrag())
    return 6;
  touch.move(0, center(1)).commit();
  touch.release(0, center(1)).commit();
  if (window.pageIds() != ids || window.currentPage() != active ||
      !window.isPagePickerVisible() || center(0).x() >= center(1).x())
    return 7;

  window.setWindowLayout(WindowLayout::LargeMobile);
  window.resize(880, 550);
  window.showPagePicker(true);
  app.processEvents();
  touch.press(0, center(0)).commit();
  if (!waitForDrag())
    return 8;
  touch.move(0, center(3)).commit();
  touch.release(0, center(3)).commit();
  if (window.pageIds() != moved || window.currentPage() != active ||
      !window.isPagePickerVisible())
    return 9;
  touch.press(0, center(1)).commit();
  touch.release(0, center(1)).commit();
  if (window.isPagePickerVisible() ||
      window.currentPage() != window.findPage(ids[1]))
    return 10;
  window.setWindowLayout(WindowLayout::Horizontal);
  auto *strip = window.findChild<QTabBar *>("horizontalTabs");
  if (strip->tabText(3) != window.findPage(ids[0])->pageTitle() ||
      strip->currentIndex() != 0)
    return 11;

  app.processEvents();
  address->setText("horizontal draft");
  auto dragTab = [&](int from, QPoint destination, bool cancel) {
    QTest::mousePress(strip, Qt::LeftButton, {}, strip->tabRect(from).center());
    QTest::mouseMove(strip, destination);
    const bool preview = ghost->isVisible() && marker->isVisible();
    if (cancel)
      QTest::keyClick(&window, Qt::Key_Escape);
    QTest::mouseRelease(strip, Qt::LeftButton, {}, destination);
    return preview && !ghost->isVisible() && !marker->isVisible();
  };
  if (!dragTab(3, strip->tabRect(0).center(), true) ||
      window.pageIds() != moved)
    return 28;
  if (!dragTab(3, strip->tabRect(0).center(), false) ||
      window.pageIds() != ids ||
      window.currentPage() != window.findPage(ids[1]) ||
      address->text() != "horizontal draft")
    return 29;
  if (!dragTab(0, strip->tabRect(3).center(), false) ||
      window.pageIds() != moved)
    return 30;
  QTest::mouseClick(strip, Qt::LeftButton, {}, strip->tabRect(1).center());
  if (window.currentPage() != window.findPage(ids[2]))
    return 31;

  window.setWindowLayout(WindowLayout::Mobile);
  window.resize(390, 460);
  for (int i = 0; i < 8; ++i)
    window.addPage(std::make_unique<TestPage>());
  window.showPagePicker(true);
  auto *scroll = area->verticalScrollBar();
  // Showing the scroll bar resizes the viewport in a later event loop turn.
  // Start the gesture after that resize, as a resize cancels active gestures.
  if (!QTest::qWaitFor(
          [&] { return scroll->isVisible() && scroll->maximum() > 0; }, 1000))
    return 21;
  app.processEvents();
  scroll->setValue(0);
  const auto original = window.pageIds();
  touch.press(0, center(1)).commit();
  if (!waitForDrag())
    return 12;
  touch.move(0, viewport->mapTo(&window, QPoint(80, viewport->height() - 4)))
      .commit();
  if (!QTest::qWaitFor([&] { return scroll->value() > 0; }, 1000))
    return 13;
  if (!touch.cancel())
    return 18;
  if (ghost->isVisible() || window.pageIds() != original ||
      !window.isPagePickerVisible())
    return 14;
  scroll->setValue(0);
  touch.press(0, center(3)).commit();
  touch.move(0, center(1)).commit();
  if (!QTest::qWaitFor([&] { return scroll->value() > 0; }, 1000))
    return 15;
  touch.release(0, viewport->mapTo(&window, QPoint(80, 30))).commit();
  if (window.pageIds() != original || !window.isPagePickerVisible())
    return 16;
  QScroller::scroller(viewport)->stop();
  scroll->setValue(0);
  auto *close = tile(1)->findChild<QToolButton *>("closePage");
  const auto closeAt = close->mapTo(&window, close->rect().center());
  touch.press(0, closeAt).commit();
  touch.release(0, closeAt).commit();
  return window.findPage(ids[1]) || !window.isPagePickerVisible() ? 17 : 0;
}

#include "pageButton.hpp"
#include "tabPreview.hpp"
#include "window.hpp"
#include <QApplication>
#include <QDrag>
#include <QDragMoveEvent>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>

namespace lyra::desktop {
namespace {
using State = PageDrag::State;
constexpr auto tabMime = "application/x-lyralab-tab";

QWidget *tabStrip(WindowElements &ui) {
  if (ui.mode == WindowLayout::Horizontal)
    return ui.strip;
  if (ui.mode == WindowLayout::Vertical)
    return ui.scroll->viewport();
  return nullptr;
}

bool wayland() { return QApplication::platformName().startsWith("wayland"); }
} // namespace

// Mouse drags share one coordinate system even while the sidebar scrolls.
// Touch and the mobile picker keep their long-press/scroll arbitration.
bool Window::filterTabDrag(QWidget *source, QEvent *event) {
  auto &ui = reflected.wrapped_object();
  auto &drag = ui.drag;
  const auto type = event->type();
  if (drag.native)
    return type == QEvent::MouseMove || type == QEvent::MouseButtonRelease;
  if (type == QEvent::Hide || type == QEvent::WindowDeactivate ||
      type == QEvent::UngrabMouse) {
    if (drag.page && (source == drag.pressed || source == ui.horizontal))
      cancelPageDrag();
    return false;
  }
  const bool press =
      type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick;
  const bool release = type == QEvent::MouseButtonRelease;
  if (!press && !release && type != QEvent::MouseMove)
    return false;
  auto *mouse = static_cast<QMouseEvent *>(event);
  if ((press || release) && mouse->button() != Qt::LeftButton)
    return false;
  const QPoint local = mouse->position().toPoint();
  const QPoint global = source->mapToGlobal(local);
  if (press) {
    cancelPageDrag();
    ui.preview->hide();
    QToolTip::hideText();
    if (auto *tile = dynamic_cast<PageButton *>(source)) {
      drag.pressed = tile;
      drag.page = tile->page();
      drag.hotspot = local;
    } else {
      const int index = ui.horizontal->tabAt(local);
      if (index < 0)
        return false;
      drag.page = qobject_cast<Page *>(ui.tabs->widget(index));
      drag.hotspot = local - ui.horizontal->tabRect(index).topLeft();
    }
    drag.touch = false;
    drag.state = State::Pressed;
    drag.origin = global;
    return true;
  }
  if (!drag.page)
    return false;
  if (drag.state == State::Pressed &&
      (global - drag.origin).manhattanLength() >=
          QApplication::startDragDistance())
    reflected.onDragStarted();
  if (drag.state == State::Dragging) {
    updateTabDrag(global, release);
  } else if (release) {
    auto page = drag.page;
    cancelPageDrag();
    if (source == ui.horizontal) {
      const int index = ui.horizontal->tabAt(local);
      if (index >= 0 && ui.tabs->widget(index) == page)
        reflected.onTabSelected(index);
    } else if (source->rect().contains(local)) {
      activatePage(page->pageId());
    }
  }
  return true;
}

void Window::clearTabTarget() {
  auto &drag = reflected.wrapped_object().drag;
  drag.edge->stop();
  if (drag.target) {
    auto &target = drag.target->reflected.wrapped_object();
    target.drag.marker->hide();
    target.drag.marker->setParent(target.scroll->viewport());
    drag.target.clear();
  }
}

// Return a gap in [0, count], before removing the source. The marker and
// the eventual insertion use exactly the same geometry.
int Window::tabInsertion(Page *page, QPoint position) {
  auto &ui = reflected.wrapped_object();
  auto *strip = tabStrip(ui);
  auto *marker = ui.drag.marker;
  marker->hide();
  if (!strip || !strip->isVisible() || isClosed() || !ui.tabs->count())
    return -1;
  const bool top = strip == ui.strip;
  const bool rtl = top && strip->isRightToLeft();
  const int from = ui.tabs->indexOf(page);
  const int slop = from < 0 ? 0 : 16;
  if (!strip->rect().adjusted(-slop, -slop, slop, slop).contains(position))
    return -1;

  QRect rect;
  int gap = 0;
  for (; gap < ui.tabs->count(); ++gap) {
    if (top) {
      rect = ui.horizontal->tabRect(gap).translated(ui.horizontal->pos());
    } else {
      auto *item = qobject_cast<Page *>(ui.tabs->widget(gap));
      auto *tile = item ? ui.tiles.value(item->pageId()) : nullptr;
      if (!tile)
        return -1;
      rect = QRect(tile->mapTo(strip, QPoint()), tile->size());
    }
    const auto delta = position - rect.center();
    const int distance = top ? (rtl ? -delta.x() : delta.x()) : delta.y();
    if (distance < 0 || (distance == 0 && (from < 0 || gap <= from)))
      break;
  }
  if (from >= 0 && (gap == from || gap == from + 1))
    return gap;
  const bool end = gap == ui.tabs->count();
  // Raise the line above the floating tab, including when they overlap.
  marker->setParent(this);
  if (top) {
    const int x = end != rtl ? rect.right() + 1 : rect.left();
    marker->setGeometry(qBound(0, x - 2, strip->width() - 4), rect.y(), 4,
                        rect.height());
  } else {
    const int y = end ? rect.bottom() + 1 : rect.top();
    marker->setGeometry(rect.x(), qBound(0, y - 2, strip->height() - 4),
                        rect.width(), 4);
  }
  marker->move(strip->mapTo(this, marker->pos()));
  marker->raise();
  marker->show();
  return gap;
}

void Window::scrollTabDrag() {
  auto &drag = reflected.wrapped_object().drag;
  if (!drag.target)
    return clearTabTarget();
  auto &ui = drag.target->reflected.wrapped_object();
  auto *strip = tabStrip(ui);
  if (!strip || !strip->isVisible())
    return clearTabTarget();
  const auto pos = drag.position;
  if (strip == ui.strip) {
    const int x = pos.x() - ui.horizontal->x();
    for (auto *button : ui.horizontal->findChildren<QToolButton *>()) {
      if (!button->isVisible() || !button->isEnabled())
        continue;
      if ((button->arrowType() == Qt::LeftArrow && x < 28) ||
          (button->arrowType() == Qt::RightArrow &&
           x > ui.horizontal->width() - 48)) {
        button->click();
        break;
      }
    }
  } else {
    auto *bar = ui.scroll->verticalScrollBar();
    const int y = pos.y();
    if (y < 32 || y > strip->height() - 32)
      bar->setValue(bar->value() + (y < 32 ? -10 : 10));
  }
  drag.target->tabInsertion(drag.page, pos);
}

void Window::updateTabDrag(QPoint global, bool release) {
  auto &ui = reflected.wrapped_object();
  auto &drag = ui.drag;
  const auto local = mapFromGlobal(global);
  drag.ghost->move(local - drag.hotspot - QPoint(0, 6));
  Window *target = this;
  if (wayland()) {
    if (!release && !rect().contains(local) && canTransferTo(nullptr)) {
      // Keep the implicit mouse grab when there is nowhere to dock.
      // This also permits tearing off over the desktop in a single window.
      for (auto *widget : QApplication::topLevelWidgets()) {
        auto *other = qobject_cast<Window *>(widget);
        if (other && other != this && other->isVisible() &&
            !other->isMinimized() && canTransferTo(other) &&
            other->acceptsPage(*drag.page) &&
            tabStrip(other->reflected.wrapped_object())) {
          startNativeDrag();
          return;
        }
      }
    }
  } else {
    auto *hit = QApplication::topLevelAt(global);
    target = hit ? qobject_cast<Window *>(hit) : this;
  }
  if (target != drag.target)
    clearTabTarget();

  int gap = -1;
  if (target && (target == this ||
                 (canTransferTo(target) && target->acceptsPage(*drag.page)))) {
    auto &dest = target->reflected.wrapped_object();
    if (auto *strip = tabStrip(dest)) {
      drag.position = strip->mapFromGlobal(global);
      gap = target->tabInsertion(drag.page, drag.position);
      if (gap >= 0) {
        drag.target = target;
        const bool horizontal = strip == dest.strip;
        const int pos = horizontal ? drag.position.x() - dest.horizontal->x()
                                   : drag.position.y();
        const int end =
            horizontal ? dest.horizontal->width() - 48 : strip->height() - 32;
        if (pos >= 32 && pos <= end)
          drag.edge->stop();
        else if (!drag.edge->isActive())
          drag.edge->start(horizontal ? 180 : 20);
      }
    }
  }
  if (gap < 0)
    clearTabTarget();
  if (release)
    finishTabDrag(target, gap, global);
}

void Window::finishTabDrag(Window *target, int gap, QPoint global) {
  auto &ui = reflected.wrapped_object();
  auto &drag = ui.drag;
  const auto id = drag.page->pageId();
  const int from = ui.tabs->indexOf(drag.page);
  cancelPageDrag();
  if (from < 0)
    return;
  if (gap >= 0 && target == this) {
    const int to = gap > from ? gap - 1 : gap;
    if (to != from)
      reflected.onTabMoved(from, to);
  } else if (gap >= 0) {
    transferPage(id, target, gap, global);
  } else if (target == this && canTransferTo(nullptr)) {
    transferPage(id, nullptr, 0, global);
  }
}

// Wayland has no global top-level hit test. Once outside the source, let
// the compositor route the drag. IgnoreAction also covers Escape.
void Window::startNativeDrag() {
  auto &drag = reflected.wrapped_object().drag;
  clearTabTarget();
  drag.native = true;
  drag.ghost->hide();
  auto *operation = new QDrag(this);
  auto *mime = new QMimeData;
  mime->setData(tabMime, {});
  operation->setMimeData(mime);
  operation->setPixmap(drag.ghost->pixmap());
  operation->setHotSpot(drag.hotspot);
  QPointer<Window> guard(this);
  operation->exec(Qt::MoveAction);
  if (guard) {
    drag.native = false;
    cancelPageDrag();
  }
}

bool Window::filterNativeDrop(QWidget *strip, QEvent *event) {
  const auto type = event->type();
  if (type == QEvent::DragLeave) {
    auto &ui = reflected.wrapped_object();
    ui.drag.marker->hide();
    ui.drag.marker->setParent(ui.scroll->viewport());
    return false;
  }
  if (type != QEvent::DragEnter && type != QEvent::DragMove &&
      type != QEvent::Drop)
    return false;
  auto *drop = static_cast<QDropEvent *>(event);
  auto *source = qobject_cast<Window *>(drop->source());
  if (!source || !drop->mimeData()->hasFormat(tabMime) ||
      strip != tabStrip(reflected.wrapped_object()))
    return false;
  auto &drag = source->reflected.wrapped_object().drag;
  if (!drag.native || !drag.page || !source->canTransferTo(this) ||
      !acceptsPage(*drag.page))
    return false;
  const int gap = tabInsertion(drag.page, drop->position().toPoint());
  if (gap < 0)
    return false;
  drag.target = this;
  drop->acceptProposedAction();
  if (type == QEvent::Drop)
    source->finishTabDrag(this, gap, {});
  return true;
}
} // namespace lyra::desktop

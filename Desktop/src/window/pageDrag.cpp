#include "pageButton.hpp"
#include "tabPreview.hpp"
#include "window.hpp"
#include <QApplication>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QScroller>
#include <QShortcut>
#include <QStyleHints>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolTip>
#include <QTouchEvent>

namespace lyra::desktop {
namespace {
using State = PageDrag::State;

int edgeStep(const PageDrag &drag, const QWidget *viewport) {
  if (!viewport->rect().contains(drag.position) ||
      (drag.position - drag.origin).manhattanLength() <
          QApplication::startDragDistance())
    return 0;
  constexpr int margin = 32;
  const int y = drag.position.y();
  if (y < margin)
    return -1 - (margin - y) / 3;
  if (y >= viewport->height() - margin)
    return 1 + (y + margin - viewport->height()) / 3;
  return 0;
}
} // namespace

void Window::setupPageDrag() {
  auto &ui = reflected.wrapped_object();
  auto &drag = ui.drag;
  auto *viewport = ui.scroll->viewport();
  // Feed QScroller ourselves so it and long-press reordering never claim
  // the same touch sequence.
  viewport->setAttribute(Qt::WA_AcceptTouchEvents);
  viewport->installEventFilter(this);
  drag.hold = new QTimer(this);
  drag.hold->setSingleShot(true);
  drag.hold->setTimerType(Qt::PreciseTimer);
  connect(drag.hold, &QTimer::timeout, this,
          [this] { reflected.onDragStarted(); });
  drag.edge = new QTimer(this);
  drag.edge->setInterval(20);
  connect(drag.edge, &QTimer::timeout, this,
          [this] { reflected.onDragScroll(); });
  drag.ghost = new QLabel(viewport);
  drag.ghost->setObjectName("draggedPage");
  drag.ghost->setScaledContents(true);
  drag.ghost->setStyleSheet("background: palette(base); border: 2px solid "
                            "#6175e6; border-radius: 10px;");
  drag.marker = new QFrame(viewport);
  drag.marker->setObjectName("pageInsertion");
  drag.marker->setStyleSheet("background: #6175e6; border-radius: 2px;");
  for (auto *overlay : {static_cast<QFrame *>(drag.ghost), drag.marker}) {
    overlay->setAttribute(Qt::WA_TransparentForMouseEvents);
    overlay->hide();
  }
}

void Window::cancelPageDrag() {
  auto &ui = reflected.wrapped_object();
  auto &drag = ui.drag;
  if (drag.state == State::Idle)
    return;
  drag.hold->stop();
  clearTabTarget();
  drag.edge->setInterval(20);
  drag.ghost->hide();
  drag.ghost->clear();
  drag.ghost->setParent(ui.scroll->viewport());
  if (drag.page && !drag.pressed)
    ui.horizontal->unsetCursor();
  drag.page.clear();
  drag.marker->hide();
  if (drag.state == State::Dragging && drag.pressed) {
    drag.pressed->setCursor(Qt::PointingHandCursor);
    drag.pressed->setGraphicsEffect(nullptr);
  }
  drag.pressed.clear();
  drag.state = State::Idle;
  ui.dismiss->setEnabled(ui.picking);
  QScroller::scroller(ui.scroll->viewport())->stop();
}

void WindowElements::onDragStarted() {
  auto *tile = dynamic_cast<PageButton *>(drag.pressed.data());
  if (drag.state != State::Pressed || (!drag.page && (!tile || !tile->page())))
    return;
  drag.state = State::Dragging;
  drag.hold->stop();
  QScroller::scroller(scroll->viewport())->stop();
  dismiss->setEnabled(true);
  if (drag.page) {
    drag.ghost->setParent(window);
    if (tile) {
      drag.ghost->setPixmap(tile->grab());
      tile->setCursor(Qt::ClosedHandCursor);
    } else {
      const auto rect = horizontal->tabRect(tabs->indexOf(drag.page));
      drag.ghost->setPixmap(horizontal->grab(rect));
      horizontal->setCursor(Qt::ClosedHandCursor);
    }
    drag.ghost->resize(drag.ghost->pixmap().deviceIndependentSize().toSize());
    drag.ghost->raise();
    drag.ghost->show();
    return;
  }
  tile->setCursor(Qt::ClosedHandCursor);
  const qreal scale = picking ? 0.76 : 0.92;
  drag.hotspot = tile->mapFrom(scroll->viewport(), drag.origin) * scale;
  drag.ghost->setPixmap(tile->grab());
  drag.ghost->resize(tile->size() * scale);
  auto *fade = new QGraphicsOpacityEffect(tile);
  fade->setOpacity(0.35);
  tile->setGraphicsEffect(fade);
  drag.ghost->raise();
  drag.ghost->show();
  drag.marker->raise();
  window->updatePageDrag();
}

void WindowElements::onDragScroll() {
  if (drag.page) {
    window->scrollTabDrag();
    return;
  }
  auto *bar = scroll->verticalScrollBar();
  bar->setValue(bar->value() + edgeStep(drag, scroll->viewport()));
  window->updatePageDrag();
}

// The grid stays in its original order until release. This keeps hit testing
// stable when crossing rows, and cancellation needs no order rollback.
int Window::updatePageDrag() {
  auto &ui = reflected.wrapped_object();
  auto &drag = ui.drag;
  auto *tile = dynamic_cast<PageButton *>(drag.pressed.data());
  if (!tile || !tile->page() || ui.columns <= 0)
    return -1;
  auto *viewport = ui.scroll->viewport();
  const auto pos = drag.position;
  const QPoint topLeft = pos - drag.hotspot - QPoint(0, ui.picking ? 16 : 4);
  drag.ghost->move(
      qBound(0, topLeft.x(), qMax(0, viewport->width() - drag.ghost->width())),
      qBound(0, topLeft.y(),
             qMax(0, viewport->height() - drag.ghost->height())));
  if (!edgeStep(drag, viewport))
    drag.edge->stop();
  else if (!drag.edge->isActive())
    drag.edge->start();
  if (!viewport->rect().contains(pos)) {
    drag.marker->hide();
    return -1;
  }

  const auto local = ui.scroll->widget()->mapFrom(viewport, pos);
  const auto cell = ui.grid->cellRect(0, 0);
  const int gap = ui.grid->spacing();
  const int column =
      qBound(0, (local.x() + gap / 2) / (cell.width() + gap), ui.columns - 1);
  const int row = qMax(0, (local.y() + gap / 2) / (cell.height() + gap));
  const int index = qMin(row * ui.columns + column, ui.tabs->count() - 1);
  const int from = ui.tabs->indexOf(tile->page());
  if (index == from || index < 0) {
    drag.marker->hide();
    return -1;
  }
  auto dest = ui.grid->cellRect(index / ui.columns, index % ui.columns);
  dest.moveTopLeft(ui.scroll->widget()->mapTo(viewport, dest.topLeft()));
  const bool after = index > from;
  constexpr int thickness = 4;
  const int offset = (gap - thickness) / 2;
  if (ui.picking) {
    const int x =
        after ? dest.right() + 1 + offset : dest.left() - gap + offset;
    drag.marker->setGeometry(qBound(0, x, viewport->width() - thickness),
                             dest.top(), thickness, dest.height());
  } else {
    const int y =
        after ? dest.bottom() + 1 + offset : dest.top() - gap + offset;
    drag.marker->setGeometry(dest.left(),
                             qBound(0, y, viewport->height() - thickness),
                             dest.width(), thickness);
  }
  drag.marker->show();
  return index;
}

bool Window::filterPageDrag(PageButton *tile, QEvent *event) {
  auto &ui = reflected.wrapped_object();
  auto &drag = ui.drag;
  auto *viewport = ui.scroll->viewport();
  const auto type = event->type();
  if (type == QEvent::TouchCancel || type == QEvent::WindowDeactivate ||
      (!tile && type == QEvent::Resize) || type == QEvent::UngrabMouse ||
      type == QEvent::Hide) {
    if (!drag.native && (!tile || tile == drag.pressed))
      cancelPageDrag();
    return false;
  }

  const bool touch = type == QEvent::TouchBegin ||
                     type == QEvent::TouchUpdate || type == QEvent::TouchEnd;
  const bool start = type == QEvent::MouseButtonPress ||
                     type == QEvent::MouseButtonDblClick ||
                     type == QEvent::TouchBegin;
  const bool end =
      type == QEvent::MouseButtonRelease || type == QEvent::TouchEnd;
  QPoint pos;
  if (touch) {
    auto *input = static_cast<QTouchEvent *>(event);
    if (input->pointCount() != 1) {
      cancelPageDrag();
      return true;
    }
    pos = viewport->mapFromGlobal(input->point(0).globalPosition().toPoint());
  } else {
    if (!ui.picking || !tile || (!start && !end && type != QEvent::MouseMove))
      return false;
    auto *mouse = static_cast<QMouseEvent *>(event);
    if ((start || end) && mouse->button() != Qt::LeftButton)
      return false;
    pos = tile->mapTo(viewport, mouse->position().toPoint());
  }
  auto *scroller = QScroller::scroller(viewport);
  if (start) {
    cancelPageDrag();
    ui.preview->hide();
    QToolTip::hideText();
    auto *button =
        touch ? qobject_cast<QAbstractButton *>(viewport->childAt(pos)) : tile;
    drag.touch = touch;
    drag.pressed = button;
    drag.position = pos;
    drag.origin = pos;
    drag.state = State::Pressed;
    const bool fling = scroller->state() == QScroller::Scrolling;
    scroller->handleInput(QScroller::InputPress, pos);
    if (fling) {
      drag.state = State::Scrolling;
      return true;
    }
    if (dynamic_cast<PageButton *>(button))
      drag.hold->start(QApplication::styleHints()->mousePressAndHoldInterval());
    return true;
  }
  if (drag.state == State::Idle || drag.touch != touch)
    return false;
  drag.position = pos;
  if (drag.state == State::Pressed && (pos - drag.origin).manhattanLength() >=
                                          QApplication::startDragDistance()) {
    drag.hold->stop();
    drag.state = State::Scrolling;
  }
  if (drag.state == State::Scrolling) {
    scroller->handleInput(end ? QScroller::InputRelease : QScroller::InputMove,
                          pos);
    if (end) {
      drag.state = State::Idle;
      drag.pressed.clear();
    }
    return true;
  }
  if (drag.state == State::Dragging) {
    const int to = updatePageDrag();
    if (end) {
      auto *source = dynamic_cast<PageButton *>(drag.pressed.data());
      const int from =
          source && source->page() ? ui.tabs->indexOf(source->page()) : -1;
      cancelPageDrag();
      if (from >= 0 && to >= 0)
        reflected.onTabMoved(from, to);
    }
  } else if (end) {
    auto button = drag.pressed;
    cancelPageDrag();
    if (button && button->rect().contains(button->mapFrom(viewport, pos)))
      button->click();
  }
  return true;
}
} // namespace lyra::desktop

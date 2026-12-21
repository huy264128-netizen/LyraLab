#include "pageButton.hpp"
#include "preferences.hpp"
#include "tabPreview.hpp"
#include "window.hpp"
#include <QActionGroup>
#include <QGridLayout>
#include <QHelpEvent>
#include <QHoverEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <algorithm>

namespace lyra::desktop {
namespace {
constexpr auto layoutKey = "window/layout";

bool mobile(WindowLayout mode) {
  return mode == WindowLayout::Mobile || mode == WindowLayout::LargeMobile;
}

QToolButton *button(QWidget *parent, const QString &name) {
  auto *item = new QToolButton(parent);
  item->setObjectName(name);
  item->setAutoRaise(true);
  item->setCursor(Qt::PointingHandCursor);
  item->setIconSize({20, 20});
  item->setFixedSize(38, 38);
  return item;
}

void describe(QToolButton *item, const QString &text) {
  item->setToolTip(text);
  item->setAccessibleName(text);
}

void flat(QLayout *layout) {
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
}
} // namespace

WindowLayout preferredWindowLayout() {
  bool ok = false;
  const int id = QSettings().value(layoutKey).toInt(&ok);
  const auto mode = static_cast<WindowLayout>(id);
  if (ok && std::ranges::contains(windowLayouts, mode))
    return mode;
#ifdef Q_OS_ANDROID
  return WindowLayout::Mobile;
#else
  return WindowLayout::Horizontal;
#endif
}

void Window::setupLayout() {
  auto &ui = reflected.wrapped_object();
  auto *root = new QWidget(this);
  setCentralWidget(root);
  ui.shell = new QGridLayout(root);
  flat(ui.shell);
  ui.shell->setRowStretch(2, 1);
  ui.shell->setColumnStretch(1, 1);
  ui.empty = new QWidget(root);
  ui.shell->addWidget(ui.empty, 2, 1);
  ui.shell->addWidget(ui.tabs, 2, 1);
  ui.tabs->tabBar()->hide();
  ui.tabs->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

  ui.newPage = new QAction(symbolIcon(Symbol::Add), tr("New page"), this);
  ui.newPage->setVisible(false);
  addAction(ui.newPage);
  auto newPageButtons = [&ui](QWidget *parent, const QString &name, int size,
                              int arrowWidth) {
    auto *group = new QWidget(parent);
    auto *pair = new QHBoxLayout(group);
    flat(pair);
    auto *plus = button(group, name);
    plus->setDefaultAction(ui.newPage);
    plus->setFixedSize(size, size);
    pair->addWidget(plus);
    auto *arrow = button(group, name + "Type");
    describe(arrow, tr("Choose page type"));
    arrow->setIcon(symbolIcon(Symbol::ChevronDown));
    arrow->setFixedSize(arrowWidth, size);
    // Anchor menus on the trailing edge of the toolbar and picker buttons.
    if (parent != ui.strip)
      arrow->setLayoutDirection(Qt::RightToLeft);
    arrow->setPopupMode(QToolButton::InstantPopup);
    arrow->setStyleSheet(R"(
      QToolButton { border: none; border-radius: 8px; padding: 0; }
      QToolButton:hover, QToolButton:focus, QToolButton:pressed { background: palette(midlight); }
      QToolButton::menu-indicator { image: none; }
    )");
    arrow->hide();
    ui.pageTypeButtons.append(arrow);
    pair->addWidget(arrow);
    return group;
  };
  ui.strip = new QWidget(root);
  auto *row = new QHBoxLayout(ui.strip);
  row->setContentsMargins(8, 6, 8, 0);
  row->setSpacing(4);
  ui.preview = new TabPreview(this);
  ui.horizontal = new QTabBar(ui.strip);
  ui.horizontal->setAttribute(Qt::WA_Hover);
  ui.horizontal->installEventFilter(this);
  ui.horizontal->setObjectName("horizontalTabs");
  ui.horizontal->setDocumentMode(true);
  ui.horizontal->setDrawBase(false);
  ui.strip->setAcceptDrops(true);
  ui.strip->installEventFilter(this);
  ui.horizontal->setIconSize({16, 16});
  ui.horizontal->setElideMode(Qt::ElideRight);
  ui.horizontal->setExpanding(false);
  ui.horizontal->setStyleSheet(R"(
    QToolButton#closeTab { border: none; border-radius: 11px; margin-right: 8px; }
    QToolButton#closeTab:hover, QToolButton#closeTab:focus { background: palette(midlight); }
    QTabBar::tab { min-width: 94px; max-width: 190px; padding: 8px 9px;
      border-top-left-radius: 10px; border-top-right-radius: 10px; margin-right: 3px; }
    QTabBar::tab:hover { background: palette(midlight); }
    QTabBar::tab:selected { background: palette(base); }
  )");
  row->addWidget(ui.horizontal);
  auto *plus = newPageButtons(ui.strip, "newTab", 38, 26);
  plus->hide();
  row->addWidget(plus);
  row->addStretch();
  connect(ui.horizontal, &QTabBar::currentChanged, this,
          [this](int index) { reflected.onTabSelected(index); });
  connect(ui.horizontal, &QTabBar::tabMoved, this,
          [this](int from, int to) { reflected.onTabMoved(from, to); });
  connect(ui.horizontal, &QTabBar::tabCloseRequested, this,
          [this](int index) { reflected.onCloseRequested(index); });
  ui.shell->addWidget(ui.strip, 0, 1);

  ui.controls = new QWidget(root);
  ui.controls->setObjectName("controls");
  ui.controls->setStyleSheet(R"(
    QWidget#controls { background: palette(base); }
    QToolBar { background: transparent; border: none; padding: 0; spacing: 4px; }
    QToolButton { border: none; border-radius: 8px; padding: 7px; }
    QToolButton:hover, QToolButton:focus { background: palette(midlight); }
    QToolButton::menu-indicator { image: none; }
    QToolButton#pageCount { border: 2px solid palette(text); font-weight: bold;
      padding: 0; margin: 6px; }
    QLineEdit, QLabel#pageCaption { background: palette(window); border-radius: 17px;
      border: 2px solid transparent; padding: 0 10px; }
    QLineEdit:focus { border-color: #7487ec; background: palette(base); }
    QLineEdit:read-only, QLabel#pageCaption {
      background: palette(alternate-base); color: palette(placeholder-text);
      padding-left: 36px;
    }
  )");
  ui.buttons = new QGridLayout(ui.controls);
  ui.buttons->setSpacing(4);
  ui.navigation = new QToolBar(ui.controls);
  ui.navigation->setMovable(false);
  ui.caption = new QLabel(ui.controls);
  ui.caption->setObjectName("pageCaption");
  ui.caption->setTextFormat(Qt::PlainText);
  ui.caption->setIndent(2);
  ui.caption->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  ui.address = new QLineEdit(ui.controls);
  ui.address->setAccessibleName(tr("Address"));
  ui.address->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  ui.addressIcon = new QLabel(ui.controls);
  ui.addressIcon->setObjectName("addressIcon");
  ui.addressIcon->setAttribute(Qt::WA_TransparentForMouseEvents);
  ui.addressIcon->setContentsMargins(12, 0, 0, 0);
  ui.addressIcon->hide();
  ui.add = newPageButtons(ui.controls, "newPage", 44, 32);
  ui.pageCount = button(ui.controls, "pageCount");
  describe(ui.pageCount, tr("Show open pages"));
  connect(ui.pageCount, &QToolButton::clicked, this,
          [this] { showPagePicker(true); });
  ui.menu = button(ui.controls, "layoutMenu");
  ui.menu->setPopupMode(QToolButton::InstantPopup);
  ui.menu->setIcon(symbolIcon(Symbol::Menu));
  describe(ui.menu, tr("Page layout"));
  auto *menu = new QMenu(ui.menu);
  ui.menu->setMenu(menu);
  ui.layouts = new QActionGroup(this);
  menu->addSection(tr("Page layout"));
  for (auto mode : windowLayouts) {
    auto *action = menu->addAction(layoutIcon(mode), layoutName(mode));
    action->setCheckable(true);
    action->setData(static_cast<int>(mode));
    ui.layouts->addAction(action);
    connect(action, &QAction::triggered, this,
            [this, mode] { setWindowLayout(mode); });
  }

  ui.switcher = new QWidget(root);
  ui.switcher->setObjectName("pageSwitcher");
  auto *panel = new QVBoxLayout(ui.switcher);
  panel->setContentsMargins(8, 4, 8, 8);
  panel->setSpacing(4);
  auto *header = new QHBoxLayout;
  header->setSpacing(4);
  ui.heading = new QLabel(ui.switcher);
  ui.heading->setMinimumHeight(44);
  ui.heading->setIndent(12);
  ui.heading->setStyleSheet("font-weight: bold;");
  header->addWidget(ui.heading, 1);
  auto *create = newPageButtons(ui.switcher, "newFromPicker", 44, 36);
  create->hide();
  connect(ui.newPage, &QAction::visibleChanged, this, [plus, create, &ui] {
    plus->setVisible(ui.newPage->isVisible());
    create->setVisible(ui.newPage->isVisible());
  });
  header->addWidget(create);
  ui.done = button(ui.switcher, "dismissPicker");
  ui.done->setIcon(symbolIcon(Symbol::Close));
  describe(ui.done, tr("Return to page"));
  header->addWidget(ui.done);
  panel->addLayout(header);
  ui.scroll = new QScrollArea(ui.switcher);
  ui.scroll->setFrameShape(QFrame::NoFrame);
  ui.scroll->setWidgetResizable(true);
  ui.scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto *items = new QWidget;
  ui.grid = new QGridLayout(items);
  flat(ui.grid);
  ui.grid->setAlignment(Qt::AlignTop);
  ui.scroll->setWidget(items);
  ui.scroll->viewport()->setAcceptDrops(true);
  setupPageDrag();
  panel->addWidget(ui.scroll, 1);
  connect(ui.done, &QToolButton::clicked, this,
          [this] { showPagePicker(false); });
  ui.dismiss = new QShortcut(QKeySequence(Qt::Key_Escape), this);
#ifdef Q_OS_ANDROID
  ui.dismiss->setKeys(
      {QKeySequence(Qt::Key_Escape), QKeySequence(Qt::Key_Back)});
#endif
  connect(ui.dismiss, &QShortcut::activated, this, [this] {
    if (reflected.wrapped_object().drag.state != PageDrag::State::Idle)
      cancelPageDrag();
    else
      showPagePicker(false);
  });
  arrange();
}

QWidget *Window::emptyView() const { return reflected.wrapped_object().empty; }
QAction *Window::newPageAction() const {
  return reflected.wrapped_object().newPage;
}
void Window::addMenuAction(QAction *action) {
  auto *button = reflected.wrapped_object().menu;
  describe(button, tr("Main menu"));
  button->menu()->addSeparator();
  button->menu()->addAction(action);
  addAction(action);
}

void Window::setNewPageMenu(QMenu *menu) {
  for (auto *button : reflected.wrapped_object().pageTypeButtons) {
    button->setMenu(menu);
    button->setVisible(menu && !menu->isEmpty());
  }
}

void WindowElements::setWindowLayout(WindowLayout value) {
  if (closing || !std::ranges::contains(windowLayouts, value))
    return;
  QSettings().setValue(layoutKey, static_cast<int>(value));
  columns = 0;
  mode = value;
  picking = false;
  window->arrange();
  // Apply the new minimum size before a caller resizes the window.
  window->centralWidget()->layout()->activate();
  window->layout()->activate();
  emit window->windowLayoutChanged(mode);
}

void WindowElements::captureCurrentPage() {
  if (closing || picking)
    return;
  if (auto *page = window->currentPage())
    page->captureThumbnail();
}

void WindowElements::showPagePicker(bool visible) {
  if (closing || !mobile(mode) || picking == visible || pages.isEmpty())
    return;
  columns = 0;
  if (visible)
    window->reflected.captureCurrentPage();
  picking = visible;
  window->arrange();
  if (!visible)
    pageCount->setFocus();
}

bool WindowElements::onTabHover(Page *page, QRect anchor) {
  preview->hide();
  if (closing || mobile(mode) || !page || page->thumbnail().isNull() ||
      !preferences().tabPreviews())
    return false; // Keep Qt's title tooltip until the first snapshot.
  QToolTip::hideText();
  preview->showFor(page, anchor, mode == WindowLayout::Vertical);
  return true;
}

bool Window::eventFilter(QObject *watched, QEvent *event) {
  auto &ui = reflected.wrapped_object();
  auto *tile = dynamic_cast<PageButton *>(watched);
  if ((watched == ui.strip ||
       (ui.scroll && watched == ui.scroll->viewport())) &&
      filterNativeDrop(static_cast<QWidget *>(watched), event))
    return true;
  if ((watched == ui.horizontal || (tile && !ui.picking)) &&
      filterTabDrag(static_cast<QWidget *>(watched), event))
    return true;
  if ((tile || (ui.scroll && watched == ui.scroll->viewport())) &&
      filterPageDrag(tile, event))
    return true;
  if (watched != ui.horizontal && !tile)
    return QMainWindow::eventFilter(watched, event);

  auto *target = static_cast<QWidget *>(watched);
  switch (event->type()) {
  case QEvent::ToolTip: {
    if (ui.drag.state != PageDrag::State::Idle)
      return true;
    if (mobile(ui.mode))
      break;
    const auto pos = static_cast<QHelpEvent *>(event)->pos();
    Page *page = nullptr;
    QRect rect;
    if (tile) {
      page = tile->page();
      rect = tile->rect();
    } else {
      const int index = ui.horizontal->tabAt(pos);
      if (index < 0)
        break;
      page = qobject_cast<Page *>(ui.tabs->widget(index));
      rect = ui.horizontal->tabRect(index);
    }
    if (reflected.onTabHover(
            page, QRect(target->mapToGlobal(rect.topLeft()), rect.size())))
      return true;
    break;
  }
  case QEvent::HoverMove:
    if (ui.preview->isVisible() &&
        !ui.preview->anchorContains(target->mapToGlobal(
            static_cast<QHoverEvent *>(event)->position().toPoint())))
      ui.preview->hide();
    break;
  case QEvent::Leave:
  case QEvent::Hide:
  case QEvent::Move:
  case QEvent::Resize:
  case QEvent::Wheel:
  case QEvent::MouseButtonPress:
  case QEvent::WindowDeactivate:
    ui.preview->hide();
    break;
  default:
    break;
  }
  return QMainWindow::eventFilter(watched, event);
}

void WindowElements::onTabSelected(int index) {
  if (auto *page = qobject_cast<Page *>(tabs->widget(index)))
    window->activatePage(page->pageId());
}

void WindowElements::onTabMoved(int from, int to) {
  QScopedValueRollback moving(reordering, true);
  tabs->tabBar()->moveTab(from, to);
}

// The tab widget remains the sole owner and source of tab order. Only the
// controls around it move. Hiding it also hides native WebView surfaces.
void Window::arrange() {
  cancelPageDrag();
  auto &ui = reflected.wrapped_object();
  const bool phone = ui.mode == WindowLayout::Mobile;
  const bool side = ui.mode == WindowLayout::Vertical;
  const bool top = ui.mode == WindowLayout::Horizontal;
  const bool empty = ui.pages.isEmpty();
  ui.empty->setVisible(empty);
  ui.strip->setVisible(!empty && top);
  ui.controls->setVisible(!empty && !ui.picking);
  ui.tabs->setVisible(!empty && !ui.picking);
  ui.pageCount->setVisible(mobile(ui.mode));
  const int size = mobile(ui.mode) ? 44 : 40;
  for (auto *control : {ui.menu, ui.done, ui.pageCount})
    control->setFixedSize(size, size);
  ui.address->setMinimumHeight(size);
  ui.caption->setMinimumHeight(size);
  ui.grid->setSpacing(side ? 4 : 8);
  ui.add->setVisible(mobile(ui.mode) && ui.newPage->isVisible());
  ui.switcher->setVisible(!empty && (side || ui.picking));
  ui.done->setVisible(ui.picking);
  ui.dismiss->setEnabled(ui.picking);
  ui.switcher->setMaximumWidth(side ? 228 : QWIDGETSIZE_MAX);
  ui.switcher->setMinimumWidth(side ? 208 : 0);
  for (auto *action : ui.layouts->actions())
    action->setChecked(action->data().toInt() == static_cast<int>(ui.mode));

  ui.shell->addWidget(ui.controls, phone ? 3 : 1, 1);
  ui.shell->addWidget(ui.switcher, 1, 0, 3, side ? 1 : 2);
  ui.buttons->addWidget(ui.navigation, 1, 0);
  const int field = phone ? 0 : 1;
  const int span = phone ? 5 : 1;
  ui.buttons->addWidget(ui.address, field, field, 1, span);
  ui.buttons->addWidget(ui.caption, field, field, 1, span);
  ui.buttons->addWidget(ui.addressIcon, field, field, 1, span,
                        Qt::AlignLeft | Qt::AlignVCenter);
  ui.buttons->setColumnStretch(1, 1);
  ui.buttons->setHorizontalSpacing(phone ? 0 : 4);
  ui.buttons->addWidget(ui.add, 1, 2);
  ui.buttons->addWidget(ui.pageCount, 1, 3);
  ui.buttons->addWidget(ui.menu, 1, 4);
  for (auto *action : ui.navigation->actions()) {
    auto *item =
        qobject_cast<QToolButton *>(ui.navigation->widgetForAction(action));
    if (item && item->toolButtonStyle() == Qt::ToolButtonIconOnly)
      item->setFixedSize(size, size);
  }
  ui.buttons->setContentsMargins(8, phone ? 8 : 6, 8, phone ? 4 : 6);
  refreshPages();
}

void Window::resizeEvent(QResizeEvent *event) {
  QMainWindow::resizeEvent(event);
  auto &ui = reflected.wrapped_object();
  if (ui.picking)
    arrangeTiles();
}

void Window::arrangeTiles() {
  auto &ui = reflected.wrapped_object();
  const int columns =
      ui.picking ? std::clamp(width() / 184, width() >= 320 ? 2 : 1, 6) : 1;
  if (ui.columns == columns)
    return;
  // Keep incomplete rows the same width as a full row, even with one page.
  const int count = qMax(ui.grid->columnCount(), columns);
  for (int col = 0; col < count; ++col)
    ui.grid->setColumnStretch(col, col < columns ? 1 : 0);
  ui.columns = columns;
  int i = 0;
  for (const auto id : pageIds()) {
    if (auto *tile = ui.tiles.value(id)) {
      ui.grid->addWidget(tile, i / columns, i % columns);
      ++i;
    }
  }
}

void Window::refreshTitle(Page *page, int index) {
  auto &ui = reflected.wrapped_object();
  ui.horizontal->setTabText(index, ui.tabs->tabText(index));
  ui.horizontal->setTabToolTip(index, page->pageTitle());
  if (page == currentPage())
    ui.caption->setText(page->pageTitle());
  if (auto *tile = ui.tiles.value(page->pageId())) {
    tile->sync(*page, page == currentPage(), ui.picking);
    describe(tile->closeButton(), tr("Close %1").arg(page->pageTitle()));
  }
}

void Window::refreshPages() {
  auto &ui = reflected.wrapped_object();
  ui.preview->hide();
  cancelPageDrag();
  const auto ids = pageIds();
  ui.pageCount->setText(ids.size() > 99 ? QStringLiteral("99+")
                                        : QString::number(ids.size()));
  ui.heading->setText(tr("Pages  ·  %1").arg(ids.size()));
  QSignalBlocker block(ui.horizontal);
  while (ui.horizontal->count() > ui.tabs->count())
    ui.horizontal->removeTab(ui.horizontal->count() - 1);
  for (int i = 0; i < ui.tabs->count(); ++i) {
    if (i == ui.horizontal->count()) {
      ui.horizontal->addTab(ui.tabs->tabText(i));
      auto *close = button(ui.horizontal, "closeTab");
      close->setFixedSize(30, 22);
      close->setIconSize({15, 15});
      close->setIcon(symbolIcon(Symbol::Close));
      describe(close, tr("Close page"));
      ui.horizontal->setTabButton(i, QTabBar::RightSide, close);
      connect(close, &QToolButton::clicked, this, [this, close] {
        auto *bar = reflected.wrapped_object().horizontal;
        reflected.onCloseRequested(bar->tabAt(close->geometry().center()));
      });
    }
    if (auto *page = qobject_cast<Page *>(ui.tabs->widget(i))) {
      ui.horizontal->setTabIcon(i, ui.tabs->tabIcon(i));
      refreshTitle(page, i);
    }
  }
  ui.horizontal->setCurrentIndex(ui.tabs->currentIndex());
  for (auto id : ui.tiles.keys()) {
    if (!findPage(id)) {
      auto *tile = ui.tiles.take(id);
      ui.columns = 0;
      ui.grid->removeWidget(tile);
      tile->hide();
      tile->deleteLater();
    }
  }
  if (ui.switcher->isHidden())
    return;
  for (const auto id : ids) {
    auto *page = findPage(id);
    if (!page)
      continue;
    auto *&tile = ui.tiles[id];
    if (!tile) {
      ui.columns = 0;
      tile = new PageButton(page, ui.scroll->widget());
      tile->setIcon(ui.tabs->tabIcon(ui.tabs->indexOf(page)));
      tile->installEventFilter(this);
      connect(tile->closeButton(), &QToolButton::clicked, this, [this, id] {
        if (auto *page = findPage(id))
          reflected.onCloseRequested(tabWidget()->indexOf(page));
      });
      connect(tile, &QAbstractButton::clicked, this,
              [this, id] { activatePage(id); });
      refreshTitle(page, ui.tabs->indexOf(page));
    }
    if (!ui.reordering && page == currentPage())
      QTimer::singleShot(0, tile, [this, tile] {
        auto &ui = reflected.wrapped_object();
        if (tile->isVisible())
          ui.scroll->ensureWidgetVisible(tile);
      });
  }
  arrangeTiles();
}
} // namespace lyra::desktop

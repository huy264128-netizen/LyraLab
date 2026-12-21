#pragma once

#include "layout.hpp"
#include "page/page.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <memory>
#include <vector>

class QAbstractButton;
class QActionGroup;
class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QMenu;
class QScrollArea;
class QShortcut;
class QTabBar;
class QToolButton;
class QTabWidget;
class QToolBar;

namespace lyra::desktop {

using WindowId = std::uint64_t;
class Window;
class PageButton;
class TabPreview;

struct PageDrag {
  enum class State { Idle, Pressed, Scrolling, Dragging };
  State state = State::Idle;
  QPointer<QAbstractButton> pressed;
  QPointer<Page> page;
  QPointer<Window> target;
  bool native = false;
  QPoint origin;
  QPoint position;
  QPoint hotspot;
  bool touch = false;
  QTimer *hold = nullptr;
  QTimer *edge = nullptr;
  QLabel *ghost = nullptr;
  QFrame *marker = nullptr;
};

struct WindowElements {
  Window *window = nullptr;
  QTabWidget *tabs = nullptr;
  QGridLayout *shell = nullptr;
  QWidget *empty = nullptr;
  QWidget *strip = nullptr;
  QTabBar *horizontal = nullptr;
  TabPreview *preview = nullptr;
  QWidget *controls = nullptr;
  QGridLayout *buttons = nullptr;
  QLabel *caption = nullptr;
  QLabel *addressIcon = nullptr;
  QToolButton *pageCount = nullptr;
  QToolButton *menu = nullptr;
  QWidget *add = nullptr;
  QList<QToolButton *> pageTypeButtons;
  QAction *newPage = nullptr;
  QActionGroup *layouts = nullptr;
  QWidget *switcher = nullptr;
  QScrollArea *scroll = nullptr;
  QGridLayout *grid = nullptr;
  QLabel *heading = nullptr;
  QToolButton *done = nullptr;
  QShortcut *dismiss = nullptr;
  QHash<PageId, PageButton *> tiles;
  PageDrag drag;
  bool reordering = false;
  int columns = 0;
  WindowLayout mode = WindowLayout::Horizontal;
  bool picking = false;
  QToolBar *navigation = nullptr;
  QLineEdit *address = nullptr;
  QHash<PageId, Page *> pages;
  bool closing = false;

  PageId addPage(std::unique_ptr<Page> page);
  PageId createPage(PageType type);
  bool activatePage(PageId id);
  bool closePage(PageId id);
  void setWindowLayout(WindowLayout mode);
  void showPagePicker(bool visible);
  void captureCurrentPage();
  bool onTabHover(Page *page, QRect anchor);
  void onTabSelected(int index);
  void onTabMoved(int from, int to);
  void onDragStarted();
  void onDragScroll();
  void onCloseRequested(int index);
  void onPageDestroyed(PageId id);
  void onCurrentChanged();
  void onUriSubmitted();
  void syncPage(Page *page);
  void syncPageIcon(Page *page);
};

using ReflectedWindowElements = maotl::reflectable<WindowElements>;

class Window : public QMainWindow {
  Q_OBJECT
public:
  explicit Window(WindowLayout initialLayout = preferredWindowLayout());
  ~Window() override;
  bool isClosed() const { return reflected.wrapped_object().closing; }
  WindowId windowId() const noexcept { return id; }
  WindowLayout windowLayout() const { return reflected.wrapped_object().mode; }
  void setWindowLayout(WindowLayout mode) { reflected.setWindowLayout(mode); }
  bool isPagePickerVisible() const {
    return reflected.wrapped_object().picking;
  }
  void showPagePicker(bool visible) { reflected.showPagePicker(visible); }
  Page *findPage(PageId id) const;
  Page *currentPage() const;
  std::vector<PageId> pageIds() const;
  PageId addPage(std::unique_ptr<Page> page) {
    return reflected.addPage(std::move(page));
  }
  PageId createPage(PageType type) { return reflected.createPage(type); }
  bool activatePage(PageId id) { return reflected.activatePage(id); }
  bool closePage(PageId id) { return reflected.closePage(id); }

signals:
  void windowLayoutChanged(WindowLayout mode);
  void pageAdded(PageId id);
  void pageRemoved(PageId id);
  void closed();

protected:
  QWidget *emptyView() const;
  QAction *newPageAction() const;
  void setNewPageMenu(QMenu *menu);
  void addMenuAction(QAction *action);
  QTabWidget *tabWidget() const;
  QToolBar *navigationBar() const;
  QLineEdit *uriField() const;
  virtual void submitUri(const QString &text);
  virtual std::unique_ptr<Page> makePage(PageType) { return {}; }
  virtual bool acceptsPage(const Page &) const { return true; }
  virtual void pageAttached(Page *) {}
  // A null target requests a new top-level window.
  virtual bool canTransferTo(const Window *) const { return false; }
  virtual void transferPage(PageId, Window *, int, QPoint) {}
  virtual void requestCloseTab(int index);
  bool eventFilter(QObject *watched, QEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void closeEvent(QCloseEvent *event) override;

private:
  friend struct WindowElements;
  friend class WindowManagerImpl;
  void setupLayout();
  void setupPageDrag();
  bool filterPageDrag(PageButton *tile, QEvent *event);
  bool filterTabDrag(QWidget *source, QEvent *event);
  bool filterNativeDrop(QWidget *strip, QEvent *event);
  void startNativeDrag();
  void updateTabDrag(QPoint global, bool release);
  void finishTabDrag(Window *target, int gap, QPoint global);
  int tabInsertion(Page *page, QPoint position);
  void scrollTabDrag();
  void clearTabTarget();
  void cancelPageDrag();
  int updatePageDrag();
  void arrange();
  void refreshPages();
  void refreshTitle(Page *page, int index);
  void arrangeTiles();
  void selectPage(Page *page);
  void attach(Page *page, int index = -1);
  Page *take(PageId id);
  bool moveTo(PageId id, Window &target, int index);

  const WindowId id;
  ReflectedWindowElements reflected{};
};

} // namespace lyra::desktop

#pragma once

#ifndef LYRALAB_USE_WEBVIEW
#include "cdp/tools.hpp"
#endif
#include "window/window.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QUrl>

class QDialog;
class QLabel;
class QStringListModel;
class QLineEdit;
class QTabWidget;

namespace lyra::desktop::browser {

class BrowserNavigation;
class Page;

struct BrowserElements {
  Window *window = nullptr;
  BrowserNavigation *navigation = nullptr;
  QTabWidget *tabs = nullptr;
  QLineEdit *address = nullptr;
  QAction *back = nullptr;
  QAction *forward = nullptr;
  QAction *refresh = nullptr;
  QAction *options = nullptr;
  QMenu *menu = nullptr;
  QStringListModel *suggestions = nullptr;
  QPointer<QDialog> finder;
  QLineEdit *search = nullptr;
  QLabel *matches = nullptr;
  QPointer<Page> active;
  QPointer<Page> fullscreen;
  Qt::WindowStates previousState{};
  QList<QAction *> shortcuts;
  QStringList closed;
  void command(QString name);
  void onMenu();
  void onVisited(Page *page);
  void onFullscreen(Page *page, bool enabled);
  void onFind(bool backward);
  void onClosed(Page *page);

#ifndef LYRALAB_USE_WEBVIEW
  CdpTools currentCdp() const;
#endif
  void newTab(QUrl url);
  void closeTab(int index);
  void navigate(QUrl url);
  void goBack();
  void goForward();
  void reloadOrStop();
  void focusAddress();
  void syncPage(Page *page);
};

using ReflectedBrowserElements = maotl::reflectable<BrowserElements>;

class BrowserNavigation final : public QObject {
public:
  BrowserNavigation(Window &window, QToolBar *bar, QTabWidget *tabs,
                    QLineEdit *address);
  void attach(Page *page);
  void closeTab(int index) { reflected.closeTab(index); }
  void open(QUrl url) { reflected.newTab(url); }
  void submit(const QString &text);
  void focusAddress() { reflected.focusAddress(); }
#ifndef LYRALAB_USE_WEBVIEW
  CdpTools currentCdp() const { return reflected.currentCdp(); }
#endif

private:
  friend struct BrowserElements;
  void setupMenu(QToolBar *bar);
  ReflectedBrowserElements reflected{};
};

class BrowserWindow : public Window {
public:
  explicit BrowserWindow(const QList<QUrl> &urls);
#ifndef LYRALAB_USE_WEBVIEW
  CdpTools currentCdp() const { return navigation.currentCdp(); }
#endif

private:
  void requestCloseTab(int index) override { navigation.closeTab(index); }
  void submitUri(const QString &text) override { navigation.submit(text); }
  std::unique_ptr<desktop::Page> makePage(PageType type) override;
  bool acceptsPage(const desktop::Page &page) const override;
  void pageAttached(desktop::Page *page) override;
  BrowserNavigation navigation;
};

} // namespace lyra::desktop::browser

#pragma once

#include "window/window.hpp"
#include <optional>

namespace lyra {
struct GlobalContext;

namespace desktop {
class MainWindow;
class SessionButton;
class StartPage;
namespace browser {
class BrowserNavigation;
}

struct MainWindowElements {
  MainWindow *window = nullptr;
  SessionButton *sessions = nullptr;
  browser::BrowserNavigation *browser = nullptr;

  void onOpenPage(StartPage *start, PageType type, QString address);
  void onPageChanged();
  void onNewTab();
  void onTransferTab(PageId id, Window *target, int index, QPoint position);
  void onSettings();
  void onSignIn(PageId settings);
  void onCloseTab();
  void onFocusAddress();
};

using ReflectedMainWindowElements = maotl::reflectable<MainWindowElements>;

class MainWindow final : public Window {
public:
  explicit MainWindow(GlobalContext &global,
                      std::optional<PageType> initial = PageType::Start,
                      WindowLayout layout = preferredWindowLayout());

private:
  friend struct MainWindowElements;
  std::unique_ptr<Page> makePage(PageType type) override;
  bool acceptsPage(const Page &page) const override;
  void pageAttached(Page *page) override;
  bool canTransferTo(const Window *target) const override;
  void transferPage(PageId id, Window *target, int index,
                    QPoint position) override;
  void submitUri(const QString &text) override;
  void requestCloseTab(int index) override;

  GlobalContext &global;
  ReflectedMainWindowElements reflected{};
};

} // namespace desktop
} // namespace lyra

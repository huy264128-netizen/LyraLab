#pragma once

#include "agent/agent.hpp"
#include "window/window.hpp"
#include <unordered_map>

namespace lyra::desktop {

// Window owns its pages. This index only routes IDs and records agent access.
class WindowManagerImpl {
public:
  WindowId createWindow();
  WindowId addWindow(std::unique_ptr<Window> window);
  std::vector<WindowId> windowIds() const;
  Window *findWindow(WindowId id) const;
  bool activateWindow(WindowId id);
  bool closeWindow(WindowId id);

  Window *windowOf(PageId id) const;
  Page *findPage(PageId id) const;
  PageId createPage(WindowId window, PageType type);
  bool activatePage(PageId id);
  bool movePage(PageId id, WindowId target);
  bool movePageAt(PageId id, WindowId target, int index);
  bool closePage(PageId id);

  Agent *holder(PageId id) const;
  Page *findHeldPage(PageId id, const Agent &agent) const;
  // Expires on release, even if the same agent later reacquires this page.
  std::weak_ptr<const void> pageLease(PageId id, const Agent &agent) const;
  bool acquire(PageId id, Agent &agent);
  bool release(PageId id, Agent &agent);
  void revoke(PageId id);
  void releaseAll(Agent &agent);
  PageTypeMask typesFor(const Agent &agent) const;

private:
  struct Holding {
    Agent &agent;
    PageType type;
  };
  struct Entry {
    WindowId owner;
    std::shared_ptr<Holding> holding;
  };
  static void dropHolding(Entry &entry);
  std::unordered_map<PageId, Entry> entries;
  std::unordered_map<WindowId, std::unique_ptr<Window>> windows;
  // Disconnect before owned windows and their Qt children are destroyed.
  QObject lifetime;
};

using WindowManager = maotl::reflectable<WindowManagerImpl, "WindowManager">;
} // namespace lyra::desktop

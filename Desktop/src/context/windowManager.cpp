#include "windowManager.hpp"
#include "session/session.hpp"

#include <algorithm>
#include <bit>
#include <utility>

namespace lyra::desktop {

WindowId WindowManagerImpl::createWindow() {
  return addWindow(std::make_unique<Window>());
}

WindowId WindowManagerImpl::addWindow(std::unique_ptr<Window> window) {
  if (!window || window->parentWidget() || window->isClosed())
    return 0;
  const auto id = window->windowId();
  auto *view = window.get();
  windows.emplace(id, std::move(window));
  const auto index = [this, view, id](PageId page) {
    if (view->findPage(page))
      entries[page].owner = id;
  };
  for (const auto page : view->pageIds())
    index(page);
  QObject::connect(view, &Window::pageAdded, &lifetime, index);
  QObject::connect(view, &Window::pageRemoved, &lifetime, [this](PageId page) {
    revoke(page);
    entries.erase(page);
  });
  QObject::connect(view, &Window::closed, view, &QObject::deleteLater);
  QObject::connect(view, &QObject::destroyed, &lifetime, [this, id] {
    // Qt may destroy a window directly, without delivering a close event.
    auto node = windows.extract(id);
    node.mapped().release();
    std::erase_if(entries, [this, id](const auto &item) {
      if (item.second.owner != id)
        return false;
      revoke(item.first);
      return true;
    });
  });
  return id;
}

std::vector<WindowId> WindowManagerImpl::windowIds() const {
  std::vector<WindowId> ids;
  ids.reserve(windows.size());
  for (const auto &[id, window] : windows)
    if (!window->isClosed())
      ids.push_back(id);
  std::ranges::sort(ids);
  return ids;
}

Window *WindowManagerImpl::findWindow(WindowId id) const {
  const auto it = windows.find(id);
  if (it == windows.end() || it->second->isClosed())
    return nullptr;
  return it->second.get();
}

bool WindowManagerImpl::activateWindow(WindowId id) {
  auto *window = findWindow(id);
  if (!window)
    return false;
  if (window->isMinimized())
    window->showNormal();
  else
    window->show();
  window->raise();
  window->activateWindow();
  return true;
}

bool WindowManagerImpl::closeWindow(WindowId id) {
  auto *window = findWindow(id);
  return window && window->close();
}

Window *WindowManagerImpl::windowOf(PageId id) const {
  const auto it = entries.find(id);
  return it == entries.end() ? nullptr : findWindow(it->second.owner);
}

Page *WindowManagerImpl::findPage(PageId id) const {
  auto *window = windowOf(id);
  return window ? window->findPage(id) : nullptr;
}

PageId WindowManagerImpl::createPage(WindowId id, PageType type) {
  auto *window = findWindow(id);
  return window ? window->createPage(type) : 0;
}

bool WindowManagerImpl::activatePage(PageId id) {
  auto *window = windowOf(id);
  return window && window->activatePage(id) &&
         activateWindow(window->windowId());
}

bool WindowManagerImpl::movePage(PageId id, WindowId target) {
  return movePageAt(id, target, -1);
}

bool WindowManagerImpl::movePageAt(PageId id, WindowId target, int index) {
  auto *from = windowOf(id);
  auto *to = findWindow(target);
  return from && to && from->moveTo(id, *to, index);
}

bool WindowManagerImpl::closePage(PageId id) {
  auto *window = windowOf(id);
  return window && window->closePage(id);
}

Page *WindowManagerImpl::findHeldPage(PageId id, const Agent &agent) const {
  return holder(id) == &agent ? findPage(id) : nullptr;
}

Agent *WindowManagerImpl::holder(PageId id) const {
  const auto it = entries.find(id);
  return it == entries.end() || !it->second.holding
             ? nullptr
             : &it->second.holding->agent;
}

std::weak_ptr<const void>
WindowManagerImpl::pageLease(PageId id, const Agent &agent) const {
  if (holder(id) != &agent)
    return {};
  return entries.at(id).holding;
}

bool WindowManagerImpl::acquire(PageId id, Agent &agent) {
  auto it = entries.find(id);
  auto *page = findPage(id);
  if (it == entries.end() || !page || page->isAuthorization() ||
      &agent.owningSession().global().windows.wrapped_object() != this)
    return false;
  auto &entry = it->second;
  if (entry.holding)
    return &entry.holding->agent == &agent;
  const auto type = page->pageType();
  auto holding = std::make_shared<Holding>(agent, type);
  auto &state = agent.wrapped_object();
  state.usingPages.push_back(id);
  entry.holding = std::move(holding);
  ++state.heldTypeCounts[std::countr_zero(std::to_underlying(type))];
  state.heldTypes |= type;
  return true;
}

bool WindowManagerImpl::release(PageId id, Agent &agent) {
  if (holder(id) != &agent)
    return false;
  revoke(id);
  return true;
}

void WindowManagerImpl::dropHolding(Entry &entry) {
  auto &state = entry.holding->agent.wrapped_object();
  const auto type = entry.holding->type;
  if (--state.heldTypeCounts[std::countr_zero(std::to_underlying(type))] == 0)
    state.heldTypes.setFlag(type, false);
  entry.holding.reset();
}

void WindowManagerImpl::revoke(PageId id) {
  auto it = entries.find(id);
  if (it == entries.end() || !it->second.holding)
    return;
  std::erase(it->second.holding->agent.wrapped_object().usingPages, id);
  dropHolding(it->second);
}

void WindowManagerImpl::releaseAll(Agent &agent) {
  // Session teardown must not call back into the session being destroyed.
  std::erase_if(agent.wrapped_object().usingPages, [&](PageId id) {
    auto it = entries.find(id);
    if (it == entries.end() || !it->second.holding ||
        &it->second.holding->agent != &agent)
      return false;
    dropHolding(it->second);
    return true;
  });
}

PageTypeMask WindowManagerImpl::typesFor(const Agent &agent) const {
  if (&agent.owningSessionView().global().windows.wrapped_object() != this)
    return {};
  return agent.wrapped_object().heldTypes;
}

} // namespace lyra::desktop

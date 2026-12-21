#include "page/page.hpp"

#include <QApplication>
#include <QTabWidget>
#include <type_traits>

using namespace lyra::desktop;

namespace {
class ChatView final : public TypedPage<PageType::Chat> {};
class WebView final : public TypedPage<PageType::Web> {};

static_assert(std::is_abstract_v<Page>);
static_assert(ChatView::type == PageType::Chat);
static_assert(WebView::type == PageType::Web);
} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QTabWidget left, right;
  ChatView chat;
  const auto id = chat.pageId();
  if (id == 0)
    return 1;

  left.addTab(&chat, "Chat");
  left.removeTab(0);
  right.addTab(&chat, "Chat");
  const auto *page = qobject_cast<Page *>(right.currentWidget());
  if (page != &chat || page->pageId() != id ||
      page->pageType() != ChatView::type)
    return 2;

  PageId closed;
  {
    WebView web;
    closed = web.pageId();
    if (closed <= id || web.pageType() != WebView::type)
      return 3;
  }
  ChatView other;
  return other.pageId() > closed ? 0 : 4;
}

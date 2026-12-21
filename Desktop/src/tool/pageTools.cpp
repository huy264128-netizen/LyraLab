#include "tool/pageTools.hpp"
#include "tool/toolContext.hpp"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <algorithm>
#include <initializer_list>
#include <stdexcept>

namespace tools::page {
namespace {
using namespace lyra::desktop;
using lyra::ToolContext;
using lyra::ToolOutputCallback;

QString typeName(PageType type) {
  switch (type) {
  case PageType::Settings:
    return QStringLiteral("settings");
  case PageType::Start:
    return QStringLiteral("start");
  case PageType::Web:
    return QStringLiteral("web");
  case PageType::Chat:
    return QStringLiteral("chat");
  case PageType::Word:
    return QStringLiteral("word");
  case PageType::Spreadsheet:
    return QStringLiteral("spreadsheet");
  case PageType::Presentation:
    return QStringLiteral("presentation");
  case PageType::Pdf:
    return QStringLiteral("pdf");
  }
  throw std::invalid_argument("Unknown page type");
}

PageType parseType(const QJsonValue &value) {
  for (auto type :
       {PageType::Web, PageType::Chat, PageType::Word, PageType::Spreadsheet,
        PageType::Presentation, PageType::Pdf})
    if (value.toString() == typeName(type))
      return type;
  throw std::invalid_argument("Unsupported page type");
}

QString modeName(PageUriMode mode) {
  switch (mode) {
  case PageUriMode::Editable:
    return QStringLiteral("editable");
  case PageUriMode::ReadOnly:
    return QStringLiteral("read_only");
  case PageUriMode::Hidden:
    return QStringLiteral("hidden");
  }
  throw std::invalid_argument("Unknown URI mode");
}

QJsonObject describe(ToolContext &context, PageId id) {
  auto &windows = context.global().windows;
  auto *window = windows.windowOf(id);
  auto *page = window ? window->findPage(id) : nullptr;
  if (!page)
    throw std::invalid_argument("Page not found");
  const auto *holder = windows.holder(id);
  const auto *ownership = !holder                    ? "free"
                          : holder == &context.agent ? "self"
                                                     : "other";
  QJsonObject info{{"page_id", qint64(id)},
                   {"window_id", qint64(window->windowId())},
                   {"title", page->pageTitle()},
                   {"type", typeName(page->pageType())},
                   {"uri_mode", modeName(page->pageUriMode())},
                   {"holder", ownership}};
  if (page->pageUriMode() != PageUriMode::Hidden)
    info["uri"] =
        page->displayUri().toString(QUrl::FullyEncoded | QUrl::RemovePassword);
  return info;
}

std::uint64_t readId(const QJsonObject &args, const char *key) {
  const auto id = args.value(key).toInteger();
  if (id <= 0)
    throw std::invalid_argument(std::string(key) +
                                " must be a positive integer");
  return static_cast<std::uint64_t>(id);
}

enum class Access { Discovery, Holder };

void invoke(const ToolCall &call, const ToolOutputCallback &output,
            ToolContext &context, std::initializer_list<const char *> fields,
            auto operation, Access access = Access::Holder) {
  ToolResult result;
  try {
    const auto *app = QCoreApplication::instance();
    if (!app || QThread::currentThread() != app->thread())
      throw std::logic_error("Page tools require the GUI thread");
    // A pinned tool may outlive the Agent's last page in the same round.
    if (access == Access::Holder && context.agent.heldPageIds().empty())
      throw std::invalid_argument("This agent no longer holds any pages");
    const auto doc = QJsonDocument::fromJson(
        call.arguments.empty() ? QByteArray("{}")
                               : QByteArray::fromStdString(call.arguments));
    if (!doc.isObject())
      throw std::invalid_argument("Expected a JSON object");
    const auto args = doc.object();
    for (auto it = args.begin(); it != args.end(); ++it)
      if (!std::ranges::contains(fields, it.key()))
        throw std::invalid_argument("Unexpected page tool argument");
    const auto json = operation(args, context.global().windows);
    result.content.push_back(
        {QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString()});
  } catch (const std::exception &error) {
    result.isError = true;
    result.content.push_back({std::string(error.what())});
  }
  output(std::move(result));
}

PageId createPage(ToolContext &context, const QJsonObject &args) {
  auto &global = context.global();
  auto &windows = global.windows;
  const auto type = parseType(args.value("type"));
  if (args.contains("window_id"))
    return windows.createPage(readId(args, "window_id"), type);
  for (auto window : windows.windowIds())
    if (const auto id = windows.createPage(window, type))
      return id;
  if (!global.makePageWindow)
    return 0;
  auto window = global.makePageWindow(type);
  if (!window || !window->currentPage() ||
      window->currentPage()->pageType() != type)
    return 0;
  const auto id = window->currentPage()->pageId();
  const auto owner = windows.addWindow(std::move(window));
  if (!owner)
    return 0;
  windows.activateWindow(owner);
  return id;
}

void listPages(Access access, const ToolCall &call,
               const ToolOutputCallback &output, ToolContext &context) {
  invoke(
      call, output, context, {},
      [&](const QJsonObject &, WindowManager &windows) {
        QJsonArray pages;
        for (auto id : windows.windowIds())
          if (auto *window = windows.findWindow(id))
            for (auto page : window->pageIds())
              pages.append(describe(context, page));
        return QJsonObject{{"pages", pages}};
      },
      access);
}

void lockPage(Access access, const ToolCall &call,
              const ToolOutputCallback &output, ToolContext &context) {
  invoke(
      call, output, context, {"page_id"},
      [&](const QJsonObject &args, WindowManager &windows) {
        const auto id = readId(args, "page_id");
        if (!windows.acquire(id, context.agent))
          throw std::invalid_argument(
              "Page not found, protected or held by another agent");
        return describe(context, id);
      },
      access);
}

} // namespace

void getPageInfos(ToolCall call, ToolOutputCallback output,
                  ToolContext &context) {
  listPages(Access::Discovery, call, output, context);
}

void getPage(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  lockPage(Access::Discovery, call, output, context);
}

void pageList(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  listPages(Access::Holder, call, output, context);
}

void pageAcquire(ToolCall call, ToolOutputCallback output,
                 ToolContext &context) {
  lockPage(Access::Holder, call, output, context);
}

void pageInfo(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  invoke(call, output, context, {"page_id"},
         [&](const QJsonObject &args, WindowManager &) {
           return describe(context, readId(args, "page_id"));
         });
}

void pageCreate(ToolCall call, ToolOutputCallback output,
                ToolContext &context) {
  invoke(call, output, context, {"type", "window_id"},
         [&](const QJsonObject &args, WindowManager &windows) {
           const auto id = createPage(context, args);
           if (!id)
             throw std::invalid_argument(
                 "No compatible window for this page type");
           if (!windows.acquire(id, context.agent))
             throw std::runtime_error(
                 "Created page is no longer available to acquire");
           return describe(context, id);
         });
}

void pageRelease(ToolCall call, ToolOutputCallback output,
                 ToolContext &context) {
  invoke(call, output, context, {"page_id"},
         [&](const QJsonObject &args, WindowManager &windows) {
           const auto id = readId(args, "page_id");
           if (!windows.release(id, context.agent))
             throw std::invalid_argument("You do not hold this page");
           return QJsonObject{{"page_id", qint64(id)}, {"released", true}};
         });
}

void pageClose(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  invoke(call, output, context, {"page_id"},
         [&](const QJsonObject &args, WindowManager &windows) {
           const auto id = readId(args, "page_id");
           if (!windows.findHeldPage(id, context.agent) ||
               !windows.closePage(id))
             throw std::invalid_argument(
                 "Cannot close this page. Check your ownership");
           return QJsonObject{{"page_id", qint64(id)}, {"closed", true}};
         });
}

void pageSetUri(ToolCall call, ToolOutputCallback output,
                ToolContext &context) {
  invoke(call, output, context, {"page_id", "uri"},
         [&](const QJsonObject &args, WindowManager &windows) {
           const auto id = readId(args, "page_id");
           auto *page = windows.findHeldPage(id, context.agent);
           if (!page)
             throw std::invalid_argument("You do not hold this page");
           if (page->pageUriMode() != PageUriMode::Editable)
             throw std::invalid_argument("Page URI is not editable");
           const auto uri = args.value("uri").toString().trimmed();
           if (uri.isEmpty() ||
               !page->requestPageUri(QUrl(uri, QUrl::StrictMode)))
             throw std::invalid_argument("Page rejected this URI");
           return describe(context, id);
         });
}

} // namespace tools::page

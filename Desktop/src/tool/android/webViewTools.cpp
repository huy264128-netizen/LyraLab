#ifdef LYRALAB_USE_WEBVIEW
#include "tool/android/webViewTools.hpp"
#include "browser/android/webViewPage.hpp"
#include "tool/browserImage.hpp"
#include "tool/toolContext.hpp"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QThread>
#include <cmath>

namespace tools::webview {
namespace {
using namespace lyra::desktop;
using browser::WebViewAction;
using lyra::ToolContext;
using lyra::ToolOutputCallback;

ToolResult failure(std::string message) {
  return {.content = {{std::move(message)}}, .isError = true};
}

bool validArguments(WebViewAction action, const QJsonObject &args) {
  auto nonempty = [&](const char *name) {
    return !args.value(name).toString().isEmpty();
  };
  auto number = [&](const char *name) {
    auto value = args.value(name);
    return value.isDouble() && std::isfinite(value.toDouble());
  };
  switch (action) {
  case WebViewAction::Navigate:
    return args.size() == 1 && nonempty("url");
  case WebViewAction::Wait: {
    const auto condition = args.value("condition").toString();
    if (condition == "stable")
      return args.size() == 1;
    return args.size() == 2 && nonempty("selector") &&
           QStringList{"present", "absent", "visible", "hidden", "enabled"}
               .contains(condition);
  }
  case WebViewAction::Element: {
    if (!nonempty("selector"))
      return false;
    const auto op = args.value("action");
    if (op == "fill" || op == "select")
      return args.size() == 3 && args.value("text").isString();
    if (op == "check")
      return args.size() == 3 && args.value("checked").isBool();
    return args.size() == 2 && (op == "click" || op == "submit");
  }
  case WebViewAction::Extract: {
    const auto op = args.value("action");
    return (op == "links" || op == "table" || op == "read") &&
           (args.size() == 1 || (args.size() == 2 && nonempty("selector")));
  }
  case WebViewAction::Snapshot:
  case WebViewAction::Read:
    if (args.isEmpty())
      return true;
    [[fallthrough]];
  case WebViewAction::Query:
  case WebViewAction::Click:
    return args.size() == 1 && nonempty("selector");
  case WebViewAction::Fill:
    return args.size() == 2 && nonempty("selector") &&
           args.value("text").isString();
  case WebViewAction::Scroll:
    return args.size() == 2 && number("delta_x") && number("delta_y");
  default:
    return args.isEmpty();
  }
}

void dispatch(WebViewAction action, const ToolCall &call,
              ToolOutputCallback output, ToolContext &context) {
  auto *app = QCoreApplication::instance();
  if (!app || QThread::currentThread() != app->thread())
    return output(failure("WebView tools require the GUI thread"));
  auto args = QJsonDocument::fromJson(QByteArray::fromStdString(call.arguments))
                  .object();
  const auto id = args.take("page_id").toInteger();
  if (id <= 0 || !validArguments(action, args))
    return output(failure("Invalid WebView tool arguments"));
  auto &windows = context.global().windows;
  auto *page = qobject_cast<browser::WebViewPage *>(
      windows.findHeldPage(id, context.agent));
  if (!page)
    return output(failure("Expected a WebView page held by this agent"));
  const auto lease = windows.pageLease(id, context.agent);
  std::optional<ResourceManager> store;
  if (action == WebViewAction::Screenshot)
    store.emplace(context.resources());
  page->execute(action, std::move(args), lease,
                [lease, store, owner = QPointer(&context.agent.notifications()),
                 output = std::move(output)](browser::WebViewResult result) {
                  ToolResult reply;
                  try {
                    if (lease.expired())
                      reply = failure("Page access revoked");
                    else if (!result)
                      reply = failure(std::move(result.error()));
                    else if (store) {
                      auto png = QByteArray::fromBase64(
                          result->value("data").toString().toLatin1());
                      if (!png.startsWith("\x89PNG\r\n\x1a\n"))
                        throw std::runtime_error("Invalid image");
                      importBrowserImage(
                          png, *store, owner,
                          [lease] { return !lease.expired(); }, output);
                      return;
                    } else
                      reply.content.push_back(
                          {QJsonDocument(*result)
                               .toJson(QJsonDocument::Compact)
                               .toStdString()});
                  } catch (...) {
                    reply = failure("WebView result conversion failed");
                  }
                  output(std::move(reply));
                });
}
} // namespace

void state(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::State, call, std::move(output), context);
}

void navigate(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Navigate, call, std::move(output), context);
}

void back(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Back, call, std::move(output), context);
}

void forward(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Forward, call, std::move(output), context);
}

void reload(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Reload, call, std::move(output), context);
}

void stop(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Stop, call, std::move(output), context);
}

void read(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Read, call, std::move(output), context);
}

void query(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Query, call, std::move(output), context);
}

void click(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Click, call, std::move(output), context);
}

void fill(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Fill, call, std::move(output), context);
}

void scroll(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Scroll, call, std::move(output), context);
}

void snapshot(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Snapshot, call, std::move(output), context);
}
void element(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Element, call, std::move(output), context);
}
void extract(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Extract, call, std::move(output), context);
}
void wait(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(WebViewAction::Wait, call, std::move(output), context);
}
#ifdef Q_OS_ANDROID
void screenshot(ToolCall call, ToolOutputCallback output,
                ToolContext &context) {
  dispatch(WebViewAction::Screenshot, call, std::move(output), context);
}
#endif
} // namespace tools::webview
#endif

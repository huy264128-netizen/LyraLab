#include "tool/webTools.hpp"

#if defined(LYRALAB_HAS_BROWSER) && !defined(LYRALAB_USE_WEBVIEW)
#include "browser/cdp/tools.hpp"
#include "browser/page.hpp"
#include "tool/toolContext.hpp"

#include "tool/browserImage.hpp"
#include <QBuffer>
#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPainter>
#include <QThread>
#include <cmath>
#include <stdexcept>
#include <tuple>

namespace tools::web {
namespace {
using namespace lyra::desktop;
using browser::CdpCallback;
using browser::CdpResult;
using browser::CdpTools;
using lyra::ToolContext;
using lyra::ToolOutputCallback;

ToolResult failure(std::string message) {
  return {.content = {{std::move(message)}}, .isError = true};
}

void importScreenshot(const QJsonObject &result, ResourceManager store,
                      QPointer<AgentNotifications> owner,
                      browser::CdpGuard allowed, ToolOutputCallback output) {
  auto png = QByteArray::fromBase64(result.value("data").toString().toLatin1(),
                                    QByteArray::AbortOnBase64DecodingErrors);
  if (!png.startsWith("\x89PNG\r\n\x1a\n"))
    throw std::runtime_error("Invalid CDP screenshot");
  if (result.contains("items")) {
    auto image = QImage::fromData(png, "PNG");
    if (image.isNull())
      throw std::runtime_error("Screenshot decoding failed");
    QPainter pen(&image);
    const double scale =
        image.width() / std::max(1., result.value("viewport").toDouble());
    for (const auto &item : result.value("items").toArray()) {
      const auto obj = item.toObject();
      const int id = obj["id"].toInt();
      const auto x = obj["x"].toDouble() * scale,
                 y = obj["y"].toDouble() * scale;
      if (x < 0 || y < 0 || x >= image.width() || y >= image.height())
        continue;
      QRect box(int(x), int(y), 30, 20);
      pen.fillRect(box, QColor("#2543a8"));
      pen.setPen(Qt::white);
      pen.drawText(box, Qt::AlignCenter, QString::number(id));
    }
    pen.end();
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly | QIODevice::Truncate);
    if (!image.save(&buffer, "PNG"))
      throw std::runtime_error("Screenshot encoding failed");
  }
  importBrowserImage(png, store, owner, allowed, output);
}

CdpCallback replyTo(ToolContext &context, ToolOutputCallback output,
                    browser::CdpGuard allowed, bool screenshot) {
  std::optional<ResourceManager> store;
  if (screenshot)
    store.emplace(context.resources());
  return [output, allowed, store,
          owner = QPointer(&context.agent.notifications())](CdpResult result) {
    ToolResult reply;
    try {
      if (!owner || !allowed())
        reply = failure("Page access revoked");
      else if (!result)
        reply = failure(std::move(result.error()));
      else if (store) {
        importScreenshot(*result, *store, owner, allowed, output);
        return;
      } else {
        reply.content.push_back({QJsonDocument(*result)
                                     .toJson(QJsonDocument::Compact)
                                     .toStdString()});
      }
    } catch (const std::exception &error) {
      reply = failure(error.what());
    } catch (...) {
      reply = failure("Web tool callback failed");
    }
    output(std::move(reply));
  };
}

int positiveId(QJsonValue value) {
  const auto id = value.toInt();
  if (id <= 0)
    throw std::invalid_argument("Expected a positive integer ID");
  return id;
}

double number(QJsonValue value) {
  if (!value.isDouble() || !std::isfinite(value.toDouble()))
    throw std::invalid_argument("Expected a finite coordinate or wheel delta");
  return value.toDouble();
}

bool ignoreCache(QJsonValue value) {
  if (!value.isUndefined() && !value.isBool())
    throw std::invalid_argument("ignore_cache must be boolean");
  return value.toBool();
}

std::string text(QJsonValue value) {
  if (value.toString().isEmpty())
    throw std::invalid_argument("Expected a non-empty string");
  return value.toString().toStdString();
}

template <typename T> struct Field {
  const char *name;
  T (*read)(QJsonValue);
};

// Each registered function binds a specific reflected proxy. The model never
// supplies a CDP method, channel or endpoint.
template <typename Method, typename... Args>
void dispatch(const ToolCall &call, const ToolOutputCallback &output,
              ToolContext &context, Method method, Field<Args>... fields) {
  try {
    auto *app = QCoreApplication::instance();
    if (!app || QThread::currentThread() != app->thread())
      throw std::logic_error("Web tools require the GUI thread");
    const auto doc =
        QJsonDocument::fromJson(QByteArray::fromStdString(call.arguments));
    if (!doc.isObject())
      throw std::invalid_argument("Expected a JSON object");
    const auto args = doc.object();
    for (auto it = args.begin(); it != args.end(); ++it)
      if (it.key() != "page_id" && ((it.key() != fields.name) && ...))
        throw std::invalid_argument("Unexpected web tool argument");
    const auto id = args.value("page_id").toInteger();
    if (id <= 0)
      throw std::invalid_argument("page_id must be a positive integer");
    auto &windows = context.global().windows;
    auto *page =
        qobject_cast<browser::Page *>(windows.findHeldPage(id, context.agent));
    if (!page)
      throw std::invalid_argument("Expected a web page held by this agent");
    auto allowed = [lease = windows.pageLease(id, context.agent)] {
      return !lease.expired();
    };
    auto argsTuple = std::make_tuple(fields.read(args.value(fields.name))...);
    constexpr bool screenshot =
        std::same_as<Method, decltype(&CdpTools::captureScreenshot)>;
    auto action = [page, method, argsTuple = std::move(argsTuple)](
                      browser::CdpGuard valid, CdpCallback done) mutable {
      CdpTools cdp{
          browser::CdpToolsImpl(&page->cdpChannel(), std::move(valid))};
      std::apply(
          [&](auto &&...values) {
            (cdp.*method)(std::move(values)..., std::move(done));
          },
          std::move(argsTuple));
    };
    page->controllerQueue.enqueue(
        std::move(action), allowed,
        replyTo(context, output, allowed, screenshot));
  } catch (const std::exception &error) {
    output(failure(error.what()));
  } catch (...) {
    output(failure("Web tool dispatch failed"));
  }
}
enum class Operation {
  State,
  Wait,
  Snapshot,
  Extract,
  Element,
  Pointer,
  Keyboard,
  Capture,
  Upload
};

// Enforce the same small JSON schema vocabulary as the declarations, also for
// direct calls (a provider may skip validation).
QJsonObject parseOptions(const ToolCall &call, lyra::StaticString schema) {
  auto args = QJsonDocument::fromJson(QByteArray::fromStdString(call.arguments))
                  .object();
  const auto spec =
      QJsonDocument::fromJson(QByteArray::fromRawData(schema.data, schema.size))
          .object();
  const auto properties = spec["properties"].toObject();
  for (auto key : spec["required"].toArray())
    if (!args.contains(key.toString()))
      throw std::invalid_argument("Missing " + key.toString().toStdString());
  for (auto it = args.cbegin(); it != args.cend(); ++it) {
    auto rule = properties[it.key()].toObject();
    const auto type = rule["type"].toString();
    auto value = it.value();
    bool ok = false;
    if (type == "integer")
      ok = value.isDouble() &&
           value.toInteger(-1) >= rule["minimum"].toInteger() &&
           value.toInteger() <=
               rule["maximum"].toInteger(std::numeric_limits<qint64>::max());
    if (type == "number")
      ok = value.isDouble() && std::isfinite(value.toDouble());
    if (type == "boolean")
      ok = value.isBool();
    if (type == "string")
      ok = value.isString() &&
           value.toString().size() >= rule["minLength"].toInt() &&
           (!rule.contains("enum") || rule["enum"].toArray().contains(value));
    if (!ok)
      throw std::invalid_argument("Invalid " + it.key().toStdString());
  }
  return args;
}

void validate(Operation op, QJsonObject &args) {
  const auto action = args.value("action").toString();
  auto require = [&](const char *field) {
    if (!args.contains(field))
      throw std::invalid_argument(std::string("Missing ") + field);
  };
  if (op == Operation::Wait) {
    args["action"] = "wait";
    auto condition = args.value("condition");
    if (condition == "url")
      require("url");
    else if (condition != "ready" && condition != "stable")
      require("selector");
    if (condition == "text")
      require("text");
  } else if (op == Operation::Snapshot)
    args["action"] = "snapshot";
  else if (op == Operation::Element) {
    if (action == "select" || action == "fill")
      require("text");
    if (action == "check")
      require("checked");
  } else if (op == Operation::Pointer &&
             (action == "drag" || action == "swipe")) {
    require("end_x");
    require("end_y");
  } else if (op == Operation::Capture) {
    const bool rectangle = args.contains("x") || args.contains("y") ||
                           args.contains("width") || args.contains("height");
    if (rectangle) {
      require("x");
      require("y");
      require("width");
      require("height");
    }
    if (int(rectangle) + int(args.contains("selector")) +
            int(args.value("annotate").toBool()) >
        1)
      throw std::invalid_argument("Choose one capture mode");
    args.remove("annotate");
  }
}

void extended(const ToolCall &call, const ToolOutputCallback &output,
              ToolContext &context, Operation op, lyra::StaticString schema) {
  try {
    auto *app = QCoreApplication::instance();
    if (!app || QThread::currentThread() != app->thread())
      throw std::logic_error("Web tools require GUI thread");
    auto args = parseOptions(call, schema);
    const auto id = args.take("page_id").toInteger();
    auto &windows = context.global().windows;
    auto *page =
        qobject_cast<browser::Page *>(windows.findHeldPage(id, context.agent));
    if (!page)
      throw std::invalid_argument("Expected a held web page");
    auto lease = windows.pageLease(id, context.agent);
    auto allowed = [lease] { return !lease.expired(); };
    auto reply = replyTo(context, output, allowed, op == Operation::Capture);
    if (op == Operation::State) {
      auto state = page->state(args.value("after").toInteger());
      state["automation_available"] = page->automationAvailable();
      return reply(state);
    }
    const bool annotate = args.value("annotate").toBool();
    validate(op, args);
    QString path;
    if (op == Operation::Upload) {
      positiveId(args.value("node_id"));
      const auto source = context.resources().getResource(
          QUuid(args.value("resource_id").toString()));
      const auto local = source.localFilePath();
      if (!local)
        throw std::invalid_argument("Expected a local imported resource");
      path = QFileInfo(*local).absoluteFilePath();
      if (!QFileInfo(path).isFile())
        throw std::invalid_argument("File unavailable");
    }
    page->controllerQueue.enqueue(
        [page, op, args, path, annotate, lease](browser::CdpGuard valid,
                                                CdpCallback done) {
          CdpTools cdp{browser::CdpToolsImpl(&page->cdpChannel(), valid)};
          if (args.contains("document") &&
              args.value("document").toInteger() != qint64(page->document))
            return done(
                std::unexpected("Document changed; locate the target again"));
          if (op == Operation::Keyboard)
            return cdp.keyboard(args, std::move(done));
          if (op == Operation::Pointer)
            return cdp.gesture(args, std::move(done));
          if (op == Operation::Capture) {
            if (!annotate)
              return cdp.capture(args, std::move(done));
            return cdp.inspectPage(
                QJsonObject{{"action", "snapshot"}},
                [cdp, done](CdpResult snapshot) mutable {
                  if (!snapshot)
                    return done(std::unexpected(snapshot.error()));
                  cdp.captureScreenshot([snapshot, done](CdpResult image) {
                    if (image) {
                      image->insert("items", snapshot->value("items"));
                      image->insert("viewport", snapshot->value("viewport"));
                    }
                    done(std::move(image));
                  });
                });
          }
          if (op == Operation::Upload) {
            QPointer target(page);
            auto url = page->pageUri();
            auto generation = page->document;
            QMessageBox ask(QMessageBox::Question, QObject::tr("Upload file"),
                            QObject::tr("Attach %1 to the file input on %2?")
                                .arg(QFileInfo(path).fileName(), url.host()),
                            QMessageBox::Yes | QMessageBox::No, page);
            ask.setTextFormat(Qt::PlainText);
            ask.setDefaultButton(QMessageBox::No);
            if (!browser::isWebAddress(url) || ask.exec() != QMessageBox::Yes ||
                !target || !valid() || target->document != generation ||
                target->pageUri() != url)
              return done(
                  std::unexpected("Upload declined or document changed"));
            return cdp.setFiles(args.value("node_id").toInt(), path,
                                std::move(done));
          }
          if (op == Operation::Snapshot) {
            auto doc = page->document;
            return cdp.inspectPage(args, [self = QPointer(page), doc, valid,
                                          lease, args, done](CdpResult result) {
              if (!self || !valid() || self->document != doc)
                return done(
                    std::unexpected("Document changed or access revoked"));
              if (result) {
                result->insert("document", qint64(doc));
                self->updateSnapshot(*result, lease,
                                     args.value("changes").toBool(),
                                     args.value("selector").toString());
              }
              done(std::move(result));
            });
          }
          cdp.inspectPage(args, std::move(done));
        },
        allowed, std::move(reply));
  } catch (const std::exception &e) {
    output(failure(e.what()));
  }
}
} // namespace

void navigate(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(call, output, context, &CdpTools::navigate, Field{"url", text});
}

void reload(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(call, output, context, &CdpTools::reload,
           Field{"ignore_cache", ignoreCache});
}

void stopLoading(ToolCall call, ToolOutputCallback output,
                 ToolContext &context) {
  dispatch(call, output, context, &CdpTools::stopLoading);
}

void getNavigationHistory(ToolCall call, ToolOutputCallback output,
                          ToolContext &context) {
  dispatch(call, output, context, &CdpTools::getNavigationHistory);
}

void navigateToHistoryEntry(ToolCall call, ToolOutputCallback output,
                            ToolContext &context) {
  dispatch(call, output, context, &CdpTools::navigateToHistoryEntry,
           Field{"entry_id", positiveId});
}

void getLayoutMetrics(ToolCall call, ToolOutputCallback output,
                      ToolContext &context) {
  dispatch(call, output, context, &CdpTools::getLayoutMetrics);
}

void captureScreenshot(ToolCall call, ToolOutputCallback output,
                       ToolContext &context) {
  dispatch(call, output, context, &CdpTools::captureScreenshot);
}

void getDocument(ToolCall call, ToolOutputCallback output,
                 ToolContext &context) {
  dispatch(call, output, context, &CdpTools::getDocument);
}

void querySelector(ToolCall call, ToolOutputCallback output,
                   ToolContext &context) {
  dispatch(call, output, context, &CdpTools::querySelector,
           Field{"node_id", positiveId}, Field{"selector", text});
}

void querySelectorAll(ToolCall call, ToolOutputCallback output,
                      ToolContext &context) {
  dispatch(call, output, context, &CdpTools::querySelectorAll,
           Field{"node_id", positiveId}, Field{"selector", text});
}

void getOuterHTML(ToolCall call, ToolOutputCallback output,
                  ToolContext &context) {
  dispatch(call, output, context, &CdpTools::getOuterHTML,
           Field{"node_id", positiveId});
}

void getBoxModel(ToolCall call, ToolOutputCallback output,
                 ToolContext &context) {
  dispatch(call, output, context, &CdpTools::getBoxModel,
           Field{"node_id", positiveId});
}

void focus(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(call, output, context, &CdpTools::focus,
           Field{"node_id", positiveId});
}

void scrollIntoView(ToolCall call, ToolOutputCallback output,
                    ToolContext &context) {
  dispatch(call, output, context, &CdpTools::scrollIntoView,
           Field{"node_id", positiveId});
}

void getAccessibilityTree(ToolCall call, ToolOutputCallback output,
                          ToolContext &context) {
  dispatch(call, output, context, &CdpTools::getAccessibilityTree);
}

void moveMouse(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(call, output, context, &CdpTools::moveMouse, Field{"x", number},
           Field{"y", number});
}

void click(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(call, output, context, &CdpTools::click, Field{"x", number},
           Field{"y", number});
}

void scroll(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(call, output, context, &CdpTools::scroll, Field{"x", number},
           Field{"y", number}, Field{"delta_x", number},
           Field{"delta_y", number});
}

void insertText(ToolCall call, ToolOutputCallback output,
                ToolContext &context) {
  dispatch(call, output, context, &CdpTools::insertText, Field{"text", text});
}

void pressKey(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  dispatch(call, output, context, &CdpTools::pressKey, Field{"key", text});
}

void state(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  extended(call, output, context, Operation::State, stateOptions);
}
void wait(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  extended(call, output, context, Operation::Wait, waitOptions);
}
void snapshot(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  extended(call, output, context, Operation::Snapshot, snapshotOptions);
}
void extract(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  extended(call, output, context, Operation::Extract, extractOptions);
}
void element(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  extended(call, output, context, Operation::Element, elementOptions);
}
void pointer(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  extended(call, output, context, Operation::Pointer, pointerOptions);
}
void keyboard(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  extended(call, output, context, Operation::Keyboard, keyboardOptions);
}
void capture(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  extended(call, output, context, Operation::Capture, captureOptions);
}
void upload(ToolCall call, ToolOutputCallback output, ToolContext &context) {
  extended(call, output, context, Operation::Upload, uploadOptions);
}
} // namespace tools::web
#endif

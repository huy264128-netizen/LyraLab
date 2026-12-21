#include "cdp/tools.hpp"
#include "documentScript.hpp"
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QTimer>
#include <cmath>

namespace lyra::desktop::browser {
namespace {
struct Probe : std::enable_shared_from_this<Probe> {
  QPointer<CdpChannel> target;
  CdpGuard allowed;
  CdpCallback done;
  QString script;
  bool waiting;
  QDeadlineTimer deadline;
  QJsonValue stamp;
  QDeadlineTimer settling;
  void run() {
    if (!target)
      return done(std::unexpected("Browser tab closed"));
    if (allowed && !allowed())
      return done(std::unexpected("Page access revoked"));
    if (waiting && deadline.hasExpired())
      return done(std::unexpected("Wait timed out"));
    target->request(
        "Runtime.evaluate",
        {{"expression", script},
         {"returnByValue", true},
         {"silent", true},
         {"timeout",
          waiting ? std::max<qint64>(1, deadline.remainingTime()) : 5000}},
        [self = shared_from_this()](CdpResult r) {
          self->receive(std::move(r));
        },
        allowed);
  }
  void receive(CdpResult r) {
    if (!r)
      return done(std::unexpected(r.error()));
    const auto envelope = r->value("result").toObject()["value"].toObject();
    if (envelope["error"].isString())
      return done(std::unexpected(envelope["error"].toString().toStdString()));
    if (!envelope["value"].isObject())
      return done(std::unexpected("Document changed or unavailable"));
    auto value = envelope["value"].toObject();
    if (!waiting)
      return done(value);
    bool ok = value["ok"].toBool();
    if (value.contains("stamp")) {
      auto current = value.take("stamp");
      if (!ok || current != stamp) {
        stamp = current;
        settling.setRemainingTime(400);
        ok = false;
      } else
        ok = settling.hasExpired();
    }
    if (ok)
      return done(value);
    QTimer::singleShot(100, [self = shared_from_this()] { self->run(); });
  }
};
} // namespace
void CdpToolsImpl::inspectPage(QJsonObject options, CdpCallback done) {
  auto probe = std::make_shared<Probe>();
  probe->target = channel;
  probe->allowed = guard;
  probe->done = std::move(done);
  probe->script = documentScript(options);
  probe->waiting = options["action"] == "wait";
  probe->deadline.setRemainingTime(options.value("timeout_ms").toInt(5000));
  probe->run();
}

void CdpToolsImpl::capture(QJsonObject options, CdpCallback done) {
  auto clip = [target = channel, allowed = guard,
               done = std::move(done)](CdpResult r) mutable {
    if (!r)
      return done(std::unexpected(r.error()));
    auto box = r->contains("cssContentSize")
                   ? r->value("cssContentSize").toObject()
                   : *r;
    double w = box["width"].toDouble(), h = box["height"].toDouble();
    if (!(w > 0 && h > 0 && w <= 16384 && h <= 16384 && w * h <= 32000000))
      return done(std::unexpected("Invalid or oversized capture area"));
    if (!target)
      return done(std::unexpected("Browser tab closed"));
    box["scale"] = 1;
    target->request(
        "Page.captureScreenshot",
        {{"format", "png"}, {"captureBeyondViewport", true}, {"clip", box}},
        std::move(done), allowed);
  };
  if (options.contains("selector")) {
    options["action"] = "clip";
    inspectPage(options, std::move(clip));
  } else if (options.contains("width"))
    clip(options);
  else
    getLayoutMetrics(std::move(clip));
}
void CdpToolsImpl::setFiles(int id, QString path, CdpCallback done) {
  node("DOM.setFileInputFiles", id, {{"files", QJsonArray{path}}},
       std::move(done));
}
} // namespace lyra::desktop::browser

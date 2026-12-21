#include "cdp/tools.hpp"
#include <QJsonArray>
#include <QTimer>
#include <cmath>

namespace lyra::desktop::browser {

// Bind both halves of an input gesture to the same tab, even when the caller
// drops its handle or switches tabs while waiting for the first response.
void CdpToolsImpl::pair(std::string method, QJsonObject params, QString release,
                        CdpCallback done) {
  auto up = params;
  up.insert("type", release);
  up.insert("buttons", 0);
  call(method, std::move(params),
       [target = channel, guard = guard, method, up,
        done = std::move(done)](CdpResult result) mutable {
         if (!result)
           done(std::unexpected(std::move(result.error())));
         else if (!target)
           done(std::unexpected("Browser tab closed"));
         else
           target->request(std::move(method), std::move(up), std::move(done),
                           std::move(guard));
       });
}

void CdpToolsImpl::moveMouse(double x, double y, CdpCallback done) {
  call("Input.dispatchMouseEvent", {{"type", "mouseMoved"}, {"x", x}, {"y", y}},
       std::move(done));
}

void CdpToolsImpl::click(double x, double y, CdpCallback done) {
  pair("Input.dispatchMouseEvent",
       {{"type", "mousePressed"},
        {"button", "left"},
        {"clickCount", 1},
        {"buttons", 1},
        {"x", x},
        {"y", y}},
       "mouseReleased", std::move(done));
}

void CdpToolsImpl::scroll(double x, double y, double deltaX, double deltaY,
                          CdpCallback done) {
  call("Input.dispatchMouseEvent",
       {{"type", "mouseWheel"},
        {"x", x},
        {"y", y},
        {"deltaX", deltaX},
        {"deltaY", deltaY}},
       std::move(done));
}

void CdpToolsImpl::insertText(std::string text, CdpCallback done) {
  call("Input.insertText", {{"text", QString::fromStdString(text)}},
       std::move(done));
}

namespace {
struct InputSequence : std::enable_shared_from_this<InputSequence> {
  QPointer<CdpChannel> target;
  CdpGuard allowed;
  CdpCallback done;
  std::string method;
  QList<QJsonObject> events;
  int delay = 0;

  void next(CdpResult result = QJsonObject{}) {
    if (!result || events.isEmpty())
      return done(std::move(result));
    if (!target)
      return done(std::unexpected("Browser tab closed"));
    auto event = events.takeFirst();
    target->request(
        method, event,
        [self = shared_from_this()](CdpResult r) {
          if (r && self->delay && self->events.size() == 1) {
            QTimer::singleShot(self->delay, [self] { self->next(); });
          } else
            self->next(std::move(r));
        },
        allowed);
  }
};

QJsonObject keyEvent(QString key) {
  int modifiers = 0;
  while (key.size() > 1 && key.contains('+')) {
    const auto prefix = key.section('+', 0, 0).toLower();
    if (prefix == "alt")
      modifiers |= 1;
    else if (prefix == "ctrl" || prefix == "control")
      modifiers |= 2;
    else if (prefix == "meta")
      modifiers |= 4;
    else if (prefix == "shift")
      modifiers |= 8;
    else
      return {};
    key.remove(0, prefix.size() + 1);
  }
  if (key == "Space")
    key = " ";
  static const QHash<QString, int> special{
      {"Backspace", 8},  {"Tab", 9},      {"Enter", 13},
      {"Shift", 16},     {"Control", 17}, {"Alt", 18},
      {"Escape", 27},    {" ", 32},       {"PageUp", 33},
      {"PageDown", 34},  {"End", 35},     {"Home", 36},
      {"ArrowLeft", 37}, {"ArrowUp", 38}, {"ArrowRight", 39},
      {"ArrowDown", 40}, {"Insert", 45},  {"Delete", 46},
      {"Meta", 91}};
  int vk = special.value(key);
  QString code = key;
  if (key == " ")
    code = "Space";
  else if (key == "Shift" || key == "Alt" || key == "Control" || key == "Meta")
    code += "Left";
  else if (key.size() == 1 && key[0].isLetterOrNumber() &&
           key[0].unicode() < 128) {
    vk = key[0].toUpper().unicode();
    code = (key[0].isDigit() ? "Digit" : "Key") + key.toUpper();
    if (modifiers & 8)
      key = key.toUpper();
  } else if (key.startsWith('F') && key.mid(1).toInt() >= 1 &&
             key.mid(1).toInt() <= 24) {
    vk = 111 + key.mid(1).toInt();
  } else if (key.size() == 1 && !vk && key[0].isPrint()) {
    code.clear();
  } else if (!vk)
    return {};
  QJsonObject event{{"key", key},
                    {"code", code},
                    {"windowsVirtualKeyCode", vk},
                    {"modifiers", modifiers},
                    {"type", "rawKeyDown"}};
  if (!(modifiers & 7) && (key == "Enter" || key.size() == 1)) {
    event["type"] = "keyDown";
    event["text"] = key == "Enter" ? QStringLiteral("\r") : key;
    event["unmodifiedText"] = event["text"];
  }
  return event;
}
} // namespace

void CdpToolsImpl::pressKey(std::string key, CdpCallback done) {
  keyboard({{"key", QString::fromStdString(key)}}, std::move(done));
}

void CdpToolsImpl::keyboard(QJsonObject options, CdpCallback done) {
  auto down = keyEvent(options["key"].toString());
  if (down.isEmpty())
    return done(std::unexpected("Unknown key or modifier"));
  auto up = down;
  up["type"] = "keyUp";
  up.remove("text");
  up.remove("unmodifiedText");
  auto seq = std::make_shared<InputSequence>();
  seq->target = channel;
  seq->allowed = guard;
  seq->done = std::move(done);
  seq->method = "Input.dispatchKeyEvent";
  seq->delay = options["duration_ms"].toInt();
  const auto action = options.value("action").toString("press");
  if (action != "up")
    seq->events.append(down);
  if (action != "down")
    seq->events.append(up);
  seq->next();
}

void CdpToolsImpl::gesture(QJsonObject options, CdpCallback done) {
  auto seq = std::make_shared<InputSequence>();
  seq->target = channel;
  seq->allowed = guard;
  seq->done = std::move(done);
  const auto action = options["action"].toString();
  const auto button = options.value("button").toString("left");
  const auto x = options["x"].toDouble(), y = options["y"].toDouble();
  const auto endX = options["end_x"].toDouble(x),
             endY = options["end_y"].toDouble(y);
  const bool touch =
      action == "tap" || action == "long_press" || action == "swipe";
  const bool drag = action == "drag" || action == "swipe";
  seq->method = touch ? "Input.dispatchTouchEvent" : "Input.dispatchMouseEvent";
  seq->delay =
      options.value("duration_ms").toInt(action == "long_press" ? 700 : 0);
  auto add = [&](QString type, double x, double y, int count) {
    if (touch) {
      QJsonArray points;
      if (type != "touchEnd")
        points.append(QJsonObject{{"x", x}, {"y", y}, {"id", 1}});
      seq->events.append(QJsonObject{{"type", type}, {"touchPoints", points}});
    } else {
      int buttons = button == "left" ? 1 : button == "right" ? 2 : 4;
      seq->events.append(
          QJsonObject{{"type", type},
                      {"x", x},
                      {"y", y},
                      {"button", button},
                      {"buttons", type == "mouseReleased" ? 0 : buttons},
                      {"clickCount", count}});
    }
  };
  for (int click = 1; click <= (action == "double_click" ? 2 : 1); ++click) {
    if (action != "up" && action != "move")
      add(touch ? "touchStart" : "mousePressed", x, y, click);
    if (drag)
      for (int i = 1; i <= 12; ++i)
        add(touch ? "touchMove" : "mouseMoved", std::lerp(x, endX, i / 12.),
            std::lerp(y, endY, i / 12.), 0);
    if (action == "move")
      add("mouseMoved", x, y, 0);
    else if (action != "down")
      add(touch ? "touchEnd" : "mouseReleased", endX, endY, click);
  }
  seq->next();
}
} // namespace lyra::desktop::browser

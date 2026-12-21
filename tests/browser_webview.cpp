#include "browser/browserWindow.hpp"
#include "tool/toolContext.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QtWebView/QtWebView>
#include <algorithm>
#include <optional>

using namespace lyra::desktop;

namespace {
using Reply = std::shared_ptr<std::optional<ToolResult>>;

bool waitFor(auto ready) {
  QElapsedTimer timer;
  timer.start();
  while (!ready() && timer.elapsed() < 5000) {
    QCoreApplication::processEvents();
    QThread::msleep(5);
  }
  return ready();
}

QJsonObject result(const Reply &reply) {
  if (!waitFor([&] { return reply->has_value(); }))
    throw std::runtime_error("WebView callback timed out");
  const auto &response = reply->value();
  const auto &text = std::get<std::string>(response.content.front().data);
  if (response.isError)
    throw std::runtime_error(response.name.value_or("WebView") +
                             " failed: " + text);
  return QJsonDocument::fromJson(QByteArray::fromStdString(text)).object();
}

void serve(QTcpServer &server) {
  QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
    auto *socket = server.nextPendingConnection();
    QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket] {
      if (!socket->canReadLine())
        return;
      socket->readAll();
      socket->write(
          "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
          "Connection: close\r\n\r\n"
          "<title>Fixture</title><body style='height:4000px'>"
          "<input id='name'><input type='password'>"
          "<button onclick='document.querySelector(\"p\").innerText="
          "document.querySelector(\"#name\").value'>Show</button>"
          "<p>initial</p></body>");
      socket->disconnectFromHost();
    });
  });
}

int check() {
  QTcpServer server;
  if (!server.listen(QHostAddress::LocalHost))
    return 1;
  serve(server);
  QTemporaryDir dir;
  lyra::GlobalContext global{ResourceManager{dir.path()}};
  lyra::session session(global, lyra::webViewTools());
  auto &agent = session.mainAgent();
  auto &windows = global.windows;
  auto window = std::make_unique<browser::BrowserWindow>(QList<QUrl>{});
  const auto id = window->currentPage()->pageId();
  window->show();
  windows.addWindow(std::move(window));
  auto group = lyra::webViewTools();
  const auto chat = lyra::chatTools(), dream = lyra::dreamTools();
  if (!lyra::webTools().empty() || group.size() != 15 ||
      !agent.toolDefinitions().empty())
    return 2;
  for (const auto &entry : group) {
    const auto &name = entry.wrapped_object().tool;
    auto same = [&](const auto &tool) {
      return tool.wrapped_object().tool == name;
    };
    if (!name.starts_with("webview_") || !std::ranges::any_of(chat, same) ||
        std::ranges::any_of(dream, same))
      return 3;
  }
  auto invoke = [&](std::string name, QJsonObject args = {}) {
    auto tool = std::ranges::find_if(group, [&](const auto &entry) {
      return entry.wrapped_object().tool == name;
    });
    if (tool == group.end())
      throw std::runtime_error("Missing tool " + name);
    auto reply = std::make_shared<std::optional<ToolResult>>();
    lyra::ToolContext context{agent};
    args["page_id"] = qint64(id);
    tool->execute_tool(
        ToolCall{"test", name, QJsonDocument(args).toJson().toStdString()},
        [reply](ToolResult value) { *reply = std::move(value); }, context);
    return reply;
  };
  if (!invoke("webview_state")->value().isError ||
      !windows.acquire(id, agent) || agent.toolDefinitions().size() != 15)
    return 4;
  if (!invoke("webview_navigate", {{"url", "file:///tmp/test"}})
           ->value()
           .isError ||
      !invoke("webview_read", {{"script", "1"}})->value().isError ||
      !invoke("webview_scroll", {{"delta_x", false}, {"delta_y", 2}})
           ->value()
           .isError ||
      !invoke("webview_back")->value().isError ||
      !invoke("webview_read")->value().isError)
    return 5;
  const auto url =
      QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
  auto ready = [&] {
    return result(invoke("webview_state"))["ready"].toBool();
  };
  if (!result(invoke("webview_navigate", {{"url", url}}))["accepted"]
           .toBool() ||
      !waitFor(ready))
    return 6;
  if (result(invoke("webview_query", {{"selector", "input"}}))["count"]
          .toInt() != 2)
    return 7;
  if (!result(invoke("webview_wait",
                     {{"condition", "visible"}, {"selector", "#name"}}))["ok"]
           .toBool() ||
      result(invoke("webview_snapshot"))["items"].toArray().isEmpty() ||
      result(invoke("webview_extract",
                    {{"action", "read"}, {"selector", "p"}}))["text"] !=
          "initial" ||
      !result(invoke("webview_element", {{"action", "fill"},
                                         {"selector", "#name"},
                                         {"text", "hello"}}))["updated"]
           .toBool())
    return 21;
  const auto text = QStringLiteral("中文 '); \"\\ 😀");
  auto fill = invoke("webview_fill", {{"selector", "#name"}, {"text", text}});
  auto click = invoke("webview_click", {{"selector", "button"}});
  auto read = invoke("webview_read", {{"selector", "p"}});
  if (result(read)["text"].toString() != text ||
      !result(fill)["filled"].toBool() || !result(click)["dispatched"].toBool())
    return 8;
  auto invalid = invoke("webview_query", {{"selector", "["}});
  auto password = invoke("webview_fill",
                         {{"selector", "input[type=password]"}, {"text", "x"}});
  if (!waitFor([&] { return invalid->has_value() && password->has_value(); }) ||
      !invalid->value().isError || !password->value().isError)
    return 9;
  if (result(invoke("webview_scroll", {{"delta_x", 0}, {"delta_y", 200}}))["y"]
          .toDouble() <= 0)
    return 10;
  auto late = invoke("webview_read");
  auto queued =
      invoke("webview_fill", {{"selector", "#name"}, {"text", "revoked"}});
  windows.revoke(id);
  if (!agent.toolDefinitions().empty() || !windows.acquire(id, agent) ||
      !waitFor([&] { return late->has_value() && queued->has_value(); }) ||
      !late->value().isError || !queued->value().isError)
    return 11;
  result(invoke("webview_click", {{"selector", "button"}}));
  if (result(invoke("webview_read", {{"selector", "p"}}))["text"].toString() !=
      text)
    return 12;
  auto previous = invoke("webview_read");
  result(invoke("webview_reload"));
  if (!previous->value().isError || !waitFor(ready))
    return 13;
  result(invoke("webview_navigate", {{"url", url + "next"}}));
  if (!waitFor(ready) ||
      !result(invoke("webview_state"))["can_go_back"].toBool())
    return 16;
  result(invoke("webview_back"));
  if (!waitFor(ready) ||
      result(invoke("webview_state"))["url"].toString() != url)
    return 17;
  result(invoke("webview_forward"));
  if (!waitFor(ready) ||
      result(invoke("webview_state"))["url"].toString() != url + "next")
    return 18;
  result(invoke("webview_navigate", {{"url", url + "next#section"}}));
  if (!waitFor(ready) ||
      result(invoke("webview_read", {{"selector", "p"}}))["text"] != "initial")
    return 19;
  result(invoke("webview_back"));
  if (!waitFor(ready) || result(invoke("webview_state"))["url"] != url + "next")
    return 20;
  result(invoke("webview_stop"));
  auto pending = invoke("webview_read");
  if (!windows.closePage(id) || !pending->value().isError)
    return 14;
  return 0;
}
} // namespace

int main(int argc, char **argv) {
  QtWebView::initialize();
  QApplication app(argc, argv);
  try {
    const int status = check();
    if (status)
      qWarning() << "WebView check failed" << status;
    return status;
  } catch (const std::exception &error) {
    qWarning() << error.what();
    return 15;
  }
}

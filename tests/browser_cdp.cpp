#include "browser/browserWindow.hpp"
#include "browser/page.hpp"
#include "tool/toolContext.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <optional>
#ifdef Q_OS_LINUX
#include <QJsonArray>
#include <QMessageBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QWebEngineView>
#endif

using namespace lyra::desktop::browser;

namespace {
class TestChannel final : public CdpChannel {
public:
  using CdpChannel::complete;
  using CdpChannel::flush;
  bool ready = true;
  struct Message {
    int id;
    std::string method;
    QJsonObject params;
  };
  QList<Message> sent;

private:
  bool isReady() const override { return ready; }
  void open() override {}
  void send(int id, const std::string &method,
            const QJsonObject &params) override {
    sent.append({id, method, params});
  }
};

class ToolTab final : public Page {
public:
  ToolTab() : Page(nullptr) {}
  TestChannel channel;
  CdpChannel &cdpChannel() override { return channel; }
  void load() override {}
  void back() override {}
  void forward() override {}
  void reload() override {}
  void stop() override {}
};

using Reply = std::optional<lyra::desktop::ToolResult>;

std::shared_ptr<Reply> invokeWeb(lyra::desktop::Agent &agent, std::string name,
                                 lyra::desktop::PageId id,
                                 QJsonObject args = {}) {
  auto group = lyra::webTools();
  auto tool = std::ranges::find_if(
      group, [&](auto &entry) { return entry.wrapped_object().tool == name; });
  if (tool == group.end())
    throw std::runtime_error("Missing web tool " + name);
  auto reply = std::make_shared<Reply>();
  lyra::ToolContext context{agent};
  args["page_id"] = qint64(id);
  lyra::desktop::ToolCall call{
      "web-call", name,
      QJsonDocument(args).toJson(QJsonDocument::Compact).toStdString()};
  tool->execute_tool(
      call, [reply](auto result) { *reply = std::move(result); }, context);
  return reply;
}

bool checkAgentTools() {
  using namespace lyra::desktop;
  QTemporaryDir dir;
  lyra::GlobalContext global{ResourceManager{dir.path()}};
  lyra::session owner(global, lyra::webTools());
  auto &agent = owner.mainAgent();
  auto &other = owner.createAgent(lyra::webTools());
  auto &windows = global.windows;
  auto *window = windows.findWindow(windows.createWindow());
  class Chat final : public TypedPage<PageType::Chat> {};
  const auto chat = window->addPage(std::make_unique<Chat>());
  if (!windows.acquire(chat, agent) || !agent.toolDefinitions().empty())
    return false;
  auto tab = std::make_unique<ToolTab>();
  auto &channel = tab->channel;
  const auto id = window->addPage(std::move(tab));
  const auto foreground = window->addPage(std::make_unique<ToolTab>());
  if (!windows.acquire(id, agent) || !windows.acquire(foreground, agent) ||
      !windows.release(foreground, agent) ||
      !windows.acquire(foreground, other))
    return false;
  auto drag = invokeWeb(agent, "web_click", id, {{"x", 3}, {"y", 5}});
  auto insert = invokeWeb(agent, "web_insert_text", id, {{"text", "after"}});
  if (channel.sent.size() != 1)
    return false;
  channel.complete(channel.sent.last().id, QJsonObject{});
  if (channel.sent.size() != 2 ||
      channel.sent.last().params["type"] != "mouseReleased")
    return false;
  channel.complete(channel.sent.last().id, QJsonObject{});
  if (channel.sent.size() != 3 ||
      channel.sent.last().method != "Input.insertText")
    return false;
  channel.complete(channel.sent.last().id, QJsonObject{});
  if (!*drag || !*insert || drag->value().isError || insert->value().isError)
    return false;
  channel.sent.clear();
  // Repeated visibility checks must never rebuild the live mask.
  using Types = PageTypeMask(const WindowManagerImpl &, const Agent &);
  static int calls = 0;
  const auto &info = WindowManager::reflection_info;
  if (!info.replace_method<Types>(
          "typesFor", +[](const WindowManagerImpl &manager, const Agent &who) {
            ++calls;
            return manager.typesFor(who);
          }))
    return false;
  const auto count = agent.toolDefinitions().size();
  if (!info.restore_method<Types>("typesFor") || calls || count != 29)
    return false;
  if (!invokeWeb(agent, "web_get_document", foreground)->value().isError ||
      !invokeWeb(agent, "web_get_document", chat)->value().isError ||
      !invokeWeb(agent, "web_click", id, {{"x", 1}})->value().isError ||
      !invokeWeb(agent, "web_navigate", id, {{"url", "file:///tmp/a"}})
           ->value()
           .isError ||
      !invokeWeb(agent, "web_reload", id, {{"ignore_cache", 0}})
           ->value()
           .isError ||
      !invokeWeb(agent, "web_focus", id, {{"node_id", 0}})->value().isError ||
      !channel.sent.empty())
    return false;
  auto query = invokeWeb(agent, "web_query_selector", id,
                         {{"node_id", 12}, {"selector", "#name"}});
  if (*query || channel.sent.size() != 1 ||
      channel.sent.front().method != "DOM.querySelector" ||
      channel.sent.front().params["nodeId"] != 12)
    return false;
  channel.complete(channel.sent.last().id, QJsonObject{{"nodeId", 42}});
  if (!*query || (*query)->isError || (*query)->callId != "web-call" ||
      std::get<std::string>((*query)->content.front().data) !=
          R"({"nodeId":42})")
    return false;
  auto late = invokeWeb(agent, "web_get_document", id);
  channel.ready = false;
  auto queued = invokeWeb(agent, "web_insert_text", id, {{"text", "queued"}});
  windows.revoke(id);
  if (!agent.toolDefinitions().empty() || !windows.acquire(id, agent))
    return false;
  channel.ready = true;
  channel.flush();
  channel.complete(channel.sent.last().id, QJsonObject{{"secret", true}});
  if (channel.sent.size() != 2 || !queued->value().isError ||
      !late->value().isError)
    return false;
  auto pending = invokeWeb(agent, "web_get_layout_metrics", id);
  return windows.closePage(id) && pending->value().isError &&
         agent.toolDefinitions().empty() &&
         other.toolDefinitions().size() == 29;
}

bool checkDispatch() {
  int replies = 0;
  int failures = 0;
  TestChannel channel;
  CdpTools tools(&channel);
  using Hook = void(CdpToolsImpl &, CdpCallback);
  const auto &info = CdpTools::reflection_info;
  if (!info.replace_method<Hook>(
          "getDocument", +[](CdpToolsImpl &, CdpCallback done) {
            done(QJsonObject{{"hook", true}});
          }))
    return false;
  bool hooked = false;
  tools.getDocument([&](CdpResult result) {
    hooked = result && result->value("hook").toBool();
  });
  if (!info.restore_method<Hook>("getDocument") || !hooked)
    return false;
  auto record = [&](CdpResult result) {
    ++replies;
    if (!result)
      ++failures;
  };
  tools.navigate("file:///invalid", record);
  tools.querySelector(-1, "div", record);
  if (failures != 2 || !channel.sent.isEmpty())
    return false;
  tools.click(7, 9, record);
  tools.getDocument(record);
  if (channel.sent.size() != 2 ||
      channel.sent[0].params["type"] != "mousePressed" ||
      channel.sent[1].method != "DOM.getDocument")
    return false;
  channel.complete(2, QJsonObject{});
  channel.complete(2, QJsonObject{});
  channel.complete(1, QJsonObject{});
  if (replies != 3 || channel.sent.size() != 3 ||
      channel.sent.last().params["type"] != "mouseReleased")
    return false;
  // Expire the release without sleeping through the production timeout.
  auto *timer = channel.findChildren<QTimer *>().last();
  QMetaObject::invokeMethod(timer, "timeout");
  channel.complete(3, QJsonObject{});
  tools.getLayoutMetrics(record);
  channel.close();
  channel.complete(4, QJsonObject{});
  tools.reload(false, record);
  return replies == 6 && failures == 5 && channel.sent.size() == 4;
}

#ifdef Q_OS_LINUX
bool waitFor(auto ready) {
  QElapsedTimer timer;
  timer.start();
  while (!ready() && timer.elapsed() < 5000) {
    QCoreApplication::processEvents();
    QThread::msleep(5);
  }
  return ready();
}

bool checkWebEngine() {
  QTcpServer port;
  if (!port.listen(QHostAddress::LocalHost))
    return false;
  qputenv("QTWEBENGINE_REMOTE_DEBUGGING",
          "127.0.0.1:" + QByteArray::number(port.serverPort()));
  port.close();

  std::optional<CdpResult> document, metrics, result;
  QTemporaryDir dir;
  lyra::GlobalContext global{lyra::desktop::ResourceManager{dir.path()}};
  lyra::session session(global, lyra::webTools());
  auto &windows = global.windows;
  auto source = std::make_unique<BrowserWindow>(QList<QUrl>{QUrl{}, QUrl{}});
  auto &window = *source;
  windows.addWindow(std::move(source));
  window.show();
  auto *tabs = window.findChild<QTabWidget *>();
  auto *view = tabs->currentWidget()->findChild<QWebEngineView *>();
  view->setHtml("<title>Ready</title><input id='name' "
                "oninput='document.title=this.value'>");
  if (!waitFor([&] { return view->title() == "Ready"; }))
    return false;

  const auto original = window.currentPage()->pageId();
  auto &agent = session.mainAgent();
  if (!windows.acquire(original, agent))
    return false;
  auto cdp = window.currentCdp();
  tabs->setCurrentIndex(0);
  cdp.getDocument([&](CdpResult value) { document = std::move(value); });
  cdp.getLayoutMetrics([&](CdpResult value) { metrics = std::move(value); });
  if (!waitFor([&] { return document && metrics; }))
    return false;
  if (!*document || !*metrics) {
    qWarning() << (!*document ? document->error() : metrics->error());
    return false;
  }
  const int root =
      (*document)->value("root").toObject().value("nodeId").toInt();
  if (root <= 0 || !(*metrics)->contains("cssLayoutViewport"))
    return false;
  auto receive = [&](CdpResult value) {
    if (!value)
      qWarning() << value.error();
    result = std::move(value);
  };
  auto success = [&] {
    return waitFor([&] { return result.has_value(); }) && result->has_value();
  };
  cdp.querySelector(root, "#name", receive);
  if (!success())
    return false;
  const int node = (*result)->value("nodeId").toInt();
  const auto target =
      windows.addWindow(std::make_unique<BrowserWindow>(QList<QUrl>{}));
  if (!windows.movePage(original, target) || !windows.activatePage(original) ||
      !windows.findPage(original)->isAncestorOf(view))
    return false;
  result.reset();
  cdp.focus(node, receive);
  if (!success())
    return false;
  result.reset();
  cdp.insertText("中文", receive);
  if (!success() ||
      !waitFor([&] { return view->title() == QStringLiteral("中文"); }))
    return false;

  const auto web = [&](std::string name, QJsonObject args = {}) {
    auto reply = invokeWeb(agent, std::move(name), original, args);
    if (!waitFor([&] { return reply->has_value(); }) || (*reply)->isError)
      throw std::runtime_error(
          *reply ? std::get<std::string>((*reply)->content.front().data)
                 : "Web tool timeout");
    const auto &text = std::get<std::string>((*reply)->content.at(0).data);
    return QJsonDocument::fromJson(QByteArray::fromStdString(text)).object();
  };
  const auto doc = web("web_get_document");
  const auto selector =
      web("web_query_selector", {{"node_id", doc["root"].toObject()["nodeId"]},
                                 {"selector", "#name"}});
  web("web_focus", {{"node_id", selector["nodeId"]}});
  web("web_insert_text", {{"text", QStringLiteral("输入")}});
  if (!waitFor([&] { return view->title() == QStringLiteral("中文输入"); }))
    return false;

  result.reset();
  cdp.captureScreenshot(receive);
  if (!success() ||
      !(*result)->value("data").toString().startsWith("iVBORw0KGgo"))
    return false;
  auto screenshot = invokeWeb(agent, "web_screenshot", original);
  if (!waitFor([&] { return screenshot->has_value(); }) ||
      (*screenshot)->isError || (*screenshot)->content.size() != 1)
    return false;
  const auto *image = std::get_if<lyra::desktop::ResourceInput>(
      &(*screenshot)->content.front().data);
  if (!image || !image->resource ||
      image->resource->mimeType() != "image/png" ||
      !global.resources.resourceId(*image->resource))
    return false;
  QTcpServer server;
  if (!server.listen(QHostAddress::LocalHost))
    return false;
  QByteArray posted;
  QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
    auto *socket = server.nextPendingConnection();
    QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
      auto data = socket->peek(socket->bytesAvailable());
      if (!data.contains("\r\n\r\n"))
        return;
      if (data.startsWith("POST") && !data.contains("field=ok"))
        return;
      socket->readAll();
      if (data.startsWith("POST /save "))
        posted = data;
      socket->write(
          "HTTP/1.1 200 OK\r\nContent-Type: text/html; "
          "charset=utf-8\r\nConnection: close\r\n\r\n"
          R"html(<title>Forms</title><form onsubmit="document.title='Submitted';return false">
        <input id="one" oninput="document.title=this.value"><input id="two" onfocus="document.title='Second'"><button>Go</button></form>
        <form method="post" target="_blank" action="/save"><input type="hidden" name="field" value="ok"><button style="position:fixed;top:140px;left:10px">Submit</button></form>
        <button style="position:fixed;top:180px;left:10px" onclick="let w=window.open('','_blank');if(w)w.location.href='/later';">Popup</button>
        <input type="checkbox" id="choice"><select id="select"><option>one</option><option>two</option></select>
        <p id="message">Ready</p><a href="/later">Next</a><table><tr><td>Row</td></tr></table>
        <div id="host"></div><script>host.attachShadow({mode:'open'}).innerHTML='<b>Shadow</b>'</script>)html");
      socket->disconnectFromHost();
    });
  });
  auto url = QString("http://127.0.0.1:%1/").arg(server.serverPort());
  web("web_navigate", {{"url", url}});
  auto *page = qobject_cast<Page *>(windows.findPage(original));
  if (!waitFor([&] { return page->loaded && view->title() == "Forms"; }))
    return false;
  auto state = web("web_state");
  if (!state["ready"].toBool() || !state["automation_available"].toBool())
    return false;
  if (!web("web_wait", {{"condition", "visible"}, {"selector", "#one"}})["ok"]
           .toBool())
    return false;
  if (web("web_snapshot")["items"].toArray().size() < 5 ||
      !web("web_snapshot", {{"changes", true}})["items"].toArray().isEmpty())
    return false;
  if (web("web_extract", {{"action", "read"},
                          {"selector", "#host >>> b"}})["text"] != "Shadow" ||
      web("web_extract", {{"action", "links"}})["count"].toInt() != 1 ||
      web("web_extract", {{"action", "table"}})["count"].toInt() != 1)
    return false;
  web("web_element",
      {{"action", "check"}, {"selector", "#choice"}, {"checked", true}});
  web("web_element",
      {{"action", "select"}, {"selector", "#select"}, {"text", "two"}});
  web("web_element", {{"action", "fill"},
                      {"selector", "#one"},
                      {"text", "abc"},
                      {"document", state["document"]}});
  web("web_press_key", {{"key", "Enter"}});
  if (!waitFor([&] { return view->title() == "Submitted"; }))
    return false;
  web("web_press_key", {{"key", "Backspace"}});
  if (!waitFor([&] { return view->title() == "ab"; }))
    return false;
  web("web_keyboard", {{"key", "Ctrl+a"}});
  web("web_insert_text", {{"text", "all"}});
  if (!waitFor([&] { return view->title() == "all"; }))
    return false;
  web("web_press_key", {{"key", "Tab"}});
  if (!waitFor([&] { return view->title() == "Second"; }))
    return false;
  auto bad = invokeWeb(agent, "web_element", original,
                       {{"selector", "#one"},
                        {"action", "fill"},
                        {"text", "bad"},
                        {"document", 9999}});
  if (!bad->value().isError)
    return false;
  auto pending =
      invokeWeb(agent, "web_wait", original,
                {{"selector", "#missing"}, {"condition", "visible"}});
  auto blocked =
      invokeWeb(agent, "web_click", original, {{"x", 20}, {"y", 150}});
  page->pauseAutomation(true);
  if (!pending->value().isError || !blocked->value().isError)
    return false;
  page->pauseAutomation(false);
  for (auto options : {QJsonObject{{"selector", "#one"}},
                       QJsonObject{{"annotate", true}}, QJsonObject{}}) {
    auto shot = invokeWeb(agent, "web_capture", original, options);
    if (!waitFor([&] { return shot->has_value(); }) || shot->value().isError)
      return false;
  }
  auto *owner = windows.windowOf(original);
  web("web_pointer", {{"action", "click"}, {"x", 20}, {"y", 150}});
  if (!waitFor(
          [&] { return !posted.isEmpty() && owner->pageIds().size() == 3; }))
    return false;
  if (!windows.activatePage(original))
    return false;
  web("web_click", {{"x", 20}, {"y", 190}});
  if (!waitFor([&] {
        return owner->pageIds().size() == 4 &&
               owner->currentPage()->pageUri().path() == "/later";
      }))
    return false;
  if (!windows.activatePage(original))
    return false;
  view->page()->runJavaScript(
      "window.onbeforeunload=e=>{e.preventDefault();e.returnValue='unsaved'};"
      "document.title='Unsaved'");
  if (!waitFor([&] { return view->title() == "Unsaved"; }))
    return false;
  QTimer reject;
  QObject::connect(&reject, &QTimer::timeout, &reject, [] {
    if (auto *box =
            qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
      box->reject();
  });
  reject.start(20);
  if (windows.closePage(original) || windows.findPage(original) != page)
    return false;
  reject.stop();
  view->page()->runJavaScript(
      "window.onbeforeunload=null;document.title='Saved'");
  if (!waitFor([&] { return view->title() == "Saved"; }))
    return false;
  int errors = 0;
  auto expectClosed = [&](CdpResult reply) { errors += !reply; };
  cdp.getDocument(expectClosed);
  if (!windows.closePage(original))
    return false;
  cdp.getDocument(expectClosed);
  return errors == 2;
}
#endif
} // namespace

int main(int argc, char **argv) {
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  if (!checkDispatch())
    return 1;
  if (!checkAgentTools())
    return 3;
#ifdef Q_OS_LINUX
  if (!checkWebEngine())
    return 2;
#endif
  return 0;
}

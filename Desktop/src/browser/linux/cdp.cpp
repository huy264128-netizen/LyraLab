#include "linux/cdp.hpp"

#include <QJsonDocument>
#include <QNetworkProxy>
#include <QWebEnginePage>

namespace lyra::desktop::browser {

WebEngineCdp::WebEngineCdp(QWebEnginePage *page) : page(page) {
  socket.setProxy(QNetworkProxy::NoProxy);
  connect(&socket, &QWebSocket::connected, this, &WebEngineCdp::flush);
  connect(&socket, &QWebSocket::textMessageReceived, this,
          &WebEngineCdp::receive);
  connect(&socket, &QWebSocket::disconnected, this,
          [this] { failPending("CDP connection closed"); });
  connect(&socket, &QWebSocket::errorOccurred, this,
          [this] { failPending(socket.errorString().toStdString()); });
}

void WebEngineCdp::send(int id, const std::string &method,
                        const QJsonObject &params) {
  const QJsonObject message{{"id", id},
                            {"method", QString::fromStdString(method)},
                            {"params", params}};
  const auto json = QJsonDocument(message).toJson(QJsonDocument::Compact);
  if (socket.sendTextMessage(QString::fromUtf8(json)) < 0)
    complete(id, std::unexpected("CDP send failed"));
}

quint16 WebEngineCdp::configured() {
  auto endpoint = qgetenv("QTWEBENGINE_REMOTE_DEBUGGING");
  if (endpoint.startsWith("127.0.0.1:"))
    endpoint.remove(0, 10);
  return endpoint.toUShort();
}
void WebEngineCdp::reset() {
  socket.abort();
  failPending("Browser renderer stopped");
}

void WebEngineCdp::open() {
  if (socket.state() == QAbstractSocket::ConnectingState ||
      socket.state() == QAbstractSocket::HostLookupState)
    return;

  // Only connect to the tab owned by this view. No discovery or external
  // endpoint.
  const auto port = configured();
  if (!port) {
    failPending("Set QTWEBENGINE_REMOTE_DEBUGGING=127.0.0.1:<port> before "
                "starting Qt WebEngine");
    return;
  }
  QUrl url;
  url.setScheme("ws");
  url.setHost("127.0.0.1");
  url.setPort(port);
  url.setPath("/devtools/page/" + page->devToolsId());
  socket.open(url);
}

void WebEngineCdp::receive(const QString &message) {
  const auto data = QJsonDocument::fromJson(message.toUtf8()).object();
  const auto id = data.value("id").toInt();
  if (!pending(id))
    return; // Event or late reply.
  if (data.value("result").isObject())
    complete(id, data.value("result").toObject());
  else
    complete(id, std::unexpected(data.value("error")
                                     .toObject()
                                     .value("message")
                                     .toString("Invalid CDP response")
                                     .toStdString()));
}

} // namespace lyra::desktop::browser

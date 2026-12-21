#pragma once

#include "cdp/channel.hpp"
#include <QWebSocket>

class QWebEnginePage;

namespace lyra::desktop::browser {

class WebEngineCdp final : public CdpChannel {
public:
  explicit WebEngineCdp(QWebEnginePage *page);

  static quint16 configured();
  void reset();

private:
  bool isReady() const override {
    return socket.state() == QAbstractSocket::ConnectedState;
  }
  void open() override;
  void send(int id, const std::string &method,
            const QJsonObject &params) override;
  void receive(const QString &message);
  QWebEnginePage *page;
  QWebSocket socket;
};

} // namespace lyra::desktop::browser

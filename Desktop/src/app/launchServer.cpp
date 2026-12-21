#include "app/launchServer.hpp"

#include <QDebug>
#include <QLocalSocket>
#include <utility>

namespace lyra::desktop {

LaunchStatus LaunchServer::start(const QString &name) {
  QLocalSocket peer;
#ifdef Q_OS_LINUX
  // Abstract sockets disappear with the process, including after a crash.
  setSocketOptions(QLocalServer::AbstractNamespaceOption);
  peer.setSocketOptions(QLocalSocket::AbstractNamespaceOption);
#else
  setSocketOptions(QLocalServer::UserAccessOption);
#endif
  const auto connectToPrimary = [&] {
    peer.connectToServer(name);
    return peer.waitForConnected(1000);
  };
  if (!connectToPrimary()) {
    if (peer.error() != QLocalSocket::ServerNotFoundError &&
        peer.error() != QLocalSocket::ConnectionRefusedError) {
      qCritical() << "Cannot contact LyraLab:" << peer.errorString();
      return LaunchStatus::Failed;
    }
    if (listen(name))
      return LaunchStatus::Primary;
    // A concurrent launch may have started listening after the first probe.
    if (serverError() != QAbstractSocket::AddressInUseError ||
        !connectToPrimary()) {
      qCritical() << "Cannot start LyraLab listener:" << errorString();
      return LaunchStatus::Failed;
    }
  }

  // The connection itself is the launch request. Never start another UI
  // after connecting, even when the primary is slow to finish startup.
  if ((peer.bytesAvailable() || peer.waitForReadyRead(10000)) &&
      peer.read(1) == "1")
    return LaunchStatus::Forwarded;
  qCritical() << "LyraLab did not acknowledge activation";
  return LaunchStatus::Failed;
}

void LaunchServer::onLaunch(std::function<bool()> activate) {
  const auto drain = [this, activate = std::move(activate)] {
    while (auto *peer = nextPendingConnection()) {
      const bool activated = activate();
      if (peer->state() != QLocalSocket::ConnectedState) {
        peer->deleteLater();
        continue;
      }
      connect(peer, &QLocalSocket::disconnected, peer, &QObject::deleteLater);
      peer->write(activated ? "1" : "0", 1);
      peer->disconnectFromServer();
    }
  };
  connect(this, &QLocalServer::newConnection, this, drain);
  // Startup code may already have processed events before the window existed.
  drain();
}

} // namespace lyra::desktop

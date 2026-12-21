#pragma once

#include <LyraLab/transport.hpp>
#include <QProcess>
#include <functional>
#include <memory>
#include <optional>

namespace lyra::detail {

// Platform I/O for AsyncRpcProcess. The owning Qt thread drives both the
// process and the transport; QProcess retains responsibility for its lifetime.
class RpcProcessIo : public QObject {
public:
  RpcProcessIo(QProcess &process, std::function<void()> readable,
               std::function<void()> writable);
  ~RpcProcessIo() override;

  void start();
  void started();
  void closeWrite();
  void close();

  // No value means temporarily unavailable, zero means EOF.
  std::optional<qsizetype> read(RpcTransport &transport);
  void write(RpcTransport &transport);

private:
  struct Impl;
  QProcess &process;
  std::unique_ptr<Impl> impl;
};

} // namespace lyra::detail

#include <LyraLab/process_io.hpp>

#if !defined(Q_OS_LINUX) || defined(Q_OS_ANDROID)

#include <stdexcept>
#include <utility>

namespace lyra::detail {

struct RpcProcessIo::Impl {};

RpcProcessIo::RpcProcessIo(QProcess &process, std::function<void()> readable,
                           std::function<void()>)
    : process(process) {
  connect(&process, &QProcess::readyReadStandardOutput, this,
          std::move(readable));
}

RpcProcessIo::~RpcProcessIo() = default;

void RpcProcessIo::start() { process.start(); }
void RpcProcessIo::started() {}
void RpcProcessIo::closeWrite() { process.closeWriteChannel(); }
void RpcProcessIo::close() {}

std::optional<qsizetype> RpcProcessIo::read(RpcTransport &transport) {
  if (process.bytesAvailable() == 0)
    return std::nullopt;
  const auto count = transport.readFrom(process);
  if (count <= 0)
    throw std::runtime_error("Helper read failed");
  return count;
}

void RpcProcessIo::write(RpcTransport &transport) {
  if (!transport.writeTo(process))
    throw std::runtime_error("Helper write failed");
}

} // namespace lyra::detail

#endif

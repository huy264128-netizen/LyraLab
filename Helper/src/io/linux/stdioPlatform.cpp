#include "io/stdio.hpp"

#include <array>
#include <cerrno>
#include <cstdio>
#include <sys/uio.h>
#include <unistd.h>

namespace lyra::helper {

std::optional<int> runElevationBridgeIfRequested(int, char **) {
  // Linux uses pkexec directly, which preserves stdin/stdout pipes.
  return std::nullopt;
}

std::optional<StdioHandles> openStdio(int, char **) {
  const auto inputFd = fileno(stdin);
  const auto outputFd = fileno(stdout);
  if (inputFd < 0 || outputFd < 0)
    return std::nullopt;
  return StdioHandles{inputFd, outputFd};
}

qsizetype readPending(RpcTransport &transport, int fd) {
  auto destination = transport.prepareRead();
  qsizetype count;
  do {
    count = ::read(fd, destination.data(), destination.size());
  } while (count < 0 && errno == EINTR);
  transport.commitRead(count > 0 ? static_cast<std::size_t>(count) : 0);
  return count;
}

bool sendPending(RpcTransport &transport, QFile &output) {
  std::array<asio::const_buffer, RpcSender::max_buffers> buffers;
  std::array<iovec, RpcSender::max_buffers> vectors;
  for (;;) {
    const auto pending = transport.sendBuffers(buffers);
    if (pending.empty())
      return true;
    for (std::size_t i = 0; i < pending.size(); ++i)
      vectors[i] = {const_cast<void *>(pending[i].data()), pending[i].size()};
    ssize_t written;
    do {
      written = ::writev(output.handle(), vectors.data(),
                         static_cast<int>(pending.size()));
    } while (written < 0 && errno == EINTR);
    if (written <= 0)
      return false;
    transport.consumeSent(static_cast<std::size_t>(written));
  }
}

} // namespace lyra::helper

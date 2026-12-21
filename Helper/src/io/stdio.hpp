#pragma once

#include <LyraLab/transport.hpp>
#include <QFile>
#include <optional>

namespace lyra::helper {

struct StdioHandles {
  int inputFd = -1;
  int outputFd = -1;
};

std::optional<int> runElevationBridgeIfRequested(int argc, char **argv);
std::optional<StdioHandles> openStdio(int argc, char **argv);
qsizetype readPending(RpcTransport &transport, int fd);
bool sendPending(RpcTransport &transport, QFile &output);

} // namespace lyra::helper

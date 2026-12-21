#include "io/stdio.hpp"

#include <LyraLab/transport.hpp>
#include <QFile>
#include <cstddef>
#include <exception>
#include <vector>

int main(int argc, char **argv) {
  if (const auto bridgeExit =
          lyra::helper::runElevationBridgeIfRequested(argc, argv))
    return *bridgeExit;

  const auto handles = lyra::helper::openStdio(argc, argv);
  if (!handles)
    return 1;

  QFile output;
  if (!output.open(handles->outputFd,
                   QIODevice::WriteOnly | QIODevice::Unbuffered))
    return 1;

  lyra::RpcChannel rpc;
  lyra::RpcTransport transport;
  std::vector<std::byte> scratch;
  try {
    for (;;) {
      const auto count = lyra::helper::readPending(transport, handles->inputFd);
      if (count < 0)
        return 1;
      if (count == 0)
        return transport.hasPartial() ? 2 : 0;
      while (auto packet = transport.popPacket())
        transport.enqueue(rpc.dispatch(lyra::rpcPayload(*packet, scratch)));
      if (!lyra::helper::sendPending(transport, output))
        return 1;
    }
  } catch (const std::exception &) {
    return 2;
  }
}

#include <LyraLab/transport.hpp>
#include <MaoTL/network/packet_header.hpp>
#include <QBuffer>
#include <QCoreApplication>
#include <QProcess>
#include <thread>

struct LargeRequest {
  using result_type = void;
  std::vector<std::byte> payload;
};

static bool exchange(const QString &program) {
  QProcess helper;
  helper.start(program);
  if (!helper.waitForStarted(3000))
    return false;
  lyra::RpcChannel rpc;
  lyra::RpcTransport transport;
  auto ping = rpc.bind<lyra::commands::Ping>();
  auto first = ping();
  auto second = ping();
  auto invalid = rpc.call(99, lyra::commands::Ping{});
  auto large = rpc.call(99, LargeRequest{std::vector<std::byte>(
                                lyra::maxFrameSize - 36, std::byte{42})});
  const auto request = lyra::frame(first.bytes);
  if (helper.write(request.first(2)) != 2 || !helper.waitForBytesWritten(3000))
    return false;
  if (helper.write(request.sliced(2)) != request.size() - 2)
    return false;
  transport.enqueue(second.bytes);
  transport.enqueue(invalid.bytes);
  transport.enqueue(large.bytes);
  if (!transport.writeTo(helper))
    return false;

  // Responses must arrive while the Helper's input channel remains open.
  std::vector<std::byte> scratch;
  int received = 0;
  while (received < 4) {
    if (helper.bytesAvailable() == 0 && !helper.waitForReadyRead(3000))
      return false;
    if (transport.readFrom(helper) <= 0)
      return false;
    while (auto packet = transport.popPacket()) {
      if (!rpc.receive(lyra::rpcPayload(*packet, scratch)))
        return false;
      ++received;
    }
  }
  helper.closeWriteChannel();
  if (!helper.waitForFinished(3000) ||
      helper.exitStatus() != QProcess::NormalExit || helper.exitCode() != 0 ||
      !helper.readAllStandardOutput().isEmpty() ||
      !helper.readAllStandardError().isEmpty() || transport.hasPartial() ||
      first.result.get() != "pong" || second.result.get() != "pong")
    return false;
  try {
    invalid.result.get();
    return false;
  } catch (const maotl::rpc_error &error) {
    if (error.code() !=
        static_cast<uint64_t>(maotl::rpc_error_code::unknown_command))
      return false;
  }
  try {
    large.result.get();
  } catch (const maotl::rpc_error &error) {
    return error.code() ==
           static_cast<uint64_t>(maotl::rpc_error_code::unknown_command);
  }
  return false;
}

static bool packetHandoff() {
  lyra::RpcTransport receiver;
  const std::vector<std::byte> small(32, std::byte{11});
  const std::vector<std::byte> large(40000, std::byte{42});
  auto wire = lyra::frame(small) + lyra::frame(large);
  QBuffer device(&wire);
  device.open(QIODevice::ReadOnly);
  while (device.bytesAvailable() > 0)
    if (receiver.readFrom(device) <= 0)
      return false;
  auto first = receiver.popPacket();
  auto second = receiver.popPacket();
  if (!first || !second || receiver.popPacket() || receiver.hasPartial())
    return false;
  receiver.clear();

  std::vector<std::byte> scratch;
  auto view = lyra::rpcPayload(*first, scratch);
  if (!std::ranges::equal(view, small))
    return false;
  auto firstSegment = *first->begin();
  if (firstSegment.size() == first->size_bytes() &&
      view.data() != firstSegment.data() + lyra::frameHeaderSize)
    return false;

  bool valid = false;
  std::jthread worker([packet = std::move(*second), &large, &valid] {
    std::vector<std::byte> local;
    valid = std::ranges::equal(lyra::rpcPayload(packet, local), large);
  });
  worker.join();
  return valid;
}

static bool reject(const QString &program, const QByteArray &input,
                   bool closeInput = true) {
  QProcess helper;
  helper.start(program);
  if (!helper.waitForStarted(3000) || helper.write(input) != input.size())
    return false;
  if (closeInput)
    helper.closeWriteChannel();
  return helper.waitForFinished(3000) &&
         helper.exitStatus() == QProcess::NormalExit &&
         helper.exitCode() == 2 && helper.readAllStandardOutput().isEmpty();
}

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  if (argc != 2)
    return 1;
  const auto program = QString::fromLocal8Bit(argv[1]);
  if (!exchange(program) || !packetHandoff())
    return 2;

  lyra::RpcChannel rpc;
  auto request = lyra::frame(rpc.call(lyra::commands::Ping{}).bytes);
  QByteArray partial = request.first(2);
  if (lyra::takeFrame(partial) || partial.size() != 2)
    return 3;
  partial += request.sliced(2, 3);
  if (lyra::takeFrame(partial) || partial.size() != 5)
    return 4;
  partial += request.sliced(5);
  auto payload = lyra::takeFrame(partial);
  if (!payload || !partial.isEmpty() ||
      payload->size() != request.size() - lyra::frameHeaderSize)
    return 5;

  const auto tooLong =
      maotl::network::encode_packet_size(lyra::maxFrameSize + 1);
  const QByteArray oversized(reinterpret_cast<const char *>(tooLong.data()),
                             tooLong.size());
  if (!reject(program, request.first(2)) ||
      !reject(program, request.chopped(1)) ||
      !reject(program, oversized, false) ||
      !reject(program, QByteArray(4, '\0')))
    return 6;
  std::vector<std::byte> limit(lyra::maxFrameSize - lyra::frameHeaderSize);
  auto full = lyra::frame(limit);
  if (full.size() != lyra::maxFrameSize || !lyra::takeFrame(full) ||
      !full.isEmpty())
    return 7;
  limit.push_back(std::byte{});
  try {
    lyra::frame(limit);
    return 8;
  } catch (const std::length_error &) {
  }
  return 0;
}

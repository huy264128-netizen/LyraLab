#include <LyraLab/transport.hpp>
#include <MaoTL/network/packet_header.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace lyra {
std::span<std::byte> RpcTransportImpl::prepareRead() {
  return reader.prepare(maxFrameSize);
}

void RpcTransportImpl::commitRead(std::size_t count) {
  reader.commit(count);

  // The reader retains an incomplete frame. Reject oversized lengths as soon
  // as the header is available, even if the peer never sends the payload.
  alignas(maotl::network::packet_size_type)
      std::array<std::byte, frameHeaderSize>
          header;
  if (reader.peek(header) &&
      maotl::network::decode_packet_size(header) > maxFrameSize)
    throw std::length_error("RPC frame too large");
}

qsizetype RpcTransportImpl::readFrom(QIODevice &device) {
  auto buffer = prepareRead();
  qint64 count;
  try {
    count = device.read(reinterpret_cast<char *>(buffer.data()),
                        static_cast<qint64>(buffer.size()));
  } catch (...) {
    reader.commit(0);
    throw;
  }
  commitRead(count > 0 ? static_cast<std::size_t>(count) : 0);
  return static_cast<qsizetype>(count);
}

std::optional<RpcPacket> RpcTransportImpl::popPacket() {
  auto packet = reader.pop_packet();
  if (packet && packet->size_bytes() > maxFrameSize)
    throw std::length_error("RPC frame too large");
  return packet;
}

void RpcTransportImpl::enqueue(std::span<const std::byte> payload) {
  if (payload.size() > maxFrameSize - frameHeaderSize)
    throw std::length_error("RPC frame too large");
  sender.enqueue(payload);
}

bool RpcTransportImpl::writeTo(QIODevice &device) {
  while (!sender.empty()) {
    auto buffer = sender.front();
    const auto written =
        device.write(reinterpret_cast<const char *>(buffer.data()),
                     static_cast<qint64>(buffer.size()));
    if (written <= 0)
      return false;
    sender.consume(static_cast<std::size_t>(written));
  }
  return true;
}

void RpcTransportImpl::clear() {
  reader.clear();
  sender.clear();
}

std::span<const std::byte> rpcPayload(const RpcPacket &packet,
                                      std::vector<std::byte> &scratch) {
  if (packet.size_bytes() < frameHeaderSize ||
      packet.size_bytes() > maxFrameSize)
    throw std::length_error("Invalid RPC frame size");

  auto first = *packet.begin();
  if (first.size() == packet.size_bytes())
    return first.subspan(frameHeaderSize);

  scratch.clear();
  scratch.reserve(packet.size_bytes() - frameHeaderSize);
  std::size_t skip = frameHeaderSize;
  for (auto segment : packet) {
    const auto headerBytes = std::min(skip, segment.size());
    skip -= headerBytes;
    scratch.append_range(segment.subspan(headerBytes));
  }
  return scratch;
}
} // namespace lyra

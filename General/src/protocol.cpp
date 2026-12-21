#include <LyraLab/protocol.hpp>
#include <MaoTL/network/packet_header.hpp>
#include <stdexcept>

namespace lyra {
std::span<const std::byte> bytes(QByteArrayView data) {
  return std::as_bytes(
      std::span(data.data(), static_cast<std::size_t>(data.size())));
}

QByteArray frame(std::span<const std::byte> payload) {
  if (payload.size() > maxFrameSize - frameHeaderSize)
    throw std::length_error("RPC frame too large");
  const auto header =
      maotl::network::encode_packet_size(frameHeaderSize + payload.size());
  QByteArray result(reinterpret_cast<const char *>(header.data()),
                    frameHeaderSize);
  if (!payload.empty())
    result.append(reinterpret_cast<const char *>(payload.data()),
                  static_cast<qsizetype>(payload.size()));
  return result;
}

qsizetype frameSize(QByteArrayView header) {
  if (header.size() < frameHeaderSize)
    throw std::invalid_argument("Incomplete RPC frame header");
  const auto size = maotl::network::decode_packet_size(
      bytes(header).first<frameHeaderSize>());
  if (size < frameHeaderSize || size > maxFrameSize)
    throw std::length_error("Invalid RPC frame size");
  return static_cast<qsizetype>(size);
}

std::optional<QByteArray> takeFrame(QByteArray &buffer) {
  if (buffer.size() < frameHeaderSize)
    return std::nullopt;
  const auto size = frameSize(buffer);
  if (buffer.size() < size)
    return std::nullopt;
  auto payload = buffer.mid(frameHeaderSize, size - frameHeaderSize);
  buffer.remove(0, size);
  return payload;
}
} // namespace lyra

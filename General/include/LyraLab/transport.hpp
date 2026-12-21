#pragma once

#include <LyraLab/protocol.hpp>
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <MaoTL/network/reader.hpp>
#include <MaoTL/network/sender.hpp>
#include <QIODevice>
#include <vector>

#ifndef LYRALAB_RPC_BLOCK_SIZE
#define LYRALAB_RPC_BLOCK_SIZE 16384
#endif

namespace lyra {
inline constexpr std::size_t rpcBlockSize = LYRALAB_RPC_BLOCK_SIZE;
using RpcBlockManager = maotl::network::basic_block_manager<rpcBlockSize>;
using RpcReader = maotl::network::basic_reader<rpcBlockSize>;
using RpcSender = maotl::network::basic_sender<rpcBlockSize>;
using RpcPacket = maotl::network::basic_packet<rpcBlockSize>;

// Connection buffers are owned and accessed by the I/O thread.
class RpcTransportImpl {
  RpcReader reader;
  RpcSender sender;

public:
  std::span<std::byte> prepareRead();
  void commitRead(std::size_t count);
  qsizetype readFrom(QIODevice &device);
  std::optional<RpcPacket> popPacket();
  bool hasPartial() const noexcept { return !reader.empty(); }

  void enqueue(std::span<const std::byte> payload);
  bool writeTo(QIODevice &device);
  std::span<asio::const_buffer>
  sendBuffers(std::span<asio::const_buffer> storage) const {
    return sender.buffers(storage);
  }
  void consumeSent(std::size_t count) { sender.consume(count); }
  void clear();
};

using RpcTransport = maotl::reflectable<RpcTransportImpl, "RpcTransport">;

// The span borrows packet storage or the caller's scratch buffer.
// A packet that crosses blocks is flattened only when decoded.
std::span<const std::byte> rpcPayload(const RpcPacket &packet,
                                      std::vector<std::byte> &scratch);
} // namespace lyra

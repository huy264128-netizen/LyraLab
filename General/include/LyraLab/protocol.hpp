#pragma once

#include <LyraLab/serde.hpp>
#include <MaoTL/rpc/rpc_channel.hpp>
#include <QByteArray>
#include <QByteArrayView>
#include <cstddef>
#include <optional>
#include <span>
#include <string>

namespace lyra {
inline constexpr qsizetype frameHeaderSize = 4;
inline constexpr qsizetype maxFrameSize = 65536;

namespace commands {
struct Ping {
  using result_type = std::string;
  result_type execcmd() { return "pong"; }
};
} // namespace commands

using RpcChannel = maotl::rpc_channel<^^commands>;

std::span<const std::byte> bytes(QByteArrayView data);
QByteArray frame(std::span<const std::byte> payload);
qsizetype frameSize(QByteArrayView header);
std::optional<QByteArray> takeFrame(QByteArray &buffer);
} // namespace lyra

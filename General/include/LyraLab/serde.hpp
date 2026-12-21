#pragma once

#include <MaoTL/serde/packer.hpp>
#include <MaoTL/serde/unpacker.hpp>
#include <QString>

namespace maotl {
template <> std::vector<std::byte> packer<QString>(const QString &value);

template <>
std::pair<QString, std::size_t>
unpacker<QString>(std::span<const std::byte> data, std::size_t start);
} // namespace maotl

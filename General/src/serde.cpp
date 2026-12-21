#include <LyraLab/serde.hpp>
#include <QStringView>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace maotl {
namespace {
constexpr auto nullStringSize = std::numeric_limits<std::uint64_t>::max();
}

template <> std::vector<std::byte> packer<QString>(const QString &value) {
  if (value.isNull())
    return packer(nullStringSize);
  const QStringView view(value);
  return packer(std::span(view.utf16(), static_cast<std::size_t>(view.size())));
}

template <>
std::pair<QString, std::size_t>
unpacker<QString>(std::span<const std::byte> data, std::size_t start) {
  const auto [count, offset] = unpacker<std::uint64_t>(data, start);
  if (count == nullStringSize)
    return {QString{}, offset};
  if (count > (data.size() - offset) / sizeof(char16_t))
    throw std::out_of_range("serde: truncated QString");
  if (count > static_cast<std::uint64_t>(QString::maxSize()))
    throw std::length_error("serde: QString size exceeds maxSize");
  if (count == 0)
    return {QStringLiteral(""), offset};

  static_assert(sizeof(QChar) == sizeof(char16_t));
  const auto size = static_cast<qsizetype>(count);
  const auto bytes = static_cast<std::size_t>(count) * sizeof(char16_t);
  QString value(size, Qt::Uninitialized);
  std::memcpy(value.data(), data.data() + offset, bytes);
  return {std::move(value), offset + bytes};
}
} // namespace maotl

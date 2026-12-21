#pragma once

#include <QFile>
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace lyra::desktop::journal {

[[noreturn]] inline void fail(const QFile &file) {
  throw std::runtime_error(
      ("Journal I/O error: " + file.fileName() + " " + file.errorString())
          .toStdString());
}

inline void append(const QString &path, QByteArray line) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Append))
    fail(file);
  const auto offset = file.size();
  line.append('\n');
  if (file.write(line) != line.size() || !file.flush()) {
    file.resize(offset);
    fail(file);
  }
}

// Read backwards in blocks. Stop at the first committed sequence, so startup
// cost depends on the pending suffix, even for a large historical journal.
template <class Item, class Decode, class Sequence>
std::vector<Item> recover(const QString &path, std::uint64_t consumed,
                          Decode decode, Sequence sequence) {
  QFile file(path);
  if (!file.open(QIODevice::ReadWrite))
    fail(file);
  std::vector<Item> items;
  qint64 end = -1;
  auto visit = [&](qint64 start) {
    if (end < 0) {
      // A final line without a newline never committed.
      if (start != file.size() && !file.resize(start))
        fail(file);
    } else {
      if (!file.seek(start))
        fail(file);
      auto bytes = file.read(end - start);
      if (bytes.size() != end - start)
        fail(file);
      auto item = decode(bytes);
      if (!items.empty() && sequence(item) >= sequence(items.back()))
        throw std::runtime_error("Journal sequence is not increasing");
      if (sequence(item) <= consumed)
        return false;
      items.push_back(std::move(item));
    }
    end = start;
    return true;
  };
  bool more = true;
  for (qint64 offset = file.size(); offset > 0 && more;) {
    const auto size = std::min<qint64>(offset, 64 * 1024);
    offset -= size;
    if (!file.seek(offset))
      fail(file);
    const auto block = file.read(size);
    if (block.size() != size)
      fail(file);
    for (auto i = size; i > 0; --i) {
      if (block.at(i - 1) == '\n' && !visit(offset + i)) {
        more = false;
        break;
      }
    }
  }
  if (more)
    visit(0);
  std::ranges::reverse(items);
  return items;
}
} // namespace lyra::desktop::journal

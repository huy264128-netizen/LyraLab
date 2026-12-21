#include <LyraLab/protocol.hpp>
#include <array>
#include <limits>

namespace {
struct Record {
  QString text;
  std::vector<QString> items;
};

bool roundtrip(const QString &input) {
  auto packed = maotl::packer(input);
  auto [output, end] = maotl::unpacker<QString>(packed);
  return output == input && output.isNull() == input.isNull() &&
         end == packed.size();
}

bool rejects(std::span<const std::byte> data, std::size_t start = 0) {
  try {
    static_cast<void>(maotl::unpacker<QString>(data, start));
  } catch (const std::out_of_range &) {
    return true;
  }
  return false;
}
} // namespace

namespace serde_commands {
struct Echo {
  using result_type = QString;
  QString text;
  QString execcmd() { return text; }
};
} // namespace serde_commands

int main() {
  const QString chinese = QStringLiteral("中文🙂");
  QString special(4, Qt::Uninitialized);
  special[0] = QChar(0xfeff);
  special[1] = QChar(0xd800);
  special[2] = QChar(u'\0');
  special[3] = QChar(u'z');
  const std::array values{QString{}, QStringLiteral(""), chinese, special};
  for (const auto &value : values)
    if (!roundtrip(value))
      return 1;

  const auto packed = maotl::packer(chinese);
  const QStringView view(chinese);
  if (packed != maotl::packer(std::span(view.utf16(),
                                        static_cast<std::size_t>(view.size()))))
    return 2;
  const Record input{special, {values.begin(), values.end()}};
  const auto encoded = maotl::packer(input);
  auto [output, end] = maotl::unpacker<Record>(encoded);
  if (end != encoded.size() || output.text != input.text ||
      output.items != input.items || !output.items[0].isNull() ||
      output.items[1].isNull())
    return 3;

  auto sequential = maotl::packer(std::uint32_t{42});
  const auto start = sequential.size();
  sequential.append_range(packed);
  sequential.append_range(maotl::packer(std::uint64_t{7}));
  auto [second, next] = maotl::unpacker<QString>(sequential, start);
  auto [tail, finish] = maotl::unpacker<std::uint64_t>(sequential, next);
  if (second != chinese || tail != 7 || finish != sequential.size())
    return 4;

  for (std::size_t size = 0; size < packed.size(); ++size)
    if (!rejects(std::span(packed).first(size)))
      return 5;
  if (!rejects(packed, packed.size() + 1) ||
      !rejects(maotl::packer(std::numeric_limits<std::uint64_t>::max() - 1)))
    return 6;

  maotl::rpc_channel<^^serde_commands> client, server;
  auto echo = client.bind<serde_commands::Echo>();
  for (const auto &value : values) {
    auto call = echo(value);
    if (!client.receive(server.dispatch(call.bytes)))
      return 7;
    auto result = call.result.get();
    if (result != value || result.isNull() != value.isNull())
      return 8;
  }
  return 0;
}

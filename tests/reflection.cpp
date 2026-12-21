#include <LyraLab/protocol.hpp>

struct Commands {
  static QByteArray ping(int id) {
    return lyra::frame(maotl::packer(
        maotl::rpc_request{static_cast<uint64_t>(id),
                           lyra::RpcChannel::command_id<lyra::commands::Ping>(),
                           {}}));
  }
};

// Keep reflection templates out of the clang-p2996 clangd preamble to avoid a
// crash.
#include <LyraLab/transport.hpp>
#include <MaoTL/dynamic_reflection/reflectable.hpp>

using ReflectedCommands = maotl::reflectable<Commands>;

int main() {
  lyra::RpcTransport transport;
  using HasPartial = bool(const lyra::RpcTransportImpl &);
  const auto &transportInfo = lyra::RpcTransport::reflection_info;
  if (!transportInfo.replace_method<HasPartial>(
          "hasPartial", +[](const lyra::RpcTransportImpl &) { return true; }))
    return 6;
  const bool hookedPartial = transport.hasPartial();
  if (!transportInfo.restore_method<HasPartial>("hasPartial") ||
      !hookedPartial || transport.hasPartial())
    return 7;

  const auto &info = ReflectedCommands::reflection_info;
  const auto &methods = info.find("ping");
  if (methods.size() != 1)
    return 1;
  QByteArray (*ping)(int) = methods.front()->target<QByteArray(int)>();
  if (!ping)
    return 2;
  auto request = ping(42);
  auto payload = lyra::takeFrame(request);
  if (!payload || !request.isEmpty())
    return 3;
  lyra::RpcChannel server;
  const auto response = server.dispatch(lyra::bytes(*payload));
  const auto [reply, end] = maotl::unpacker<maotl::rpc_response>(response);
  if (end != response.size() || reply.request_id != 42 || reply.error_code != 0)
    return 4;
  const auto [result, consumed] = maotl::unpacker<std::string>(reply.content);
  return result == "pong" && consumed == reply.content.size() ? 0 : 5;
}

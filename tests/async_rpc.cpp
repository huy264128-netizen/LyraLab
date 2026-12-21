#include <LyraLab/async_rpc.hpp>
#include <QCoreApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QTimer>
#include <array>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <QFile>
#include <QThread>
#include <unistd.h>

namespace ipc_test_commands {
struct Echo {
  using result_type = std::string;
  std::string text;
  result_type execcmd() { return text; }
};
} // namespace ipc_test_commands

using EchoChannel = maotl::rpc_channel<^^ipc_test_commands>;
static constexpr int echoCount = 24;

static int runEcho() {
  // Force the parent's non-blocking pipe to fill before consuming requests.
  QThread::msleep(100);
  QFile input, output;
  if (!input.open(STDIN_FILENO, QIODevice::ReadOnly | QIODevice::Unbuffered) ||
      !output.open(STDOUT_FILENO, QIODevice::WriteOnly | QIODevice::Unbuffered))
    return 1;

  EchoChannel channel;
  lyra::RpcTransport transport;
  std::vector<std::byte> scratch;
  int received = 0;
  while (received < echoCount) {
    if (transport.readFrom(input) <= 0)
      return 2;
    while (auto packet = transport.popPacket()) {
      transport.enqueue(channel.dispatch(lyra::rpcPayload(*packet, scratch)));
      if (!transport.writeTo(output))
        return 3;
      ++received;
    }
  }
  // Exit directly after writing the last response, without another handshake.
  return 0;
}
#endif

using Client = lyra::AsyncRpcProcess<lyra::RpcChannel>;
using namespace std::chrono_literals;

template <typename T> static bool await(const QFuture<T> &future) {
  QEventLoop loop;
  QFutureWatcher<T> watcher;
  QTimer timeout;
  timeout.setSingleShot(true);
  QObject::connect(&watcher, &QFutureWatcher<T>::finished, &loop,
                   &QEventLoop::quit);
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  watcher.setFuture(future);
  if (!future.isFinished()) {
    timeout.start(3000);
    loop.exec();
  }
  return future.isFinished();
}

template <typename T> static bool failed(QFuture<T> future) {
  if (!await(future))
    return false;
  try {
    future.waitForFinished();
  } catch (const std::exception &) {
    return true;
  }
  return false;
}

struct VoidCommand {
  using result_type = void;
};

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
static bool testNativePipes() {
  using EchoClient = lyra::AsyncRpcProcess<EchoChannel>;
  const auto executable = QCoreApplication::applicationFilePath();
  EchoClient client(executable, {"--echo"});
  auto echo = client.bind<ipc_test_commands::Echo>(5s);
  std::array<QFuture<std::string>, echoCount> calls;
  for (int i = 0; i < echoCount; ++i)
    calls[i] = echo(std::string(lyra::maxFrameSize - 36, char('a' + i)));
  for (int i = 0; i < echoCount; ++i) {
    if (!await(calls[i]) ||
        calls[i].result() !=
            std::string(lyra::maxFrameSize - 36, char('a' + i)))
      return false;
  }

  // The peer closes stdin but keeps stdout open. A large queued write must
  // fail with EPIPE instead of terminating the client with SIGPIPE.
  EchoClient closedInput(executable, {"--closed-input"});
  for (auto &call : calls)
    call = closedInput.call(
        ipc_test_commands::Echo{std::string(lyra::maxFrameSize - 36, 'x')},
        30s);
  for (const auto &call : calls)
    if (!failed(call))
      return false;

  // A truncated frame followed by EOF must fail without waiting for the RPC
  // deadline, even if the process is still alive.
  Client truncated(executable, {"--truncated"});
  auto call = truncated.call(lyra::commands::Ping{}, 30s);
  return failed(call);
}
#endif

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
  if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--echo")
    return runEcho();
  if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--closed-input") {
    ::close(STDIN_FILENO);
    return app.exec();
  }
  if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--truncated") {
    const char header[] = {40, 0};
    if (::write(STDOUT_FILENO, header, sizeof(header)) != sizeof(header))
      return 1;
    ::close(STDOUT_FILENO);
    return app.exec();
  }
#endif
  if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--silent") {
    // Keep the process alive without replying to exercise RPC timeouts.
    return app.exec();
  }
  if (argc != 2)
    return 1;

  const auto helper = QString::fromLocal8Bit(argv[1]);
  Client client(helper);
  auto ping = client.bind<lyra::commands::Ping>();
  std::array<QFuture<std::string>, 5> calls;
  for (auto &future : calls)
    future = ping();
  for (auto &future : calls) {
    if (!await(future) || future.result() != "pong")
      return 2;
  }

  // Remote failures resolve the corresponding future without interfering with
  // another outstanding request.
  auto unknown = client.call(99, VoidCommand{});
  auto valid = ping();
  if (!failed(unknown) || !await(valid) || valid.result() != "pong")
    return 3;

  if (!failed(client.call(lyra::commands::Ping{}, 0ms)))
    return 4;

  Client silent(QCoreApplication::applicationFilePath(), {"--silent"});
  auto shortCall = silent.call(lyra::commands::Ping{}, 30ms);
  auto longerCall = silent.call(lyra::commands::Ping{}, 1000ms);
  if (!failed(shortCall) || longerCall.isFinished())
    return 5;
  silent.stop();
  if (!failed(longerCall))
    return 6;

  Client missing(helper + ".missing");
  if (!failed(missing.call(lyra::commands::Ping{})))
    return 7;
  missing.reconfigure(helper);
  auto recovered = missing.call(lyra::commands::Ping{});
  if (!await(recovered) || recovered.result() != "pong")
    return 7;

  Client starting(QCoreApplication::applicationFilePath(), {"--silent"});
  auto interrupted = starting.call(lyra::commands::Ping{});
  starting.stop();
  if (!failed(interrupted))
    return 7;
  starting.reconfigure(helper);
  auto afterStop = starting.call(lyra::commands::Ping{});
  if (!await(afterStop) || afterStop.result() != "pong")
    return 7;

  // A new process can serve requests again after an earlier one was stopped.
  client.stop();
  QEventLoop loop;
  QTimer poll, timeout;
  QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
    if (!client.isStopping())
      loop.quit();
  });
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  if (client.isStopping()) {
    poll.start(5);
    timeout.setSingleShot(true);
    timeout.start(3000);
    loop.exec();
  }
  if (client.isStopping())
    return 8;
  auto restarted = ping();
  if (!await(restarted) || restarted.result() != "pong")
    return 8;

  client.reconfigure(QString::fromLocal8Bit(argv[1]), {});
  auto reconfigured = ping();
  if (!await(reconfigured) || reconfigured.result() != "pong")
    return 9;
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
  if (!testNativePipes())
    return 10;
#endif
  return 0;
}

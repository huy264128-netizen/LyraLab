#include <LyraLab/async_rpc.hpp>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <iostream>
#include <vector>

static void require(bool condition) {
  if (!condition)
    throw std::runtime_error("benchmark failed");
}

static auto legacyRequest(int id) {
  return QJsonDocument(
             QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", "ping"}})
             .toJson(QJsonDocument::Compact) +
         '\n';
}

static bool legacyValid(const QByteArray &line, int id) {
  const auto obj = QJsonDocument::fromJson(line).object();
  return obj.value("jsonrpc") == "2.0" && obj.value("id") == id &&
         obj.value("result") == "pong" && !obj.contains("error");
}

enum class Mode { Json, ContiguousRpc, BlockRpc };

// Measure the asynchronous client used by Desktop against the same Helper.
// This mode can also be compiled against the pre-native-pipe client.
static void benchAsyncClient(const QString &path) {
  lyra::AsyncRpcProcess<lyra::RpcChannel> client(path);
  auto ping = client.bind<lyra::commands::Ping>();
  constexpr int count = 20000;
  for (int batch : {1, 128}) {
    auto exchange = [&](int n) {
      std::vector<QFuture<std::string>> calls;
      calls.reserve(batch);
      QFutureWatcher<std::string> watcher;
      QEventLoop loop;
      QObject::connect(&watcher, &QFutureWatcher<std::string>::finished, &loop,
                       &QEventLoop::quit);
      for (int start = 0; start < n; start += batch) {
        calls.clear();
        for (int j = 0; j < std::min(batch, n - start); ++j)
          calls.push_back(ping());
        watcher.setFuture(calls.back());
        if (!calls.back().isFinished())
          loop.exec();
        for (auto &call : calls)
          require(call.isFinished() && call.result() == "pong");
      }
    };
    exchange(1024);
    for (int run = 0; run < 5; ++run) {
      QElapsedTimer timer;
      timer.start();
      exchange(count);
      const double ms = timer.nsecsElapsed() / 1000000.0;
      std::cout << "async-client batch=" << batch << " ms=" << ms
                << " us/op=" << ms * 1000 / count
                << " req/s=" << count * 1000 / ms << std::endl;
    }
  }
}

static double bench(const QString &path, Mode mode, int count, int batch,
                    int warmup, qint64 &sentBytes, qint64 &receivedBytes) {
  QProcess helper;
  helper.start(path);
  require(helper.waitForStarted(3000));
  lyra::RpcChannel rpc;
  auto ping = rpc.bind<lyra::commands::Ping>();
  QByteArray incoming;
  lyra::RpcTransport transport;
  std::vector<std::byte> scratch;
  const bool binary = mode != Mode::Json;
  int id = 0;
  auto exchange = [&](int n, bool measure) {
    for (int start = 0; start < n;) {
      const int size = std::min(batch, n - start);
      QByteArray outbound;
      std::vector<maotl::rpc_call<std::string>> calls;
      if (binary)
        calls.reserve(size);
      for (int j = 0; j < size; ++j) {
        if (binary) {
          calls.push_back(ping());
          if (mode == Mode::BlockRpc) {
            transport.enqueue(calls.back().bytes);
            if (measure)
              sentBytes += lyra::frameHeaderSize + calls.back().bytes.size();
          } else {
            outbound += lyra::frame(calls.back().bytes);
          }
        } else {
          outbound += legacyRequest(id + j + 1);
        }
      }
      if (mode == Mode::BlockRpc) {
        require(transport.writeTo(helper));
      } else {
        require(helper.write(outbound) == outbound.size());
        if (measure)
          sentBytes += outbound.size();
      }
      int received = 0;
      auto complete = [&](std::span<const std::byte> payload) {
        require(rpc.receive(payload));
        require(calls.at(received).result.get() == "pong");
        ++received;
      };
      while (received < size) {
        if (mode == Mode::BlockRpc) {
          while (helper.bytesAvailable() > 0) {
            const auto count = transport.readFrom(helper);
            require(count > 0);
            if (measure)
              receivedBytes += count;
            while (auto packet = transport.popPacket())
              complete(lyra::rpcPayload(*packet, scratch));
          }
        } else if (binary) {
          auto chunk = helper.readAllStandardOutput();
          if (measure)
            receivedBytes += chunk.size();
          incoming += chunk;
          while (auto payload = lyra::takeFrame(incoming))
            complete(lyra::bytes(*payload));
        } else {
          while (helper.canReadLine()) {
            const auto line = helper.readLine();
            if (measure)
              receivedBytes += line.size();
            require(legacyValid(line, id + received + 1));
            ++received;
          }
        }
        if (received < size)
          require(helper.waitForReadyRead(3000));
      }
      id += size;
      start += size;
    }
  };
  exchange(warmup, false);
  QElapsedTimer timer;
  timer.start();
  exchange(count, true);
  const double ms = timer.nsecsElapsed() / 1000000.0;
  helper.closeWriteChannel();
  require(helper.waitForFinished(3000) && helper.exitCode() == 0);
  return ms;
}

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  if (argc == 3 && QString::fromLocal8Bit(argv[2]) == "--async-client") {
    benchAsyncClient(QString::fromLocal8Bit(argv[1]));
    return 0;
  }
  if (argc != 3 &&
      (argc != 4 || QString::fromLocal8Bit(argv[3]) != "--binary-baseline"))
    return 1;
  const auto baseline = argc == 4 ? Mode::ContiguousRpc : Mode::Json;
  constexpr int count = 20000;
  for (int batch : {1, 128}) {
    for (int run = 0; run < 5; ++run) {
      for (bool blocks : {bool(run % 2), !bool(run % 2)}) {
        qint64 sent = 0, received = 0;
        const auto ms = bench(QString::fromLocal8Bit(argv[blocks ? 2 : 1]),
                              blocks ? Mode::BlockRpc : baseline, count, batch,
                              1024, sent, received);
        std::cout << (blocks ? "block-rpc"
                             : (baseline == Mode::Json ? "json" : "qt-rpc"))
                  << " batch=" << batch << " ms=" << ms
                  << " us/op=" << ms * 1000 / count
                  << " req/s=" << count * 1000 / ms
                  << " tx=" << double(sent) / count
                  << " rx=" << double(received) / count << std::endl;
      }
    }
  }
}

#pragma once

#include <LyraLab/process_io.hpp>
#include <QFuture>
#include <QProcess>
#include <QPromise>
#include <QSignalBlocker>
#include <QStringList>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <exception>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace lyra {
// Runs on the owning Qt thread. Only the returned futures leave this object.
template <typename Channel> struct AsyncRpcProcess : QObject {
  using Milliseconds = std::chrono::milliseconds;
  static constexpr Milliseconds defaultTimeout{3000};

  explicit AsyncRpcProcess(QString program, QStringList arguments = {},
                           QObject *parent = nullptr)
      : QObject(parent),
        io(process, [this] { readAvailable(); }, [this] { flush(); }) {
    process.setProgram(std::move(program));
    process.setArguments(std::move(arguments));
    deadlineTimer.setSingleShot(true);
    deadlineTimer.setTimerType(Qt::PreciseTimer);
    connect(&process, &QProcess::started, this, [this] {
      if (!stopping) {
        io.started();
        flush();
      } else
        process.kill();
    });
    connect(&process, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError processError) {
              // finished() drains any complete final responses, including on a
              // crash.
              if (!stopping && processError != QProcess::Crashed)
                failConnection(error(process.errorString().toStdString()));
            });
    connect(&process, &QProcess::finished, this, [this] {
      const bool drain = !stopping;
      stopping = true;
      if (drain)
        readAvailable(true);
      stopping = true;
      io.close();
      failPending(error("Helper exited"));
      transport.clear();
      stopping = false;
    });
    connect(&deadlineTimer, &QTimer::timeout, this, [this] { expire(); });
  }

  ~AsyncRpcProcess() override {
    process.disconnect(this);
    deadlineTimer.stop();
    stopping = true;
    failPending(error("RPC connection closed"));
    io.closeWrite();
    if (process.state() != QProcess::NotRunning &&
        !process.waitForFinished(500)) {
      process.kill();
      process.waitForFinished(500);
    }
    io.close();
  }

  void stop() { failConnection(error("RPC connection stopped")); }
  bool isStopping() const noexcept { return stopping; }

  void reconfigure(QString program, QStringList arguments = {}) {
    if (process.state() != QProcess::NotRunning) {
      QSignalBlocker blocker(process);
      deadlineTimer.stop();
      stopping = true;
      failPending(error("RPC connection reconfigured"));
      transport.clear();
      io.closeWrite();
      if (!process.waitForFinished(500)) {
        process.kill();
        process.waitForFinished(500);
      }
      io.close();
      stopping = process.state() != QProcess::NotRunning;
    } else {
      failPending(error("RPC connection reconfigured"));
      transport.clear();
      io.close();
      stopping = false;
    }
    process.setProgram(std::move(program));
    process.setArguments(std::move(arguments));
  }

  template <typename Command>
  [[nodiscard]] QFuture<typename Command::result_type>
  call(const Command &command, Milliseconds timeout = defaultTimeout) {
    return submit<typename Command::result_type>(
        [&] { return channel.call(command); }, timeout);
  }

  template <typename Command>
  [[nodiscard]] QFuture<typename Command::result_type>
  call(std::uint64_t commandId, const Command &command,
       Milliseconds timeout = defaultTimeout) {
    return submit<typename Command::result_type>(
        [&] { return channel.call(commandId, command); }, timeout);
  }

  template <typename Command>
  [[nodiscard]] auto bind(Milliseconds timeout = defaultTimeout) & {
    return [this, timeout](auto &&...args) {
      return call(Command{std::forward<decltype(args)>(args)...}, timeout);
    };
  }

  template <typename Command>
  [[nodiscard]] auto bind(std::uint64_t commandId,
                          Milliseconds timeout = defaultTimeout) & {
    return [this, commandId, timeout](auto &&...args) {
      return call(commandId, Command{std::forward<decltype(args)>(args)...},
                  timeout);
    };
  }

private:
  using Clock = std::chrono::steady_clock;
  using Deadlines = std::multimap<Clock::time_point, std::uint64_t>;

  struct Pending {
    Deadlines::iterator deadline;
    std::function<void()> complete;
  };

  template <typename Result> struct CallState {
    QPromise<Result> promise;
    std::future<Result> result;

    void complete() {
      try {
        if constexpr (std::is_void_v<Result>)
          result.get();
        else
          promise.addResult(result.get());
      } catch (...) {
        promise.setException(std::current_exception());
      }
      promise.finish();
    }
  };

  QProcess process;
  detail::RpcProcessIo io;
  QTimer deadlineTimer;
  Channel channel;
  RpcTransport transport;
  std::vector<std::byte> scratch;
  Deadlines deadlines;
  std::map<std::uint64_t, Pending> pending;
  std::uint64_t lastIssuedId = 0;
  bool stopping = false;
  bool readScheduled = false;

  static std::exception_ptr error(const std::string &message) {
    return std::make_exception_ptr(std::runtime_error(message));
  }

  template <typename Result, typename MakeCall>
  QFuture<Result> submit(MakeCall makeCall, Milliseconds timeout) {
    auto state = std::make_shared<CallState<Result>>();
    state->promise.start();
    auto future = state->promise.future();
    std::optional<std::uint64_t> id;
    bool tracked = false;
    try {
      if (stopping)
        throw std::runtime_error("RPC connection is stopping");
      if (timeout <= Milliseconds::zero() ||
          timeout.count() > std::numeric_limits<int>::max())
        throw std::invalid_argument("Invalid RPC timeout");
      if (process.state() == QProcess::NotRunning)
        transport.clear();
      auto request = makeCall();
      id = request.request_id;
      lastIssuedId = *id;
      state->result = std::move(request.result);
      auto deadline = deadlines.emplace(Clock::now() + timeout, *id);
      try {
        pending.emplace(*id, Pending{deadline, [state] { state->complete(); }});
      } catch (...) {
        deadlines.erase(deadline);
        throw;
      }
      tracked = true;
      transport.enqueue(request.bytes);
      scheduleTimeout();
      if (process.state() == QProcess::NotRunning)
        io.start();
      else if (process.state() == QProcess::Running)
        flush();
    } catch (...) {
      const auto failure = std::current_exception();
      if (tracked) {
        failConnection(failure);
      } else {
        if (id)
          channel.cancel(*id, failure);
        state->promise.setException(failure);
        state->promise.finish();
      }
    }
    return future;
  }

  void scheduleTimeout() {
    if (deadlines.empty()) {
      deadlineTimer.stop();
      return;
    }
    const auto remaining = std::chrono::ceil<Milliseconds>(
        deadlines.begin()->first - Clock::now());
    deadlineTimer.start(static_cast<int>(std::clamp<Milliseconds::rep>(
        remaining.count(), 0, std::numeric_limits<int>::max())));
  }

  void complete(std::uint64_t id) {
    auto entry = pending.extract(id);
    if (entry.empty())
      return;
    deadlines.erase(entry.mapped().deadline);
    entry.mapped().complete();
  }

  void expire() {
    const auto failure = error("RPC request timed out");
    while (!deadlines.empty() && deadlines.begin()->first <= Clock::now()) {
      const auto id = deadlines.begin()->second;
      channel.cancel(id, failure);
      complete(id);
    }
    scheduleTimeout();
  }

  void failPending(std::exception_ptr failure) {
    deadlineTimer.stop();
    while (!pending.empty()) {
      const auto id = pending.begin()->first;
      channel.cancel(id, failure);
      complete(id);
    }
  }

  void failConnection(std::exception_ptr failure, bool drain = false) {
    stopping = true;
    if (drain)
      readAvailable(true);
    io.close();
    failPending(failure);
    transport.clear();
    if (process.state() != QProcess::NotRunning)
      process.kill();
    else
      stopping = false;
  }

  void flush() {
    if (stopping)
      return;
    try {
      io.write(transport);
    } catch (...) {
      // The peer may have written final responses before closing its input.
      failConnection(std::current_exception(), true);
    }
  }

  void readAvailable(bool draining = false) {
    if (stopping && !draining)
      return;
    try {
      int reads = 0;
      while (!stopping || draining) {
        const auto count = io.read(transport);
        if (!count)
          return;
        if (*count == 0) {
          if (transport.hasPartial())
            throw std::runtime_error("Truncated Helper response");
          if (!draining)
            failConnection(error("Helper closed its output"));
          return;
        }
        while (auto packet = transport.popPacket()) {
          const auto payload = rpcPayload(*packet, scratch);
          const auto id = maotl::unpacker<std::uint64_t>(payload).first;
          if (channel.receive(payload)) {
            complete(id);
            scheduleTimeout();
          } else if (id == 0 || id > lastIssuedId) {
            throw std::invalid_argument("Unexpected RPC response");
          }
          // A response to a canceled or completed request may arrive late.
        }
        if (!draining && ++reads == 64) {
          // Yield to the event loop so other RPC deadlines can run even
          // while the peer continuously supplies data.
          if (!readScheduled) {
            readScheduled = true;
            QTimer::singleShot(0, this, [this] {
              readScheduled = false;
              if (process.state() == QProcess::Running)
                readAvailable();
            });
          }
          return;
        }
      }
    } catch (...) {
      failConnection(std::current_exception());
    }
  }
};
} // namespace lyra

#include "cdp/channel.hpp"

#include <QPointer>
#include <QTimer>
#include <limits>
#include <stdexcept>
#include <utility>

namespace lyra::desktop::browser {

CdpChannel::~CdpChannel() { close(); }

void CdpChannel::request(std::string method, QJsonObject params,
                         CdpCallback callback, CdpGuard guard) {
  if (!callback)
    throw std::invalid_argument("CDP callback is required");
  if (closed) {
    callback(std::unexpected("Browser tab closed"));
    return;
  }
  if (guard && !guard()) {
    callback(std::unexpected("Page access revoked"));
    return;
  }
  do {
    sequence = sequence == std::numeric_limits<int>::max() ? 1 : sequence + 1;
  } while (calls.contains(sequence));
  const int id = sequence;
  auto *timer = new QTimer(this);
  timer->setSingleShot(true);
  connect(timer, &QTimer::timeout, this, [this, id] {
    complete(id, std::unexpected("CDP request timed out"));
  });
  calls.insert(id, {std::move(callback), timer});
  timer->start(10000);
  if (isReady()) {
    send(id, method, params);
    return;
  }
  queued.insert(id, {std::move(method), std::move(params), std::move(guard)});
  if (queued.size() == 1)
    open();
}

void CdpChannel::flush() {
  const QPointer self(this);
  const auto waiting = std::exchange(queued, {});
  for (auto it = waiting.cbegin(); it != waiting.cend(); ++it) {
    if (!self)
      return;
    if (!pending(it.key()))
      continue;
    if (it->guard && !it->guard()) {
      complete(it.key(), std::unexpected("Page access revoked"));
      continue;
    }
    send(it.key(), it->method, it->params);
  }
}

void CdpChannel::complete(int id, CdpResult result) {
  queued.remove(id);
  auto call = calls.take(id);
  if (!call.callback)
    return;
  call.timer->stop();
  call.timer->deleteLater();
  // Keep exceptions from escaping a Qt signal, a COM callback or teardown.
  try {
    call.callback(std::move(result));
  } catch (const std::exception &error) {
    qWarning("CDP callback failed: %s", error.what());
  } catch (...) {
    qWarning("CDP callback failed");
  }
}

void CdpChannel::failPending(const std::string &error) {
  // A callback can start another operation or close the window.
  const QPointer self(this);
  const auto ids = calls.keys();
  for (auto id : ids) {
    if (!self)
      return;
    complete(id, std::unexpected(error));
  }
}

void CdpChannel::close() {
  closed = true;
  failPending("Browser tab closed");
}

} // namespace lyra::desktop::browser

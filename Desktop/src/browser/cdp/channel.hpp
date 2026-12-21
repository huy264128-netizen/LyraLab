#pragma once

#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <expected>
#include <functional>
#include <string>

class QTimer;

namespace lyra::desktop::browser {

using CdpResult = std::expected<QJsonObject, std::string>;
using CdpCallback = std::function<void(CdpResult)>;
using CdpGuard = std::function<bool()>;

// One channel per tab, used on the owning GUI thread. Platform adapters only
// send requests and match responses. Deadlines and completion live here.
class CdpChannel : public QObject {
public:
  using QObject::QObject;
  ~CdpChannel() override;

  void request(std::string method, QJsonObject params, CdpCallback callback,
               CdpGuard guard = {});
  void close();

protected:
  virtual bool isReady() const = 0;
  virtual void open() = 0;
  virtual void send(int id, const std::string &method,
                    const QJsonObject &params) = 0;
  void flush();
  void complete(int id, CdpResult result);
  void failPending(const std::string &error);
  bool pending(int id) const { return calls.contains(id); }

private:
  struct Call {
    CdpCallback callback;
    QTimer *timer;
  };
  struct Command {
    std::string method;
    QJsonObject params;
    CdpGuard guard;
  };
  QMap<int, Command> queued;
  QHash<int, Call> calls;
  int sequence = 0;
  bool closed = false;
};

} // namespace lyra::desktop::browser

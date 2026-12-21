#pragma once

#include "agent/types/restoredMessage.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QObject>
#include <cstdint>
#include <mutex>
#include <vector>

namespace lyra::desktop {

struct ToRecord {
  std::uint64_t sequence{};
  QUuid sessionId;
  QUuid agentId;
  RestoredInput input;
  std::string workingDirectory;
};

// Model-facing projection, shared by paging and record_read.
QJsonObject dreamMessage(const RestoredMessage &message);

using RecordBatch = std::vector<ToRecord>;

class RecordNotifications : public QObject {
  Q_OBJECT
signals:
  void available();
};

class RecordQueueImpl {
public:
  struct Init {
    QString directory;
    std::uint64_t consumed;
  };
  RecordQueueImpl() = default;
  explicit RecordQueueImpl(Init init);

  void push(ToRecord record);
  // Single consumer only, after releasing any borrowed batch.
  void reloadAfter(std::uint64_t consumed);
  // Single consumer only. Producers never touch this buffer. References to
  // its elements are valid up to the matching commit.
  const RecordBatch &acquire();
  bool commit(std::uint64_t through);
  RecordNotifications &notifications() noexcept { return notifier; }

private:
  std::mutex mutex;
  QString journalPath;
  std::uint64_t sequence = 0;
  std::vector<ToRecord> pending;
  RecordBatch active;
  RecordNotifications notifier;
};

using RecordQueue = maotl::reflectable<RecordQueueImpl, "RecordQueue">;

} // namespace lyra::desktop

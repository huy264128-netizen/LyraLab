#pragma once

#include "memoryTypes.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>

#include <QObject>
#include <QString>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lyra::desktop {

class MemoryNotifications : public QObject {
  Q_OBJECT
signals:
  void noteAppended();
  void rolledBack();
};

MemorySearchResult
searchMemory(const MemorySnapshot &snapshot,
             const std::vector<MemoryNote> &notes,
             const std::unordered_set<std::string> &mutedIds,
             const std::unordered_set<std::uint64_t> &mutedNotes,
             const MemoryQuery &query);

class MemoryStoreImpl {
public:
  static QString defaultDirectory();

  struct Open {
    QString directory;
    std::optional<std::uint64_t> recoveryRevision;
  };
  MemoryStoreImpl();
  explicit MemoryStoreImpl(Open options);
  explicit MemoryStoreImpl(QString directory);
  ~MemoryStoreImpl();
  MemoryStoreImpl(const MemoryStoreImpl &) = delete;
  MemoryStoreImpl &operator=(const MemoryStoreImpl &) = delete;

  QString storageDirectory() const;
  std::shared_ptr<const MemorySnapshot> activeSnapshot() const;
  MemorySnapshot cloneSnapshot() const;
  std::uint64_t publishSnapshot(MemorySnapshot nextSnapshot);
  std::uint64_t publishIfCurrent(MemorySnapshot nextSnapshot);
  std::uint64_t rollbackToRevision(std::uint64_t targetRevision);
  MemoryNotifications &notifications() noexcept;
  std::uint64_t publishDream(MemorySnapshot snapshot,
                             const PinnedMemoryContext &base);
  MemoryNote appendNote(MemoryNote note);
  std::vector<MemoryNote> pendingNotes(std::uint64_t afterWatermark) const;
  std::optional<MemoryEntry> readEntry(const std::string &id) const;
  std::optional<MemoryNote> readNote(std::uint64_t seq) const;
  MemorySearchResult search(const MemoryQuery &query) const;
  bool forget(const std::string &identifier);
  bool forgetVisible(const std::string &identifier, const MemoryAccess &access);
  PinnedMemoryContext pinContext(const std::string &workingDirectory) const;
  void reload();

private:
  std::uint64_t publish(MemorySnapshot nextSnapshot,
                        const PinnedMemoryContext *base, bool checkRevision);
  bool forgetImpl(const std::string &identifier, const MemoryAccess *access);
  struct State;
  std::unique_ptr<State> state;
};

using MemoryStore = maotl::reflectable<MemoryStoreImpl, "MemoryStore">;

// A borrowed view of the live store. Keep the reflected writer and its
// notification objects private, including when callers copy the view.
class MemoryView final {
public:
  std::shared_ptr<const MemorySnapshot> activeSnapshot() const {
    return store.activeSnapshot();
  }
  std::optional<MemoryEntry> readEntry(const std::string &id) const {
    return store.readEntry(id);
  }
  std::optional<MemoryNote> readNote(std::uint64_t seq) const {
    return store.readNote(seq);
  }
  MemorySearchResult search(const MemoryQuery &query) const {
    return store.search(query);
  }
  PinnedMemoryContext pinContext(const std::string &workingDirectory) const {
    return store.pinContext(workingDirectory);
  }

private:
  friend class DreamJobImpl;
  explicit MemoryView(const MemoryStore &memory) : store(memory) {}
  const MemoryStore &store;
};

} // namespace lyra::desktop

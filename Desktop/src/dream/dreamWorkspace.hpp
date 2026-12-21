#pragma once

#include "dream/recordQueue.hpp"
#include "memory/memoryStore.hpp"
#include <unordered_map>

namespace lyra::desktop {

struct DreamSource {
  MemoryEvidence evidence;
  MemoryScope scope;
  std::string scopeId;
  std::string pageId;
  std::uint64_t noteSeq = 0;
};

class DreamWorkspaceImpl {
public:
  struct Init {
    PinnedMemoryContext base;
    const RecordBatch &records;
  };

  explicit DreamWorkspaceImpl(Init init);
  const MemorySnapshot &snapshot() const { return draft; }
  const PinnedMemoryContext &input() const { return base; }
  const RecordBatch &records() const { return batch; }
  const std::vector<std::string> &notePages() const { return stagedNotes; }
  void setSources(std::vector<DreamSource> page);
  MemorySearchResult search(const MemoryQuery &query) const;
  std::string create(std::string title, std::string content, MemoryKind kind,
                     std::size_t source);
  void update(std::string id, std::optional<std::string> title,
              std::optional<std::string> content, std::optional<bool> pinned,
              std::optional<std::size_t> source);
  void erase(std::string id, std::string mergeInto);
  MemorySnapshot finish();

private:
  const DreamSource &sourceAt(std::size_t index) const;
  std::string remember(MemoryEntry entry);
  PinnedMemoryContext base;
  const RecordBatch &batch;
  MemorySnapshot draft;
  void rebuildIndex();
  std::unordered_map<std::size_t, std::vector<std::size_t>> duplicates;
  std::vector<std::string> stagedNotes;
  std::vector<DreamSource> sources;
};

using DreamWorkspace = maotl::reflectable<DreamWorkspaceImpl, "DreamWorkspace">;

} // namespace lyra::desktop

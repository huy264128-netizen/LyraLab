#pragma once

#include "agent/types/modelTypes.hpp"
#include "dream/recordQueue.hpp"
#include "memory/memoryStore.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QFuture>
#include <memory>
#include <optional>
#include <utility>

namespace lyra {
struct GlobalContext;
namespace desktop {

class DreamJobImpl {
public:
  struct Init {
    GlobalContext &global;
    QString directory;
    std::optional<std::uint64_t> recoveryRevision;

  private:
    friend struct ::lyra::GlobalContext;
    Init(GlobalContext &owner, QString path,
         std::optional<std::uint64_t> recovery)
        : global(owner), directory(std::move(path)),
          recoveryRevision(recovery) {}
  };
  explicit DreamJobImpl(Init init);
  ~DreamJobImpl();

  // Bind the real provider only on the GlobalContext thread.
  void start(ModelSpec model);
  bool started() const noexcept;
  bool busy() const noexcept;
  const MemoryView &memory() const noexcept;

  // Concurrent producers pass owned data. Completion means the storage
  // operation succeeded, independently of subsequent model inference.
  QFuture<void> submitRecord(ToRecord record);
  QFuture<MemoryNote> submitNote(MemoryNote note);
  QFuture<bool> submitForget(std::string id, MemoryAccess access);
  QFuture<std::uint64_t> rollback(std::uint64_t revision);

private:
  struct State;
  std::unique_ptr<State> state;
};

using DreamJob = maotl::reflectable<DreamJobImpl, "DreamJob">;

} // namespace desktop
} // namespace lyra

#pragma once

#include "agentNotifications.hpp"
#include "agentSnapshot.hpp"
#include "contextBuilder.hpp"
#include "page/pageTypes.hpp"
#include "tool/toolFwd.hpp"
#include "types/providerTypes.hpp"
#include "types/streamTypes.hpp"

#include <QFutureWatcher>
#include <QMetaObject>
#include <QPointer>
#include <array>
#include <deque>
#include <limits>
#include <list>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace lyra {
class session;
class SessionImpl;
} // namespace lyra

namespace lyra::desktop {

class AgentImpl;
using Agent = maotl::reflectable<AgentImpl, "Agent">;

class AgentImpl {
public:
  struct Init {
    session &owner;
    std::vector<tool> tools;
  };

  explicit AgentImpl(Init init);
  ~AgentImpl();

  AgentImpl(const AgentImpl &) = delete;
  AgentImpl &operator=(const AgentImpl &) = delete;
  AgentImpl(AgentImpl &&) = delete;
  AgentImpl &operator=(AgentImpl &&) = delete;

  const std::vector<tool> &tools() const noexcept { return availableTools; }
  const std::vector<PageId> &heldPageIds() const noexcept { return usingPages; }
  // Pinned for the model round. Check the actual holder before acting.
  PageTypeMask pageTypeMask() const;
  bool hasPageType(PageType type) const {
    return pageTypeMask().testFlag(type);
  }

  QUuid agentId() const noexcept { return identity; }
  session &owningSession() noexcept { return ownerSession; }
  const session &owningSessionView() const noexcept { return ownerSession; }
  History &history() noexcept { return agentHistory; }
  const History &historyView() const noexcept { return agentHistory; }

  void setModel(ModelSpec model);
  void clearModel();
  const std::optional<ModelSpec> &model() const noexcept {
    return selectedModel;
  }

  AgentStateKind state() const noexcept;
  const AgentState &stateData() const noexcept { return machine; }
  AgentNotifications &notifications() noexcept { return notifier; }
  const std::vector<AsyncToolTask> &asyncTasks() const noexcept {
    compactTasks();
    return tasks;
  }
  std::size_t activeToolCount() const noexcept;
  std::vector<ToolDefinition> toolDefinitions() const;
  bool resumePending() const noexcept { return pendingResume; }
  AgentSnapshot snapshot() const;
  void restore(AgentSnapshot snapshot, std::optional<ModelSpec> model);

  bool submit(AgentInput input);
  bool resume(GenerationOptions options);
  void cancel();
  bool resetContext();
  void dispatch(AgentEvent event);

private:
  friend class ::lyra::SessionImpl;
  friend class WindowManagerImpl;

  struct RunContext {
    std::uint64_t id;
    std::uint64_t nextRound = 0;
    GenerationOptions options;
    PinnedMemoryContext memory{};
    RunSettings settings;
    std::unordered_set<std::string> roundTools{};
    PageTypeMask pageTypes{};
  };

  template <typename Signal, typename... Args>
  void notify(Signal signal, Args... args) {
    QMetaObject::invokeMethod(
        &notifier,
        [this, signal, ... args = std::move(args)]() mutable {
          (notifier.*signal)(std::move(args)...);
        },
        Qt::QueuedConnection);
  }

  Agent &self() const;
  void deliver(AgentEvent event);
  void queueEvent(AgentEvent event);
  void processEvent(AgentEvent event);
  void setState(AgentState next);
  void beginRun(AgentUserInput input);
  void beginResume(AgentResume input);
  void resumeWithInput(AgentUserInput input);
  void startRun(GenerationOptions options);
  void startModelRound();
  void retireModel(bool cancelRequest);
  void acceptModel(AgentModelFinished event);
  void failRun(LLMError error);
  void finishRun(const LLMOutput &output);
  void beginToolBatch(AgentRound round, QUuid messageId,
                      std::vector<ToolCall> calls);
  void launchTool(tool &implementation, ToolCall call, AgentRound round,
                  QUuid messageId, std::optional<std::string> taskId);
  ToolBatch *currentBatch() noexcept;
  const ToolBatch *currentBatchView() const noexcept;
  void acceptTool(AgentToolFinished event);
  void acceptAsyncTool(AgentAsyncToolFinished event);
  void advanceBatch();
  void commitBatch(const ToolBatch &batch);
  RestoredMessage storedBatch(const ToolBatch &batch) const;
  void beginCancellation();
  void finishCancellationIfReady();
  std::optional<ToolResult>
  takeReadyResult(const ToolCall &call,
                  const std::optional<std::string> &handle);

  session &ownerSession;
  Agent *selfWrapper = nullptr;
  std::vector<tool> availableTools;
  std::vector<PageId> usingPages;
  PageTypeMask heldTypes{};
  std::array<std::size_t, std::numeric_limits<std::uint32_t>::digits>
      heldTypeCounts{};
  QUuid identity = QUuid::createUuid();
  History agentHistory;
  ContextBuilder contextBuilder;
  std::optional<ProviderUse> providerUse;
  std::optional<ModelSpec> selectedModel;
  AgentState machine = AgentIdle{};
  bool dispatching = false;
  std::deque<AgentEvent> deferredEvents;
  std::optional<RunContext> run;
  bool pendingResume = false;
  std::optional<RunSettings> resumeSettings;
  std::optional<std::size_t> runHistoryStart;
  std::uint64_t nextRunId = 0;
  // Keep the externally visible vector in launch order. Slots are reclaimed
  // lazily so collecting a whole batch does not shift the tail for each task.
  using ReadyQueue = std::list<std::string>;
  struct TaskLocation {
    std::size_t offset;
    std::optional<ReadyQueue::iterator> ready;
  };
  mutable std::vector<AsyncToolTask> tasks;
  mutable std::unordered_map<std::string, TaskLocation> taskIndex;
  ReadyQueue readyResults;
  void compactTasks() const noexcept;
  void eraseTask(std::size_t offset);
  QPointer<LLMStream> activeStream;
  QPointer<QFutureWatcher<LLMOutput>> activeWatcher;
  AgentNotifications notifier;
};

} // namespace lyra::desktop

#pragma once

#include "agentState.hpp"

namespace lyra::desktop {

struct SavedModel {
  std::string providerId;
  std::string modelId;
};

struct SavedTool {
  std::string name;
  bool asynchronous = false;
};

struct SavedAsyncTask {
  std::string taskId;
  AgentRound origin;
  RestoredToolResult result;
  bool interrupted = false;
};

struct RunSettings {
  std::string workingDirectory;
  std::string projectId;
  bool injectMemory = true;
  bool recordRuns = true;
  std::uint64_t toolRounds = 0;
  std::uint64_t maxToolRounds = GenerationOptions{}.maxToolRounds;
};

struct AgentSnapshot {
  RestoredInput history;
  std::optional<SavedModel> model;
  std::vector<SavedTool> tools;
  // Completion order for yield after restoration; wait can select by task ID.
  std::vector<SavedAsyncTask> readyTasks;
  bool resumePending = false;
  QUuid agentId = QUuid::createUuid();
  std::optional<std::size_t> runHistoryStart;

  std::optional<RunSettings> runSettings;
  QJsonObject toJson() const;
  static AgentSnapshot fromJson(const QJsonObject &object);
  std::vector<QUuid> resourceIds() const;
};

} // namespace lyra::desktop

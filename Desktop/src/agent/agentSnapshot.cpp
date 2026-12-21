#include "agentSnapshot.hpp"
#include "types/persistentId.hpp"

#include <stdexcept>
#include <unordered_set>

namespace lyra::desktop {
namespace {

[[noreturn]] void invalid(const char *message) {
  throw std::invalid_argument(message);
}

std::string identifier(const QJsonObject &object, const char *key) {
  const auto value = object.value(key);
  if (!value.isString() || value.toString().isEmpty())
    invalid("Invalid snapshot identifier");
  return value.toString().toStdString();
}

QJsonArray array(const QJsonObject &object, const char *key) {
  const auto value = object.value(key);
  if (!value.isArray())
    invalid("Invalid snapshot array");
  return value.toArray();
}

bool boolean(const QJsonObject &object, const char *key) {
  const auto value = object.value(key);
  if (!value.isBool())
    invalid("Invalid snapshot boolean");
  return value.toBool();
}

std::uint64_t roundNumber(const QJsonObject &object, const char *key) {
  bool ok = false;
  const auto number = object.value(key).toString().toULongLong(&ok);
  if (!ok || number == 0)
    invalid("Invalid snapshot round number");
  return number;
}

} // namespace

QJsonObject AgentSnapshot::toJson() const {
  QJsonArray toolList;
  for (const auto &tool : tools) {
    toolList.append(QJsonObject{{"name", QString::fromUtf8(tool.name)},
                                {"async", tool.asynchronous}});
  }
  QJsonArray taskList;
  for (const auto &task : readyTasks) {
    taskList.append(
        QJsonObject{{"task_id", QString::fromUtf8(task.taskId)},
                    {"run_id", QString::number(task.origin.runId)},
                    {"round_id", QString::number(task.origin.roundId)},
                    {"interrupted", task.interrupted},
                    {"result", task.result.toJson()}});
  }
  QJsonObject object{{"agent_id", uuidString(agentId)},
                     {"history", history.toJson()},
                     {"tools", toolList},
                     {"ready_tasks", taskList},
                     {"resume_pending", resumePending}};
  if (runSettings) {
    const auto &s = *runSettings;
    object["run_settings"] = QJsonObject{
        {"working_directory", QString::fromUtf8(s.workingDirectory)},
        {"project_id", QString::fromUtf8(s.projectId)},
        {"inject_memory", s.injectMemory},
        {"record_runs", s.recordRuns},
        {"tool_rounds", QString::number(s.toolRounds)},
        {"max_tool_rounds", QString::number(s.maxToolRounds)}};
  }
  if (runHistoryStart)
    object["run_history_start"] = QString::number(*runHistoryStart);
  if (model) {
    object["model"] =
        QJsonObject{{"provider_id", QString::fromUtf8(model->providerId)},
                    {"model_id", QString::fromUtf8(model->modelId)}};
  }
  return object;
}

AgentSnapshot AgentSnapshot::fromJson(const QJsonObject &object) {
  AgentSnapshot snapshot;
  if (object.contains("agent_id"))
    snapshot.agentId = parseUuid(object.value("agent_id").toString());
  snapshot.history = RestoredInput::fromJson(array(object, "history"));
  snapshot.resumePending = boolean(object, "resume_pending");
  if (object.contains("run_settings")) {
    const auto settings = object.value("run_settings").toObject();
    bool ok = false;
    auto rounds = settings.value("tool_rounds").toString().toULongLong(&ok);
    if (!snapshot.resumePending || !ok ||
        !settings.value("working_directory").isString() ||
        !settings.value("project_id").isString())
      invalid("Invalid run settings");
    snapshot.runSettings = RunSettings{
        settings.value("working_directory").toString().toStdString(),
        settings.value("project_id").toString().toStdString(),
        boolean(settings, "inject_memory"), boolean(settings, "record_runs"),
        rounds};
    if (settings.contains("max_tool_rounds")) {
      snapshot.runSettings->maxToolRounds =
          settings.value("max_tool_rounds").toString().toULongLong(&ok);
      if (!ok)
        invalid("Invalid tool round limit");
    }
    if (rounds > snapshot.runSettings->maxToolRounds)
      invalid("Inconsistent tool round count");
  }
  if (object.contains("run_history_start")) {
    bool ok = false;
    const auto offset =
        object.value("run_history_start").toString().toULongLong(&ok);
    if (!ok || !snapshot.resumePending ||
        offset >= snapshot.history.messages.size())
      invalid("Invalid snapshot run history start");
    snapshot.runHistoryStart = static_cast<std::size_t>(offset);
  }
  if (object.contains("model")) {
    const auto model = object.value("model");
    if (!model.isObject())
      invalid("Invalid snapshot model");
    snapshot.model = SavedModel{identifier(model.toObject(), "provider_id"),
                                identifier(model.toObject(), "model_id")};
  }
  std::unordered_set<std::string> names{"yield", "wait"};
  for (const auto &value : array(object, "tools")) {
    if (!value.isObject())
      invalid("Invalid snapshot tool");
    const auto item = value.toObject();
    auto name = identifier(item, "name");
    if (!names.insert(name).second)
      invalid("Duplicate or reserved snapshot tool name");
    bool asynchronous;
    if (item.contains("async")) {
      asynchronous = boolean(item, "async");
    } else {
      // Version 1 snapshots written before async<Tool> used execution_mode.
      const auto mode = identifier(item, "execution_mode");
      if (mode != "foreground" && mode != "background")
        invalid("Invalid snapshot tool execution mode");
      asynchronous = mode == "background";
    }
    snapshot.tools.push_back({std::move(name), asynchronous});
  }
  std::unordered_set<std::string> taskIds;
  for (const auto &value : array(object, "ready_tasks")) {
    if (!value.isObject())
      invalid("Invalid snapshot task");
    const auto item = value.toObject();
    auto id = identifier(item, "task_id");
    if (!taskIds.insert(id).second || !item.value("result").isObject())
      invalid("Duplicate or invalid snapshot task");
    auto result = RestoredToolResult::fromJson(item.value("result").toObject());
    const bool interrupted = boolean(item, "interrupted");
    if (result.callId.empty() || !result.name || result.name->empty() ||
        (interrupted && !result.isError))
      invalid("Invalid snapshot task result");
    snapshot.readyTasks.push_back(
        {std::move(id),
         {roundNumber(item, "run_id"), roundNumber(item, "round_id")},
         std::move(result),
         interrupted});
  }
  if (snapshot.resumePending &&
      (!snapshot.model || snapshot.history.messages.empty()))
    invalid("Cannot resume a snapshot without a model and history");
  return snapshot;
}

std::vector<QUuid> AgentSnapshot::resourceIds() const {
  auto ids = history.resourceIds();
  for (const auto &task : readyTasks) {
    const auto resultIds = task.result.resourceIds();
    ids.insert(ids.end(), resultIds.begin(), resultIds.end());
  }
  return ids;
}

} // namespace lyra::desktop

#include "sessionStore.hpp"
#include "agent/types/persistentId.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <algorithm>
#include <map>
#include <stdexcept>

namespace lyra {
namespace {

[[noreturn]] void fail(const QString &message) {
  throw std::runtime_error(message.toStdString());
}

void lockSnapshot(QLockFile &lock) {
  lock.setStaleLockTime(0);
  if (!lock.tryLock(30000))
    fail(QStringLiteral("Unable to lock session snapshot"));
}

struct SessionSnapshot {
  QUuid sessionId;
  desktop::AgentSnapshot mainAgent;
  SessionContext context{};
};

SessionSnapshot readSnapshot(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    fail(QStringLiteral("Unable to open session snapshot: ") +
         file.errorString());
  QJsonParseError error;
  const auto bytes = file.readAll();
  const auto document = QJsonDocument::fromJson(bytes, &error);
  if (file.error() != QFileDevice::NoError ||
      error.error != QJsonParseError::NoError || !document.isObject())
    fail(QStringLiteral("Invalid session snapshot: ") + path);
  const auto object = document.object();
  const auto version = object.value("version").toInt(-1);
  if ((version != 1 && version != 2) || !object.value("main_agent").isObject())
    fail(QStringLiteral("Unsupported session snapshot format: ") + path);
  const auto agent = object.value("main_agent").toObject();
  const auto history = agent.value("history").toArray();
  if (version == 2) {
    if (!agent.contains("agent_id") ||
        std::ranges::any_of(history, [](const QJsonValue &message) {
          return !message.toObject().contains("message_id");
        }))
      fail(QStringLiteral("Missing ID in session snapshot: ") + path);
    for (auto field : {"working_directory", "project_id"})
      if (object.contains(field) && !object.value(field).isString())
        fail(QStringLiteral("Invalid session scope"));
    for (auto field : {"record_runs", "inject_memory"})
      if (object.contains(field) && !object.value(field).isBool())
        fail(QStringLiteral("Invalid session option"));
    return {
        desktop::parseUuid(object.value("session_id").toString()),
        desktop::AgentSnapshot::fromJson(agent),
        SessionContext{
            .workingDirectory =
                object.value("working_directory").toString().toStdString(),
            .projectId = object.value("project_id").toString().toStdString(),
            .injectMemory = object.value("inject_memory").toBool(true),
            .recordRuns = object.value("record_runs").toBool(true)}};
  }

  // Reopening the same legacy file before its first v2 save must yield the
  // same IDs without rewriting a snapshot merely to read it.
  const auto fileId = QUuid::createUuidV5(QUuid{}, path.toUtf8());
  const auto sessionId = QUuid::createUuidV5(fileId, bytes);
  auto snapshot = desktop::AgentSnapshot::fromJson(agent);
  snapshot.agentId = QUuid::createUuidV5(sessionId, QByteArray("main"));
  for (std::size_t i = 0; i < snapshot.history.messages.size(); ++i)
    snapshot.history.messages[i].messageId = QUuid::createUuidV5(
        snapshot.agentId, QByteArray::number(qulonglong(i)));
  return {sessionId, std::move(snapshot)};
}

struct ReferenceDelta {
  std::vector<QUuid> added;
  std::vector<QUuid> removed;
};

ReferenceDelta referenceDelta(const std::vector<QUuid> &previous,
                              const std::vector<QUuid> &current) {
  std::map<QUuid, std::ptrdiff_t> counts;
  for (const auto &id : previous)
    --counts[id];
  for (const auto &id : current)
    ++counts[id];
  ReferenceDelta delta;
  for (const auto &[id, count] : counts) {
    if (count > 0)
      delta.added.insert(delta.added.end(), static_cast<std::size_t>(count),
                         id);
    else if (count < 0)
      delta.removed.insert(delta.removed.end(),
                           static_cast<std::size_t>(-count), id);
  }
  return delta;
}

} // namespace

void SessionStoreImpl::save(const QString &path,
                            const session &currentSession) const {
  if (path.isEmpty())
    throw std::invalid_argument("Session snapshot path is empty");
  if (&currentSession.global() != &globalCtx)
    throw std::invalid_argument("Session belongs to a different GlobalContext");
  const auto absolute = QFileInfo(path).absoluteFilePath();
  auto snapshot = currentSession.mainAgent().snapshot();
  if (!QDir().mkpath(QFileInfo(absolute).absolutePath()))
    fail(QStringLiteral("Unable to create session snapshot directory"));
  QLockFile lock(absolute + QStringLiteral(".lock"));
  lockSnapshot(lock);

  std::vector<QUuid> previous;
  if (QFileInfo::exists(absolute))
    previous = readSnapshot(absolute).mainAgent.resourceIds();
  const auto delta = referenceDelta(previous, snapshot.resourceIds());
  desktop::ResourceReferences additions(globalCtx.resources, delta.added);

  const auto bytes =
      QJsonDocument(
          QJsonObject{
              {"version", 2},
              {"session_id", desktop::uuidString(currentSession.sessionId())},
              {"working_directory",
               QString::fromUtf8(currentSession.context().workingDirectory)},
              {"project_id",
               QString::fromUtf8(currentSession.context().projectId)},
              {"inject_memory", currentSession.context().injectMemory},
              {"record_runs", currentSession.context().recordRuns},
              {"main_agent", snapshot.toJson()}})
          .toJson(QJsonDocument::Indented);
  QSaveFile file(absolute);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit())
    fail(QStringLiteral("Unable to commit session snapshot: ") +
         file.errorString());
  additions.transferToFile();
  desktop::releaseResourceReferences(globalCtx.resources, delta.removed);
}

std::unique_ptr<session>
SessionStoreImpl::resume(const QString &path,
                         const std::vector<tool> &toolCatalog,
                         ModelResolver resolveModel) const {
  if (path.isEmpty())
    throw std::invalid_argument("Session snapshot path is empty");
  const auto absolute = QFileInfo(path).absoluteFilePath();
  QLockFile lock(absolute + QStringLiteral(".lock"));
  lockSnapshot(lock);
  auto [sessionId, snapshot, context] = readSnapshot(absolute);

  std::vector<tool> tools;
  for (const auto &saved : snapshot.tools) {
    const auto matches = [&](const tool &candidate) {
      return candidate.wrapped_object().tool == saved.name;
    };
    const auto found = std::ranges::find_if(toolCatalog, matches);
    if (found == toolCatalog.end())
      throw std::runtime_error("Unable to resolve session tool: " + saved.name);
    if (std::ranges::count_if(toolCatalog, matches) != 1)
      throw std::runtime_error("Ambiguous session tool: " + saved.name);
    auto &resolved = tools.emplace_back(*found).wrapped_object();
    const auto function = toolFunction(resolved.tool_function);
    if (saved.asynchronous)
      resolved.tool_function = AsyncTool{function};
    else
      resolved.tool_function = function;
  }

  std::optional<desktop::ModelSpec> model;
  if (snapshot.model) {
    if (!resolveModel)
      throw std::invalid_argument("Session model resolver is required");
    auto resolved = resolveModel(*snapshot.model);
    if (!resolved)
      throw std::runtime_error("Unable to resolve session model: " +
                               snapshot.model->modelId);
    model.emplace(std::move(*resolved));
  }

  auto restored = std::make_unique<session>(globalCtx, std::move(tools),
                                            sessionId, std::move(context));
  restored->retainRestoredResources(snapshot.resourceIds());
  restored->mainAgent().restore(std::move(snapshot), std::move(model));
  return restored;
}

void SessionStoreImpl::remove(const QString &path) const {
  if (path.isEmpty())
    throw std::invalid_argument("Session snapshot path is empty");
  const auto absolute = QFileInfo(path).absoluteFilePath();
  QLockFile lock(absolute + QStringLiteral(".lock"));
  lockSnapshot(lock);
  if (!QFileInfo::exists(absolute))
    return;
  auto ids = readSnapshot(absolute).mainAgent.resourceIds();
  if (!QFile::remove(absolute))
    fail(QStringLiteral("Unable to remove session snapshot: ") + absolute);
  desktop::releaseResourceReferences(globalCtx.resources, ids);
}

} // namespace lyra

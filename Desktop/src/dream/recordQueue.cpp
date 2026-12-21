#include "recordQueue.hpp"
#include "agent/types/persistentId.hpp"
#include "memory/journal.hpp"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace lyra::desktop {
namespace {

void validateRecord(const ToRecord &record) {
  if (record.sessionId.isNull() || record.agentId.isNull())
    throw std::invalid_argument(
        "Conversation record requires session and agent IDs");
  if (record.input.messages.empty())
    throw std::invalid_argument("Empty conversation record");
  record.input.validateMessageIds();
}

QByteArray encode(const ToRecord &record) {
  QJsonObject object{
      {"sequence", QString::number(qulonglong(record.sequence))},
      {"session_id", uuidString(record.sessionId)},
      {"agent_id", uuidString(record.agentId)},
      {"input", record.input.toJson()},
      {"workspace", QString::fromStdString(record.workingDirectory)},
  };
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

ToRecord decode(const QByteArray &line) {
  QJsonParseError error;
  const auto document = QJsonDocument::fromJson(line, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    throw std::runtime_error("Invalid record journal entry");
  const auto object = document.object();
  bool ok = false;
  const auto sequence = object.value("sequence").toString().toULongLong(&ok);
  if (!ok || sequence == 0 || !object.value("input").isArray())
    throw std::runtime_error("Invalid record journal entry");
  ToRecord record{sequence, parseUuid(object.value("session_id").toString()),
                  parseUuid(object.value("agent_id").toString()),
                  RestoredInput::fromJson(object.value("input").toArray()),
                  object.value("workspace").toString().toStdString()};
  validateRecord(record);
  return record;
}

} // namespace

QJsonObject dreamMessage(const RestoredMessage &message) {
  RestoredMessage visible{message.role, {}, message.messageId};
  for (const auto &item : message.items) {
    if (std::holds_alternative<std::string>(item.data) ||
        std::holds_alternative<RefusalContent>(item.data)) {
      visible.items.push_back(item);
    } else if (auto *call = std::get_if<ToolCall>(&item.data)) {
      visible.items.push_back({ToolCall{call->id, call->name, "{}"}});
    } else if (auto *result = std::get_if<RestoredToolResult>(&item.data)) {
      std::string text;
      constexpr std::size_t budget = 4096;
      for (const auto &part : result->content) {
        auto *value = std::get_if<std::string>(&part.data);
        if (!value)
          continue;
        auto n = std::min(value->size(), budget - text.size());
        if (n < value->size()) {
          while (n && (static_cast<unsigned char>((*value)[n]) & 0xc0) == 0x80)
            --n;
          text.append(*value, 0, n);
          text += "…";
          break;
        }
        text += *value;
      }
      visible.items.push_back({RestoredToolResult{
          result->callId, {{std::move(text)}}, result->isError, result->name}});
    }
  }
  return visible.toJson();
}

RecordQueueImpl::RecordQueueImpl(Init init) : sequence(init.consumed) {
  const auto &[directory, consumed] = init;
  if (directory.isEmpty())
    return;
  if (!QDir().mkpath(directory))
    throw std::runtime_error("Unable to create record journal directory");
  journalPath = QDir(directory).filePath("records.jsonl");
  reloadAfter(consumed);
}

void RecordQueueImpl::reloadAfter(std::uint64_t consumed) {
  std::lock_guard lock(mutex);
  if (journalPath.isEmpty())
    throw std::logic_error("Cannot replay an in-memory record queue");
  auto recovered = journal::recover<ToRecord>(
      journalPath, consumed, decode,
      [](const ToRecord &item) { return item.sequence; });
  sequence = recovered.empty() ? consumed : recovered.back().sequence;
  active.clear();
  pending = std::move(recovered);
}

void RecordQueueImpl::push(ToRecord record) {
  validateRecord(record);
  bool wake;
  {
    std::lock_guard lock(mutex);
    if (sequence == std::numeric_limits<std::uint64_t>::max())
      throw std::overflow_error("Record journal sequence exhausted");
    record.sequence = sequence + 1;
    wake = pending.empty();
    pending.push_back(std::move(record));
    try {
      if (!journalPath.isEmpty())
        journal::append(journalPath, encode(pending.back()));
    } catch (...) {
      pending.pop_back();
      throw;
    }
    ++sequence;
  }
  if (wake)
    emit notifier.available();
}

const RecordBatch &RecordQueueImpl::acquire() {
  std::lock_guard lock(mutex);
  if (active.empty())
    active.swap(pending);
  return active;
}

bool RecordQueueImpl::commit(std::uint64_t through) {
  if (active.empty() || active.back().sequence != through)
    return false;
  // Only the consumer accesses active. Release its contents outside the
  // producer lock and keep capacity for the next swap.
  active.clear();
  return true;
}

} // namespace lyra::desktop

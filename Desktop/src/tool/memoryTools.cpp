#include "tool/memoryTools.hpp"
#include "agent/types/persistentId.hpp"
#include "tool/dreamTools.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QString>
#include <QUuid>
#include <string>
#include <vector>

namespace tools {
namespace {

using lyra::desktop::formatPageId;
using lyra::desktop::MemoryEntry;
using lyra::desktop::MemoryEvidence;
using lyra::desktop::MemoryKind;
using lyra::desktop::MemoryNote;
using lyra::desktop::MemoryQuery;
using lyra::desktop::MemoryScope;
using lyra::desktop::pageKeyFromId;
using lyra::desktop::ToolResult;

QString utf8(std::string_view value) {
  return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

ToolResult errorResult(std::string message) {
  return {.content = {{std::move(message)}}, .isError = true};
}

ToolResult jsonResult(const QJsonObject &object) {
  return {.content = {{QJsonDocument(object)
                           .toJson(QJsonDocument::Compact)
                           .toStdString()}},
          .isError = false};
}

std::optional<QJsonObject> parseArguments(const std::string &arguments,
                                          std::string &errorOut) {
  if (arguments.empty())
    return QJsonObject{};
  QJsonParseError error;
  const auto doc =
      QJsonDocument::fromJson(QByteArray::fromStdString(arguments), &error);
  if (error.error != QJsonParseError::NoError || !doc.isObject()) {
    errorOut = "Arguments must be a valid JSON object";
    return std::nullopt;
  }
  return doc.object();
}

bool parseTags(const QJsonObject &object, std::vector<std::string> &tagsOut,
               std::string &errorOut) {
  if (!object.contains("tags"))
    return true;
  const auto value = object.value("tags");
  if (!value.isArray()) {
    errorOut = "Field 'tags' must be an array of strings";
    return false;
  }
  for (const auto &item : value.toArray()) {
    if (!item.isString()) {
      errorOut = "Field 'tags' must contain strings only";
      return false;
    }
    tagsOut.push_back(item.toString().toStdString());
  }
  return true;
}

QJsonArray tagsToJson(const std::vector<std::string> &tags) {
  QJsonArray array;
  for (const auto &tag : tags)
    array.append(utf8(tag));
  return array;
}

QJsonObject evidenceToJson(const MemoryEvidence &evidence) {
  return {{"session_id", lyra::desktop::uuidString(evidence.sessionId)},
          {"agent_id", lyra::desktop::uuidString(evidence.agentId)},
          {"message_id", lyra::desktop::uuidString(evidence.messageId)}};
}

QString previewText(const std::string &content) {
  auto text = utf8(content).trimmed();
  constexpr qsizetype maxPreview = 160;
  if (text.size() > maxPreview)
    text = text.left(maxPreview) + QStringLiteral("...");
  return text;
}

QJsonObject entryToJson(const MemoryEntry &entry) {
  QJsonArray related;
  for (const auto &id : entry.related)
    related.append(utf8(formatPageId(id)));
  QJsonArray evidence;
  for (const auto &ev : entry.evidence)
    evidence.append(evidenceToJson(ev));
  return {{"id", utf8(formatPageId(entry.id))},
          {"kind", utf8(lyra::desktop::memoryKindName(entry.kind))},
          {"scope", utf8(lyra::desktop::memoryScopeName(entry.scope))},
          {"scope_id", utf8(entry.scopeId)},
          {"title", utf8(entry.title)},
          {"content", utf8(entry.content)},
          {"tags", tagsToJson(entry.tags)},
          {"related", related},
          {"evidence", evidence},
          {"created_at", static_cast<qint64>(entry.createdAt)},
          {"updated_at", static_cast<qint64>(entry.updatedAt)},
          {"importance", entry.importance},
          {"confidence", entry.confidence},
          {"pinned", entry.pinned}};
}

QJsonObject noteToJson(const MemoryNote &note) {
  return {{"note_id", utf8(lyra::desktop::formatNoteId(note.seq))},
          {"seq", QString::number(note.seq)},
          {"kind", utf8(lyra::desktop::memoryKindName(note.kind))},
          {"scope", utf8(lyra::desktop::memoryScopeName(note.scope))},
          {"scope_id", utf8(note.scopeId)},
          {"title", utf8(note.title)},
          {"content", utf8(note.content)},
          {"tags", tagsToJson(note.tags)},
          {"evidence", evidenceToJson(note.evidence)},
          {"created_at", static_cast<qint64>(note.createdAt)}};
}

} // namespace

namespace memory {

void memorySearch(lyra::desktop::ToolCall input,
                  lyra::ToolOutputCallback output, lyra::ToolContext &context) {
  try {
    std::string error;
    const auto args = parseArguments(input.arguments, error);
    if (!args) {
      output(errorResult(std::move(error)));
      return;
    }

    MemoryQuery query;
    if (args->contains("query")) {
      const auto value = args->value("query");
      if (!value.isString()) {
        output(errorResult("Field 'query' must be a string"));
        return;
      }
      query.text = value.toString().toStdString();
    }
    if (args->contains("kind")) {
      const auto value = args->value("kind");
      if (!value.isString()) {
        output(errorResult("Field 'kind' must be a string"));
        return;
      }
      const auto kind =
          lyra::desktop::parseMemoryKind(value.toString().toStdString());
      if (!kind) {
        output(errorResult("Unknown memory kind: " +
                           value.toString().toStdString()));
        return;
      }
      query.kind = *kind;
    }
    if (args->contains("scope")) {
      const auto value = args->value("scope");
      if (!value.isString()) {
        output(errorResult("Field 'scope' must be a string"));
        return;
      }
      const auto scope =
          lyra::desktop::parseMemoryScope(value.toString().toStdString());
      if (!scope) {
        output(errorResult("Unknown memory scope: " +
                           value.toString().toStdString()));
        return;
      }
      // Legacy filters are accepted during the global-only phase.
    }
    if (args->contains("scope_id")) {
      const auto value = args->value("scope_id");
      if (!value.isString()) {
        output(errorResult("Field 'scope_id' must be a string"));
        return;
      }
    }
    if (!parseTags(*args, query.tags, error)) {
      output(errorResult(std::move(error)));
      return;
    }
    if (args->contains("limit")) {
      const auto value = args->value("limit");
      if (!value.isDouble()) {
        output(
            errorResult("Field 'limit' must be an integer between 1 and 50"));
        return;
      }
      const auto raw = value.toDouble();
      const auto integer = static_cast<qint64>(raw);
      if (raw != static_cast<double>(integer) || integer < 1 || integer > 50) {
        output(
            errorResult("Field 'limit' must be an integer between 1 and 50"));
        return;
      }
      query.limit = static_cast<std::size_t>(integer);
    }
    if (args->contains("include_inbox")) {
      const auto value = args->value("include_inbox");
      if (!value.isBool()) {
        output(errorResult("Field 'include_inbox' must be a boolean"));
        return;
      }
      query.includeInbox = value.toBool();
    }

    auto *workspace = context.sessionContext().dreamWorkspace;
    if (!workspace)
      query.access = context.memoryAccess();
    const auto found =
        workspace ? workspace->search(query) : context.memory().search(query);

    QJsonArray entries;
    for (const auto &hit : found.entries) {
      entries.append(QJsonObject{
          {"id", utf8(formatPageId(hit.entry.id))},
          {"kind", utf8(lyra::desktop::memoryKindName(hit.entry.kind))},
          {"scope", utf8(lyra::desktop::memoryScopeName(hit.entry.scope))},
          {"scope_id", utf8(hit.entry.scopeId)},
          {"title", utf8(hit.entry.title)},
          {"tags", tagsToJson(hit.entry.tags)},
          {"pinned", hit.entry.pinned},
          {"updated_at", static_cast<qint64>(hit.entry.updatedAt)},
          {"preview", previewText(hit.entry.content)}});
    }

    QJsonArray notes;
    for (const auto &hit : found.notes) {
      notes.append(QJsonObject{
          {"note_id", utf8(lyra::desktop::formatNoteId(hit.note.seq))},
          {"seq", QString::number(hit.note.seq)},
          {"kind", utf8(lyra::desktop::memoryKindName(hit.note.kind))},
          {"scope", utf8(lyra::desktop::memoryScopeName(hit.note.scope))},
          {"scope_id", utf8(hit.note.scopeId)},
          {"title", utf8(hit.note.title)},
          {"tags", tagsToJson(hit.note.tags)},
          {"content", utf8(hit.note.content)}});
    }

    output(jsonResult({{"revision", QString::number(found.revision)},
                       {"entries", entries},
                       {"pending_notes", notes}}));
  } catch (const std::exception &ex) {
    output(errorResult(ex.what()));
  }
}

void memoryRead(lyra::desktop::ToolCall input, lyra::ToolOutputCallback output,
                lyra::ToolContext &context) {
  try {
    std::string error;
    const auto args = parseArguments(input.arguments, error);
    if (!args) {
      output(errorResult(std::move(error)));
      return;
    }
    const auto idValue = args->value("id");
    if (!idValue.isString() || idValue.toString().isEmpty()) {
      output(
          errorResult("Field 'id' is required and must be a non-empty string"));
      return;
    }
    const auto id = idValue.toString().toStdString();

    auto *workspace = context.sessionContext().dreamWorkspace;
    if (id == "@core") {
      const auto content = workspace
                               ? workspace->snapshot().coreMemory
                               : context.memory().activeSnapshot()->coreMemory;
      output(jsonResult({{"id", "@core"}, {"content", utf8(content)}}));
      return;
    }
    if (workspace) {
      if (const auto seq = lyra::desktop::parseNoteId(id)) {
        const auto &notes = workspace->input().pendingNotes;
        auto note = std::ranges::find(notes, *seq, &MemoryNote::seq);
        if (note == notes.end())
          throw std::invalid_argument("Unknown draft note");
        output(jsonResult(noteToJson(*note)));
      } else {
        const auto *entry = workspace->snapshot().findEntry(id);
        if (!entry)
          throw std::invalid_argument("Unknown draft page");
        output(jsonResult(entryToJson(*entry)));
      }
      return;
    }

    if (const auto seq = lyra::desktop::parseNoteId(id)) {
      const auto note = context.memory().readNote(*seq);
      if (!note || !context.memoryAccess().allows(note->scope, note->scopeId)) {
        output(errorResult("Memory note not found: " + id));
        return;
      }
      output(jsonResult(noteToJson(*note)));
      return;
    }

    const auto entry = context.memory().readEntry(id);
    if (!entry ||
        !context.memoryAccess().allows(entry->scope, entry->scopeId)) {
      output(errorResult("Memory entry not found: " + id));
      return;
    }
    output(jsonResult(entryToJson(*entry)));
  } catch (const std::exception &ex) {
    output(errorResult(ex.what()));
  }
}

} // namespace memory

namespace memoryNotes {
namespace {
template <class T, class Format>
void completeWrite(lyra::ToolContext &context, QFuture<T> write,
                   lyra::ToolOutputCallback output, Format format) {
  write.then(&context.agent.notifications(),
             [output = std::move(output),
              format = std::move(format)](QFuture<T> result) {
               ToolResult reply;
               try {
                 reply = format(result.result());
               } catch (const std::exception &error) {
                 reply = errorResult(error.what());
               } catch (...) {
                 reply = errorResult("Memory write failed");
               }
               output(std::move(reply));
             });
}
} // namespace

void memoryRemember(lyra::desktop::ToolCall input,
                    lyra::ToolOutputCallback output,
                    lyra::ToolContext &context) {
  try {
    std::string error;
    const auto args = parseArguments(input.arguments, error);
    if (!args) {
      output(errorResult(std::move(error)));
      return;
    }
    const auto titleValue = args->value("title");
    const auto contentValue = args->value("content");
    if (!titleValue.isString() || titleValue.toString().trimmed().isEmpty()) {
      output(errorResult(
          "Field 'title' is required and must be a non-empty string"));
      return;
    }
    if (!contentValue.isString() ||
        contentValue.toString().trimmed().isEmpty()) {
      output(errorResult(
          "Field 'content' is required and must be a non-empty string"));
      return;
    }

    MemoryNote note;
    note.title = titleValue.toString().trimmed().toStdString();
    note.content = contentValue.toString().toStdString();
    if (args->contains("kind")) {
      const auto value = args->value("kind");
      if (!value.isString()) {
        output(errorResult("Field 'kind' must be a string"));
        return;
      }
      const auto kind =
          lyra::desktop::parseMemoryKind(value.toString().toStdString());
      if (!kind) {
        output(errorResult("Unknown memory kind: " +
                           value.toString().toStdString()));
        return;
      }
      note.kind = *kind;
    }
    if (args->contains("scope")) {
      const auto value = args->value("scope");
      if (!value.isString()) {
        output(errorResult("Field 'scope' must be a string"));
        return;
      }
      const auto scope =
          lyra::desktop::parseMemoryScope(value.toString().toStdString());
      if (!scope) {
        output(errorResult("Unknown memory scope: " +
                           value.toString().toStdString()));
        return;
      }
      // Old clients can still supply scope fields. All writes are global.
    }
    if (args->contains("scope_id")) {
      const auto value = args->value("scope_id");
      if (!value.isString()) {
        output(errorResult("Field 'scope_id' must be a string"));
        return;
      }
    }
    if (!parseTags(*args, note.tags, error)) {
      output(errorResult(std::move(error)));
      return;
    }

    note.evidence = {context.sessionId(), context.agentId(),
                     context.messageId.isNull() ? QUuid::createUuid()
                                                : context.messageId};

    completeWrite(
        context, context.global().dream.submitNote(std::move(note)), output,
        [](const MemoryNote &saved) {
          return jsonResult(
              {{"status", "recorded"},
               {"note_id", utf8(lyra::desktop::formatNoteId(saved.seq))},
               {"seq", QString::number(saved.seq)}});
        });
  } catch (const std::exception &ex) {
    output(errorResult(ex.what()));
  }
}

void memoryForget(lyra::desktop::ToolCall input,
                  lyra::ToolOutputCallback output, lyra::ToolContext &context) {
  try {
    std::string error;
    const auto args = parseArguments(input.arguments, error);
    if (!args) {
      output(errorResult(std::move(error)));
      return;
    }
    const auto idValue = args->value("id");
    if (!idValue.isString() || idValue.toString().isEmpty()) {
      output(
          errorResult("Field 'id' is required and must be a non-empty string"));
      return;
    }
    const auto id = idValue.toString().toStdString();
    const auto seq = lyra::desktop::parseNoteId(id);
    const auto canonical = seq ? lyra::desktop::formatNoteId(*seq)
                               : formatPageId(pageKeyFromId(id));
    completeWrite(
        context,
        context.global().dream.submitForget(id, context.memoryAccess()), output,
        [canonical](bool matched) {
          return jsonResult({{"status", "forgotten"},
                             {"id", utf8(canonical)},
                             {"matched", matched}});
        });
  } catch (const std::exception &ex) {
    output(errorResult(ex.what()));
  }
}

} // namespace memoryNotes
} // namespace tools

namespace tools {
namespace {
using lyra::ToolContext;
using lyra::ToolOutputCallback;
using lyra::desktop::DreamWorkspace;
using lyra::desktop::ToolCall;

template <class Fn>
void withDraft(const ToolCall &input, ToolOutputCallback &output,
               ToolContext &context, Fn operation) {
  ToolResult result;
  try {
    auto *workspace = context.sessionContext().dreamWorkspace;
    if (!workspace)
      throw std::logic_error("No active Dream workspace");
    std::string error;
    auto args = parseArguments(input.arguments, error);
    if (!args)
      throw std::invalid_argument(error);
    result = jsonResult(operation(*workspace, *args));
  } catch (const std::exception &ex) {
    result = errorResult(ex.what());
  }
  output(std::move(result));
}

std::string textField(const QJsonObject &args, const QString &key) {
  const auto value = args.value(key);
  if (!value.isString())
    throw std::invalid_argument("Expected string field: " + key.toStdString());
  return value.toString().toStdString();
}

std::size_t indexField(const QJsonObject &args, const QString &key) {
  const auto value = args.value(key).toInt(-1);
  if (value < 0)
    throw std::invalid_argument("Expected nonnegative integer: " +
                                key.toStdString());
  return static_cast<std::size_t>(value);
}

template <typename Fn>
QJsonObject listPage(const QJsonObject &args, std::size_t size, Fn item) {
  const auto start = args.contains("offset") ? indexField(args, "offset") : 0;
  const auto limit = args.contains("limit") ? indexField(args, "limit") : 20;
  if (!limit || limit > 50)
    throw std::invalid_argument("Expected limit between 1 and 50");
  QJsonArray items;
  for (auto i = start; i < size && i - start < limit; ++i)
    items.append(item(i));
  return {{"total", static_cast<qint64>(size)}, {"items", items}};
}
} // namespace

namespace memoryEdit {
void memoryList(ToolCall input, ToolOutputCallback output,
                ToolContext &context) {
  withDraft(input, output, context,
            [](DreamWorkspace &work, const QJsonObject &args) {
              const auto &entries = work.snapshot().entries;
              return listPage(args, entries.size(), [&](auto i) {
                const auto &e = entries[i];
                return QJsonObject{
                    {"id", utf8(formatPageId(e.id))},
                    {"title", utf8(e.title)},
                    {"scope", utf8(lyra::desktop::memoryScopeName(e.scope))},
                    {"scope_id", utf8(e.scopeId)}};
              });
            });
}

void memoryCreate(ToolCall input, ToolOutputCallback output,
                  ToolContext &context) {
  withDraft(input, output, context,
            [](DreamWorkspace &work, const QJsonObject &args) {
              auto kind = MemoryKind::Experience;
              if (args.contains("kind")) {
                const auto parsed =
                    lyra::desktop::parseMemoryKind(textField(args, "kind"));
                if (!parsed)
                  throw std::invalid_argument("Invalid kind");
                kind = *parsed;
              }
              const auto id = work.create(textField(args, "title"),
                                          textField(args, "content"), kind,
                                          indexField(args, "source"));
              return QJsonObject{{"id", utf8(formatPageId(id))}};
            });
}

void memoryUpdate(ToolCall input, ToolOutputCallback output,
                  ToolContext &context) {
  withDraft(input, output, context,
            [](DreamWorkspace &work, const QJsonObject &args) {
              auto id = textField(args, "id");
              std::optional<std::string> title, content;
              std::optional<bool> pinned;
              std::optional<std::size_t> source;
              if (args.contains("title"))
                title = textField(args, "title");
              if (args.contains("content"))
                content = textField(args, "content");
              if (args.contains("source"))
                source = indexField(args, "source");
              if (args.contains("pinned")) {
                if (!args.value("pinned").isBool())
                  throw std::invalid_argument("Expected boolean pinned");
                pinned = args.value("pinned").toBool();
              }
              if (id != "@core")
                id = pageKeyFromId(id);
              work.update(id, std::move(title), std::move(content), pinned,
                          source);
              return QJsonObject{
                  {"updated", utf8(id == "@core" ? id : formatPageId(id))}};
            });
}

void memoryDelete(ToolCall input, ToolOutputCallback output,
                  ToolContext &context) {
  withDraft(input, output, context,
            [](DreamWorkspace &work, const QJsonObject &args) {
              auto id = textField(args, "id");
              std::string target;
              if (args.contains("merge_into")) {
                target = textField(args, "merge_into");
                if (target.empty())
                  throw std::invalid_argument("Empty merge target");
              }
              id = pageKeyFromId(id);
              if (!target.empty())
                target = pageKeyFromId(target);
              work.erase(id, std::move(target));
              return QJsonObject{{"removed", utf8(formatPageId(id))}};
            });
}
} // namespace memoryEdit

namespace record {
void inboxList(ToolCall input, ToolOutputCallback output,
               ToolContext &context) {
  withDraft(input, output, context,
            [](DreamWorkspace &work, const QJsonObject &args) {
              const auto &notes = work.input().pendingNotes;
              return listPage(args, notes.size(), [&](auto i) {
                auto note = noteToJson(notes[i]);
                note["page_id"] = utf8(formatPageId(work.notePages()[i]));
                return note;
              });
            });
}

void recordList(ToolCall input, ToolOutputCallback output,
                ToolContext &context) {
  withDraft(
      input, output, context,
      [](DreamWorkspace &work, const QJsonObject &args) {
        const auto &batch = work.records();
        return listPage(args, batch.size(), [&](auto i) {
          const auto &record = batch[i];
          return QJsonObject{
              {"index", static_cast<qint64>(i)},
              {"sequence", QString::number(record.sequence)},
              {"workspace", utf8(record.workingDirectory)},
              {"messages", static_cast<qint64>(record.input.messages.size())}};
        });
      });
}

void recordRead(ToolCall input, ToolOutputCallback output,
                ToolContext &context) {
  withDraft(input, output, context,
            [](DreamWorkspace &work, const QJsonObject &args) {
              const auto &messages =
                  work.records().at(indexField(args, "index")).input.messages;
              return listPage(args, messages.size(), [&](auto i) {
                return dreamMessage(messages[i]);
              });
            });
}
} // namespace record
} // namespace tools

#include "memoryStore.hpp"
#include "agent/types/persistentId.hpp"
#include "journal.hpp"
#include "wiki.hpp"
#include <limits>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace lyra::desktop {
namespace {

constexpr int kFormatVersion = 1;
constexpr std::size_t kMaxRetainedRevisions = 8;

[[noreturn]] void fail(const QString &message) {
  throw std::runtime_error(message.toStdString());
}

class MemoryLock {
public:
  explicit MemoryLock(const QDir &directory)
      : lock(directory.filePath(QStringLiteral(".memory.lock"))) {
    lock.setStaleLockTime(0);
    if (!lock.tryLock(30000))
      fail(QStringLiteral("Unable to lock memory store: ") +
           directory.absolutePath());
  }

private:
  QLockFile lock;
};

QString utf8(std::string_view value) {
  return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

QString revisionDirName(std::uint64_t revision) {
  return QStringLiteral("rev-%1").arg(revision, 6, 10, QLatin1Char('0'));
}

QString revisionRelativePath(std::uint64_t revision) {
  return QStringLiteral("versions/") + revisionDirName(revision);
}

std::optional<std::uint64_t> parseRevisionDirName(const QString &name) {
  const QString prefix = QStringLiteral("rev-");
  if (!name.startsWith(prefix))
    return std::nullopt;
  const auto digits = name.mid(prefix.size());
  if (digits.isEmpty())
    return std::nullopt;
  bool ok = false;
  const auto rev = digits.toULongLong(&ok);
  if (!ok)
    return std::nullopt;
  return static_cast<std::uint64_t>(rev);
}

void writeFileAtomic(const QString &path, const QByteArray &bytes) {
  const auto parent = QFileInfo(path).absolutePath();
  if (!QDir().mkpath(parent))
    fail(QStringLiteral("Unable to create memory directory: ") + parent);
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit())
    fail(QStringLiteral("Unable to write memory file ") + path +
         QStringLiteral(": ") + file.errorString());
}

QByteArray readAllBytes(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    fail(QStringLiteral("Unable to read memory file ") + path +
         QStringLiteral(": ") + file.errorString());
  const auto bytes = file.readAll();
  if (file.error() != QFileDevice::NoError)
    fail(QStringLiteral("Error reading memory file ") + path +
         QStringLiteral(": ") + file.errorString());
  return bytes;
}

QJsonObject readJsonObject(const QString &path) {
  QJsonParseError error;
  const auto doc = QJsonDocument::fromJson(readAllBytes(path), &error);
  if (error.error != QJsonParseError::NoError || !doc.isObject())
    fail(QStringLiteral("Invalid JSON object in memory file: ") + path);
  return doc.object();
}

QJsonArray readJsonArray(const QString &path) {
  QJsonParseError error;
  const auto doc = QJsonDocument::fromJson(readAllBytes(path), &error);
  if (error.error != QJsonParseError::NoError || !doc.isArray())
    fail(QStringLiteral("Invalid JSON array in memory file: ") + path);
  return doc.array();
}

QJsonArray stringVectorToJson(const std::vector<std::string> &values) {
  QJsonArray array;
  for (const auto &value : values)
    array.append(utf8(value));
  return array;
}

std::vector<std::string> jsonToStringVector(const QJsonValue &value) {
  if (!value.isArray())
    return {};
  std::vector<std::string> result;
  for (const auto &item : value.toArray()) {
    if (!item.isString())
      throw std::invalid_argument("Expected string element in memory array");
    result.push_back(item.toString().toStdString());
  }
  return result;
}

void validateEvidence(const MemoryEvidence &evidence) {
  if (evidence.sessionId.isNull() || evidence.agentId.isNull() ||
      evidence.messageId.isNull())
    throw std::invalid_argument("Memory evidence UUIDs cannot be null");
}

QJsonObject evidenceToJson(const MemoryEvidence &evidence) {
  validateEvidence(evidence);
  return {{"session_id", uuidString(evidence.sessionId)},
          {"agent_id", uuidString(evidence.agentId)},
          {"message_id", uuidString(evidence.messageId)}};
}

MemoryEvidence evidenceFromJson(const QJsonObject &object) {
  return {parseUuid(object.value("session_id").toString()),
          parseUuid(object.value("agent_id").toString()),
          parseUuid(object.value("message_id").toString())};
}

void validateScore(double value, const char *field) {
  if (!std::isfinite(value) || value < 0.0 || value > 1.0)
    throw std::invalid_argument(std::string("Memory ") + field +
                                " must be in [0.0, 1.0]");
}

QJsonObject entryMetadataToJson(const MemoryEntry &entry) {
  QJsonArray sources;
  for (auto seq : entry.sourceNotes)
    sources.append(QString::number(seq));
  QJsonArray evidence;
  for (const auto &item : entry.evidence)
    evidence.append(evidenceToJson(item));
  return {{"id", utf8(entry.id)},
          {"kind", utf8(memoryKindName(entry.kind))},
          {"scope", utf8(memoryScopeName(entry.scope))},
          {"scope_id", utf8(entry.scopeId)},
          {"title", utf8(entry.title)},
          {"file",
           QStringLiteral("pages/") + utf8(entry.id) + QStringLiteral(".md")},
          {"tags", stringVectorToJson(entry.tags)},
          {"related", stringVectorToJson(entry.related)},
          {"evidence", evidence},
          {"source_notes", sources},
          {"merged_ids", stringVectorToJson(entry.mergedIds)},
          {"created_at", static_cast<qint64>(entry.createdAt)},
          {"updated_at", static_cast<qint64>(entry.updatedAt)},
          {"importance", entry.importance},
          {"confidence", entry.confidence},
          {"pinned", entry.pinned}};
}

void validateMergedIds(const MemoryEntry &entry) {
  std::unordered_set<std::string_view> seen;
  for (const auto &id : entry.mergedIds)
    if (!isValidMemoryId(id) || id == entry.id || !seen.insert(id).second)
      throw std::invalid_argument("Invalid merged page ID");
}

MemoryEntry entryFromJson(const QJsonObject &object, const QString &revDir) {
  MemoryEntry entry;
  entry.id = object.value("id").toString().toStdString();
  if (!isValidMemoryId(entry.id))
    throw std::invalid_argument("Invalid memory entry ID in manifest: " +
                                entry.id);
  const auto kindStr = object.value("kind").toString().toStdString();
  const auto kind = parseMemoryKind(kindStr);
  if (!kind)
    throw std::invalid_argument("Unknown memory kind: " + kindStr);
  entry.kind = *kind;

  const auto scopeStr = object.value("scope").toString().toStdString();
  const auto scope = parseMemoryScope(scopeStr);
  if (!scope)
    throw std::invalid_argument("Unknown memory scope: " + scopeStr);
  // Legacy scope metadata is accepted. All loaded entries default to global.
  entry.title = object.value("title").toString().toStdString();
  entry.tags = jsonToStringVector(object.value("tags"));
  entry.related = jsonToStringVector(object.value("related"));
  if (object.contains("merged_ids") && !object.value("merged_ids").isArray())
    throw std::invalid_argument("Invalid merged page IDs");
  entry.mergedIds = jsonToStringVector(object.value("merged_ids"));
  validateMergedIds(entry);
  if (object.value("evidence").isArray()) {
    for (const auto &ev : object.value("evidence").toArray()) {
      if (!ev.isObject())
        throw std::invalid_argument("Invalid memory evidence entry");
      entry.evidence.push_back(evidenceFromJson(ev.toObject()));
    }
  }
  if (object.contains("source_notes") &&
      !object.value("source_notes").isArray())
    throw std::invalid_argument("Invalid source notes");
  for (const auto &item : object.value("source_notes").toArray()) {
    bool ok = false;
    const auto seq = item.toString().toULongLong(&ok);
    if (!ok || !seq)
      throw std::invalid_argument("Invalid source note");
    entry.sourceNotes.push_back(seq);
  }
  entry.createdAt = object.value("created_at").toInteger(0);
  entry.updatedAt = object.value("updated_at").toInteger(0);
  entry.importance = object.value("importance").toDouble(0.5);
  entry.confidence = object.value("confidence").toDouble(0.5);
  validateScore(entry.importance, "importance");
  validateScore(entry.confidence, "confidence");
  entry.pinned = object.value("pinned").toBool(false);

  const auto expectedFile =
      QStringLiteral("pages/") + utf8(entry.id) + QStringLiteral(".md");
  const auto legacyFile = QStringLiteral("entries/") + utf8(entry.id) + ".md";
  const auto fileRel = object.value("file").toString(legacyFile);
  if (fileRel != expectedFile && fileRel != legacyFile)
    throw std::invalid_argument("Invalid entry file path in manifest: " +
                                fileRel.toStdString());
  const auto contentPath = QDir(revDir).filePath(fileRel);
  entry.content = QString::fromUtf8(readAllBytes(contentPath)).toStdString();
  return entry;
}

QJsonObject noteToJson(const MemoryNote &note) {
  return {{"seq", QString::number(note.seq)},
          {"kind", utf8(memoryKindName(note.kind))},
          {"scope", utf8(memoryScopeName(note.scope))},
          {"scope_id", utf8(note.scopeId)},
          {"title", utf8(note.title)},
          {"content", utf8(note.content)},
          {"tags", stringVectorToJson(note.tags)},
          {"evidence", evidenceToJson(note.evidence)},
          {"created_at", static_cast<qint64>(note.createdAt)}};
}

MemoryNote noteFromJson(const QJsonObject &object) {
  MemoryNote note;
  bool ok = false;
  const auto seqValue = object.value("seq");
  if (seqValue.isString()) {
    note.seq = seqValue.toString().toULongLong(&ok);
  } else if (seqValue.isDouble()) {
    const auto num = seqValue.toInteger(-1);
    ok = num > 0;
    note.seq = ok ? static_cast<std::uint64_t>(num) : 0;
  }
  if (!ok || note.seq == 0)
    throw std::invalid_argument("Invalid memory note sequence number");

  const auto kindStr = object.value("kind").toString().toStdString();
  const auto kind = parseMemoryKind(kindStr);
  if (!kind)
    throw std::invalid_argument("Unknown memory note kind: " + kindStr);
  note.kind = *kind;

  const auto scopeStr = object.value("scope").toString().toStdString();
  const auto scope = parseMemoryScope(scopeStr);
  if (!scope)
    throw std::invalid_argument("Unknown memory note scope: " + scopeStr);

  note.title = object.value("title").toString().toStdString();
  note.content = object.value("content").toString().toStdString();
  if (note.title.empty() || note.content.empty())
    throw std::invalid_argument("Memory note title and content are required");
  note.tags = jsonToStringVector(object.value("tags"));
  if (!object.value("evidence").isObject())
    throw std::invalid_argument("Memory note evidence is required");
  note.evidence = evidenceFromJson(object.value("evidence").toObject());
  note.createdAt = object.value("created_at").toInteger(0);
  return note;
}

// Called under MemoryLock. Move the original journal once, preserving all
// consumed records for rollback. Never guess between two different journals.
QString inboxPath(const QDir &root) {
  const auto path = root.filePath("notes/inbox.jsonl");
  const auto legacy = root.filePath("inbox.jsonl");
  if (!root.mkpath("notes"))
    fail("Unable to create notes directory");
  if (QFileInfo::exists(legacy) && !QFile::rename(legacy, path))
    fail("Unable to migrate legacy memory inbox to " + path);
  return path;
}

std::vector<MemoryNote> recoverNotes(const QDir &root,
                                     std::uint64_t watermark) {
  const auto path = inboxPath(root);
  if (!QFileInfo::exists(path))
    return {};
  return journal::recover<MemoryNote>(
      path, watermark,
      [](const QByteArray &line) {
        const auto doc = QJsonDocument::fromJson(line);
        if (!doc.isObject())
          throw std::runtime_error("Corrupt JSON line in memory inbox");
        return noteFromJson(doc.object());
      },
      [](const MemoryNote &note) { return note.seq; });
}

std::vector<QString> tokenizeCaseFolded(std::string_view text) {
  const auto folded = utf8(text).toCaseFolded();
  std::vector<QString> tokens;
  QString current;
  for (const QChar ch : folded) {
    if (ch.isSpace()) {
      if (!current.isEmpty()) {
        tokens.push_back(std::move(current));
        current.clear();
      }
    } else {
      current.append(ch);
    }
  }
  if (!current.isEmpty())
    tokens.push_back(std::move(current));
  return tokens;
}

bool tagsMatch(const std::vector<std::string> &itemTags,
               const std::vector<std::string> &requiredTags) {
  for (const auto &required : requiredTags) {
    const auto reqFolded = utf8(required).toCaseFolded();
    const bool found =
        std::ranges::any_of(itemTags, [&](const std::string &tag) {
          return utf8(tag).toCaseFolded() == reqFolded;
        });
    if (!found)
      return false;
  }
  return true;
}

bool matchesFilters(MemoryKind itemKind, MemoryScope itemScope,
                    const std::string &itemScopeId,
                    const std::vector<std::string> &itemTags,
                    const MemoryQuery &query) {
  if (query.kind && itemKind != *query.kind)
    return false;
  if (query.scope && itemScope != *query.scope)
    return false;
  if (query.access && !query.access->allows(itemScope, itemScopeId))
    return false;
  if (query.scopeId && itemScopeId != *query.scopeId)
    return false;
  if (!query.tags.empty() && !tagsMatch(itemTags, query.tags))
    return false;
  return true;
}

struct SearchText {
  QString idFolded, titleFolded, contentFolded;
  std::vector<QString> tagsFolded;
  SearchText(std::string_view id, const auto &item)
      : idFolded(utf8(id).toCaseFolded()),
        titleFolded(utf8(item.title).toCaseFolded()),
        contentFolded(utf8(item.content).toCaseFolded()) {
    for (const auto &tag : item.tags)
      tagsFolded.push_back(utf8(tag).toCaseFolded());
  }
};

double scoreTextMatch(const std::vector<QString> &tokens,
                      const SearchText &text, double bonus) {
  const auto &[idFolded, titleFolded, contentFolded, tagsFolded] = text;
  double score = 0.0;
  std::size_t matched = 0;
  for (const auto &token : tokens) {
    double tokenScore = 0.0;
    if (idFolded.contains(token))
      tokenScore += 4.0;
    if (titleFolded.contains(token))
      tokenScore += 3.0;
    if (std::ranges::any_of(tagsFolded, [&](const QString &tag) {
          return tag.contains(token);
        }))
      tokenScore += 2.0;
    if (contentFolded.contains(token))
      tokenScore += 1.0;
    if (tokenScore > 0.0) {
      ++matched;
      score += tokenScore;
    }
  }
  if (matched == 0)
    return 0.0;
  if (matched == tokens.size())
    score += 2.0 * static_cast<double>(tokens.size());
  return score + bonus;
}

void writeCurrentJson(const QDir &root, std::uint64_t revision,
                      std::uint64_t watermark, std::uint64_t recordWatermark) {
  QJsonObject obj{{"version", kFormatVersion},
                  {"revision", QString::number(revision)},
                  {"watermark", QString::number(watermark)},
                  {"record_watermark", QString::number(recordWatermark)}};
  if (revision > 0)
    obj["snapshot"] = revisionRelativePath(revision);
  writeFileAtomic(root.filePath(QStringLiteral("current.json")),
                  QJsonDocument(obj).toJson(QJsonDocument::Indented));
}

void writeSnapshotDirectory(const QString &revDirPath,
                            const MemorySnapshot &snapshot,
                            const QDir &previousDir,
                            const MemorySnapshot &previous, bool filtered) {
  std::unordered_map<std::string_view, std::string_view> contents;
  for (const auto &entry : previous.entries)
    contents.emplace(entry.id, entry.content);
  const auto entriesDirPath =
      QDir(revDirPath).filePath(QStringLiteral("pages"));
  if (!QDir().mkpath(entriesDirPath))
    fail(QStringLiteral("Unable to create memory snapshot directory: ") +
         entriesDirPath);

  writeFileAtomic(QDir(revDirPath).filePath(QStringLiteral("MEMORY.md")),
                  QByteArray::fromStdString(snapshot.coreMemory));

  QJsonArray manifest;
  for (const auto &entry : snapshot.entries) {
    const auto name = utf8(entry.id) + ".md";
    const auto dest = QDir(entriesDirPath).filePath(name);
    auto old = contents.find(entry.id);
    bool linked = false;
    if (previous.revision && old != contents.end() &&
        old->second == entry.content) {
      const auto source = previousDir.filePath("pages/" + name);
      // Forget can remove links from the in-memory copy of an older revision.
      if (!filtered ||
          (QFileInfo::exists(source) &&
           readAllBytes(source) == QByteArray::fromStdString(entry.content))) {
        std::error_code error;
        std::filesystem::create_hard_link(
            QFileInfo(source).filesystemFilePath(),
            QFileInfo(dest).filesystemFilePath(), error);
        linked = !error;
      }
    }
    if (!linked)
      writeFileAtomic(dest, QByteArray::fromStdString(entry.content));
    manifest.append(entryMetadataToJson(entry));
  }
  writeFileAtomic(QDir(revDirPath).filePath(QStringLiteral("manifest.json")),
                  QJsonDocument(manifest).toJson(QJsonDocument::Indented));
  const QJsonObject metadata{
      {"watermark", QString::number(snapshot.watermark)},
      {"record_watermark", QString::number(snapshot.recordWatermark)}};
  writeFileAtomic(QDir(revDirPath).filePath(QStringLiteral("snapshot.json")),
                  QJsonDocument(metadata).toJson(QJsonDocument::Indented));
}

std::uint64_t parseUintField(const QJsonObject &object, const QString &key) {
  const auto val = object.value(key);
  bool ok = false;
  std::uint64_t parsed = 0;
  if (val.isString()) {
    parsed = val.toString().toULongLong(&ok);
  } else if (val.isDouble()) {
    const auto num = val.toInteger(-1);
    ok = num >= 0;
    parsed = ok ? static_cast<std::uint64_t>(num) : 0;
  }
  if (!ok)
    fail(QStringLiteral("Invalid numeric field in memory metadata: ") + key);
  return parsed;
}

struct Progress {
  std::uint64_t notes;
  std::uint64_t records;
};

MemorySnapshot loadSnapshotDirectory(const QDir &root, std::uint64_t revision,
                                     std::optional<Progress> current,
                                     std::uint64_t legacyWatermark = 0) {
  MemorySnapshot snapshot;
  snapshot.revision = revision;
  if (revision == 0) {
    if (current && (current->notes || current->records))
      fail("Empty memory revision has nonzero progress");
    return snapshot;
  }

  const auto revDirPath = root.filePath(revisionRelativePath(revision));
  const QDir revDir(revDirPath);
  if (!revDir.exists())
    fail(QStringLiteral("Memory snapshot directory missing: ") + revDirPath);

  // Only pre-pages snapshots could omit per-revision metadata.
  const bool legacy = revDir.exists("entries") && !revDir.exists("pages");
  const auto metadataPath = revDir.filePath("snapshot.json");
  if (legacy && !QFileInfo::exists(metadataPath)) {
    snapshot.watermark = current ? current->notes : legacyWatermark;
    snapshot.recordWatermark = current ? current->records : 0;
  } else {
    const auto metadata = readJsonObject(metadataPath);
    snapshot.watermark = parseUintField(metadata, "watermark");
    if (!legacy || metadata.contains("record_watermark"))
      snapshot.recordWatermark = parseUintField(metadata, "record_watermark");
    if (current && (current->notes != snapshot.watermark ||
                    current->records != snapshot.recordWatermark))
      fail("Memory progress disagrees with " + metadataPath);
  }

  snapshot.coreMemory =
      QString::fromUtf8(readAllBytes(revDir.filePath("MEMORY.md")))
          .toStdString();

  const auto manifestPath = revDir.filePath("manifest.json");
  std::unordered_set<std::string> seen;
  for (const auto &item : readJsonArray(manifestPath)) {
    if (!item.isObject())
      fail(QStringLiteral("Invalid manifest item in ") + manifestPath);
    auto entry = entryFromJson(item.toObject(), revDirPath);
    for (auto seq : entry.sourceNotes)
      if (seq > snapshot.watermark)
        throw std::invalid_argument("Source note exceeds snapshot watermark");
    if (!seen.insert(entry.id).second)
      fail(QStringLiteral("Duplicate memory entry ID in manifest: ") +
           utf8(entry.id));
    snapshot.entries.push_back(std::move(entry));
  }
  return snapshot;
}

std::uint64_t scanHighestRevision(const QDir &root) {
  const QDir versionsDir(root.filePath(QStringLiteral("versions")));
  if (!versionsDir.exists())
    return 0;
  std::uint64_t highest = 0;
  for (const auto &name :
       versionsDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
    if (const auto rev = parseRevisionDirName(name))
      highest = std::max(highest, *rev);
  }
  return highest;
}

void pruneOldRevisions(const QDir &root, std::uint64_t activeRevision) {
  const QDir versionsDir(root.filePath(QStringLiteral("versions")));
  if (!versionsDir.exists())
    return;
  std::vector<std::uint64_t> revisions;
  for (const auto &name :
       versionsDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
    if (const auto rev = parseRevisionDirName(name))
      revisions.push_back(*rev);
  }
  if (revisions.size() <= kMaxRetainedRevisions)
    return;
  std::ranges::sort(revisions, std::greater<>{});
  std::size_t kept = 0;
  for (const auto rev : revisions) {
    if (rev == activeRevision || kept < kMaxRetainedRevisions) {
      ++kept;
      continue;
    }
    QDir(versionsDir.filePath(revisionDirName(rev))).removeRecursively();
  }
}

void writeMutedJson(const QDir &root,
                    const std::unordered_set<std::string> &mutedIds,
                    const std::unordered_set<std::uint64_t> &mutedNoteSeqs) {
  std::vector<std::string> ids(mutedIds.begin(), mutedIds.end());
  std::ranges::sort(ids);
  std::vector<std::uint64_t> seqs(mutedNoteSeqs.begin(), mutedNoteSeqs.end());
  std::ranges::sort(seqs);

  QJsonArray idArray;
  for (const auto &id : ids)
    idArray.append(utf8(id));
  QJsonArray seqArray;
  for (const auto seq : seqs)
    seqArray.append(QString::number(seq));

  const QJsonObject obj{{"entry_ids", idArray}, {"note_seqs", seqArray}};
  writeFileAtomic(root.filePath(QStringLiteral("muted.json")),
                  QJsonDocument(obj).toJson(QJsonDocument::Indented));
}

void filterMuted(MemorySnapshot &snapshot,
                 const std::unordered_set<std::string> &mutedIds) {
  if (mutedIds.empty())
    return;
  const bool indexed = wiki::stripIndex(snapshot);
  // A later revision may contain the forgotten page inside a merged page.
  auto hidden = mutedIds;
  for (const auto &entry : snapshot.entries)
    if (std::ranges::any_of(entry.mergedIds, [&](const auto &id) {
          return mutedIds.contains(id);
        }))
      hidden.insert(entry.id);
  std::erase_if(snapshot.entries, [&](const MemoryEntry &entry) {
    return hidden.contains(entry.id);
  });
  for (const auto &id : hidden)
    wiki::removeLinks(snapshot, id, {});
  if (indexed)
    wiki::appendIndex(snapshot);
}

} // namespace

struct MemoryStoreImpl::State {
  MemoryNotifications notifier;
  QString directory;
  mutable std::mutex mutex;
  std::shared_ptr<const MemorySnapshot> active =
      std::make_shared<const MemorySnapshot>();
  std::uint64_t highestRevision = 0;
  std::uint64_t lastNoteSeq = 0;
  std::vector<MemoryNote> inbox;
  std::vector<std::optional<SearchText>> searchIndex;
  std::unordered_set<std::string> mutedIds;
  std::unordered_set<std::uint64_t> mutedNoteSeqs;

  void loadLocked(std::optional<std::uint64_t> recovery = std::nullopt) {
    if (directory.isEmpty())
      return;
    const QDir root(directory);
    MemoryLock lock(root);

    auto revision = recovery.value_or(0);
    std::optional<Progress> currentProgress;
    const auto highest = scanHighestRevision(root);
    const auto currentPath = root.filePath(QStringLiteral("current.json"));
    if (!recovery && (highest || QFileInfo::exists(currentPath))) {
      const auto current = readJsonObject(currentPath);
      if (current.value("version").toInt(-1) != kFormatVersion)
        fail(QStringLiteral("Unsupported memory store format version"));
      revision = parseUintField(current, QStringLiteral("revision"));
      currentProgress =
          Progress{parseUintField(current, "watermark"),
                   current.contains("record_watermark")
                       ? parseUintField(current, "record_watermark")
                       : 0};
    }

    std::unordered_set<std::string> nextMutedIds;
    std::unordered_set<std::uint64_t> nextMutedSeqs;
    const auto mutedPath = root.filePath(QStringLiteral("muted.json"));
    if (QFileInfo::exists(mutedPath)) {
      const auto muted = readJsonObject(mutedPath);
      for (const auto &item : muted.value("entry_ids").toArray()) {
        if (item.isString() && isValidMemoryId(item.toString().toStdString()))
          nextMutedIds.insert(item.toString().toStdString());
      }
      for (const auto &item : muted.value("note_seqs").toArray()) {
        bool ok = false;
        std::uint64_t seq = 0;
        if (item.isString()) {
          seq = item.toString().toULongLong(&ok);
        } else if (item.isDouble()) {
          const auto num = item.toInteger(-1);
          ok = num > 0;
          seq = ok ? static_cast<std::uint64_t>(num) : 0;
        }
        if (ok && seq > 0)
          nextMutedSeqs.insert(seq);
      }
    }

    auto loaded = loadSnapshotDirectory(root, revision, currentProgress);
    auto nextInbox = recoverNotes(root, loaded.watermark);
    const auto maxSeq =
        nextInbox.empty() ? loaded.watermark : nextInbox.back().seq;
    filterMuted(loaded, nextMutedIds);
    // Older versions could mute a note before its sequence was allocated.
    // Repair the file as well, so the next append survives another reload.
    if (std::erase_if(nextMutedSeqs,
                      [maxSeq](auto seq) { return seq > maxSeq; }))
      writeMutedJson(root, nextMutedIds, nextMutedSeqs);

    auto restored = std::make_shared<const MemorySnapshot>(std::move(loaded));
    if (recovery)
      writeCurrentJson(root, revision, restored->watermark,
                       restored->recordWatermark);
    highestRevision = std::max(revision, highest);
    lastNoteSeq = maxSeq;
    mutedIds = std::move(nextMutedIds);
    mutedNoteSeqs = std::move(nextMutedSeqs);
    inbox = std::move(nextInbox);
    searchIndex.clear();
    active = std::move(restored);
  }

  std::vector<MemoryNote>
  pendingNotesLocked(std::uint64_t afterWatermark) const {
    std::vector<MemoryNote> result;
    for (const auto &note :
         std::ranges::subrange(std::ranges::upper_bound(inbox, afterWatermark,
                                                        {}, &MemoryNote::seq),
                               inbox.end())) {
      if (note.seq > afterWatermark && !mutedNoteSeqs.contains(note.seq))
        result.push_back(note);
    }
    return result;
  }
};

QString MemoryStoreImpl::defaultDirectory() {
  const auto root =
      QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  if (root.isEmpty())
    return {};
  return QDir(root).filePath(QStringLiteral("Memory"));
}

MemoryStoreImpl::MemoryStoreImpl() : state(std::make_unique<State>()) {}

MemoryStoreImpl::MemoryStoreImpl(QString directory)
    : MemoryStoreImpl(Open{std::move(directory), std::nullopt}) {}

MemoryStoreImpl::MemoryStoreImpl(Open options)
    : state(std::make_unique<State>()) {
  const auto &directory = options.directory;
  if (directory.isEmpty() || !QDir().mkpath(directory))
    fail(QStringLiteral("Unable to create memory directory: ") + directory);
  state->directory = QDir(directory).absolutePath();
  std::lock_guard lock(state->mutex);
  state->loadLocked(options.recoveryRevision);
}

MemoryStoreImpl::~MemoryStoreImpl() = default;

QString MemoryStoreImpl::storageDirectory() const {
  std::lock_guard lock(state->mutex);
  return state->directory;
}

std::shared_ptr<const MemorySnapshot> MemoryStoreImpl::activeSnapshot() const {
  std::lock_guard lock(state->mutex);
  return state->active;
}

MemorySnapshot MemoryStoreImpl::cloneSnapshot() const {
  std::lock_guard lock(state->mutex);
  return *state->active;
}

std::uint64_t MemoryStoreImpl::publishSnapshot(MemorySnapshot nextSnapshot) {
  return publish(std::move(nextSnapshot), nullptr, false);
}

std::uint64_t MemoryStoreImpl::publishIfCurrent(MemorySnapshot nextSnapshot) {
  return publish(std::move(nextSnapshot), nullptr, true);
}

std::uint64_t MemoryStoreImpl::publish(MemorySnapshot nextSnapshot,
                                       const PinnedMemoryContext *base,
                                       bool checkRevision) {
  std::unique_lock lock(state->mutex);
  const auto previous = state->active;
  if (checkRevision && nextSnapshot.revision != previous->revision)
    throw std::runtime_error("Memory snapshot revision is stale");
  // Muting a note appended after the pinned batch cannot affect this draft.
  const auto through = nextSnapshot.watermark;
  auto noteConflict = [&] {
    return base && std::ranges::any_of(state->mutedNoteSeqs, [&](auto seq) {
             return seq <= through && !base->mutedNoteSeqs.contains(seq);
           });
  };
  if (base && (base->snapshot != previous ||
               base->mutedIds != state->mutedIds || noteConflict()))
    throw std::runtime_error("Memory changed during Dreaming");
  const auto muted = state->mutedIds;
  const auto nextRevision = state->highestRevision + 1;
  const auto directory = state->directory;
  lock.unlock();
  std::unordered_set<std::string> seen;
  // TODO: Restore scope partitioning when project ownership is defined.
  for (auto &entry : nextSnapshot.entries) {
    entry.scope = MemoryScope::User;
    entry.scopeId.clear();
    if (!isValidMemoryId(entry.id))
      throw std::invalid_argument("Invalid memory entry ID: " + entry.id);
    if (!seen.insert(entry.id).second)
      throw std::invalid_argument("Duplicate memory entry ID: " + entry.id);
    validateMergedIds(entry);
    validateScore(entry.importance, "importance");
    validateScore(entry.confidence, "confidence");
    for (const auto &ev : entry.evidence)
      validateEvidence(ev);
    for (auto seq : entry.sourceNotes)
      if (!seq || seq > nextSnapshot.watermark)
        throw std::invalid_argument("Invalid source note in memory snapshot");
  }

  filterMuted(nextSnapshot, muted);
  nextSnapshot.revision = nextRevision;
  auto next = std::make_shared<const MemorySnapshot>(std::move(nextSnapshot));
  const QDir root(directory);
  std::optional<QTemporaryDir> staged;
  if (!directory.isEmpty()) {
    staged.emplace(root.filePath(".publish-XXXXXX"));
    if (!staged->isValid())
      fail(staged->errorString());
    writeSnapshotDirectory(
        staged->path(), *next,
        QDir(root.filePath(revisionRelativePath(previous->revision))),
        *previous, !muted.empty());
  }

  lock.lock();
  if (previous != state->active || noteConflict())
    throw std::runtime_error("Memory changed during snapshot publication");
  std::optional<MemoryLock> fileLock;
  std::optional<std::vector<MemoryNote>> recovered;
  if (staged) {
    fileLock.emplace(root);
    if (next->watermark < previous->watermark)
      recovered = recoverNotes(root, next->watermark);
    const auto destination = root.filePath(revisionRelativePath(nextRevision));
    if (!QDir().mkpath(root.filePath("versions")) ||
        !QDir().rename(staged->path(), destination))
      fail("Unable to install memory revision");
    staged->setAutoRemove(false);
    // Reserve the directory even if switching current.json fails.
    state->highestRevision = nextRevision;
    writeCurrentJson(root, nextRevision, next->watermark,
                     next->recordWatermark);
  }
  if (recovered)
    state->inbox = std::move(*recovered);
  else
    state->inbox.erase(state->inbox.begin(),
                       std::ranges::upper_bound(state->inbox, next->watermark,
                                                {}, &MemoryNote::seq));
  state->lastNoteSeq = std::max(state->lastNoteSeq, next->watermark);
  state->highestRevision = nextRevision;
  state->searchIndex.clear();
  state->active = std::move(next);
  lock.unlock();
  if (staged)
    pruneOldRevisions(root, nextRevision);
  return nextRevision;
}

std::uint64_t
MemoryStoreImpl::rollbackToRevision(std::uint64_t targetRevision) {
  std::unique_lock lock(state->mutex);
  if (state->directory.isEmpty())
    throw std::logic_error(
        "Cannot rollback an in-memory MemoryStore without persistent storage");

  const QDir root(state->directory);
  {
    MemoryLock fileLock(root);
    auto loaded = loadSnapshotDirectory(root, targetRevision, std::nullopt,
                                        state->active->watermark);
    filterMuted(loaded, state->mutedIds);
    auto pending = recoverNotes(root, loaded.watermark);
    auto restored = std::make_shared<const MemorySnapshot>(std::move(loaded));
    writeCurrentJson(root, targetRevision, restored->watermark,
                     restored->recordWatermark);
    state->inbox = std::move(pending);
    state->searchIndex.clear();
    state->active = std::move(restored);
  }
  lock.unlock();
  emit state->notifier.rolledBack();
  return targetRevision;
}

MemoryNotifications &MemoryStoreImpl::notifications() noexcept {
  return state->notifier;
}

std::uint64_t MemoryStoreImpl::publishDream(MemorySnapshot snapshot,
                                            const PinnedMemoryContext &base) {
  return publish(std::move(snapshot), &base, false);
}

MemoryNote MemoryStoreImpl::appendNote(MemoryNote note) {
  if (note.title.empty() || note.content.empty())
    throw std::invalid_argument("Memory note title and content are required");
  validateEvidence(note.evidence);
  note.scope = MemoryScope::User;
  note.scopeId.clear();

  std::unique_lock lock(state->mutex);
  if (state->lastNoteSeq == std::numeric_limits<std::uint64_t>::max())
    throw std::overflow_error("Memory note sequence exhausted");
  note.seq = state->lastNoteSeq + 1;
  if (note.createdAt <= 0)
    note.createdAt = QDateTime::currentSecsSinceEpoch();

  if (!state->directory.isEmpty()) {
    const QDir root(state->directory);
    MemoryLock fileLock(root);
    journal::append(
        inboxPath(root),
        QJsonDocument(noteToJson(note)).toJson(QJsonDocument::Compact));
  }

  state->lastNoteSeq = note.seq;
  state->inbox.push_back(note);
  lock.unlock();
  emit state->notifier.noteAppended();
  return note;
}

std::vector<MemoryNote>
MemoryStoreImpl::pendingNotes(std::uint64_t afterWatermark) const {
  std::lock_guard lock(state->mutex);
  if (afterWatermark < state->active->watermark &&
      !state->directory.isEmpty()) {
    QDir root(state->directory);
    MemoryLock fileLock(root);
    auto notes = recoverNotes(root, afterWatermark);
    std::erase_if(notes, [&](const MemoryNote &n) {
      return state->mutedNoteSeqs.contains(n.seq);
    });
    return notes;
  }
  return state->pendingNotesLocked(afterWatermark);
}

std::optional<MemoryEntry>
MemoryStoreImpl::readEntry(const std::string &identifier) const {
  const auto id =
      identifier.starts_with("pages/") ? identifier.substr(6) : identifier;
  if (!isValidMemoryId(id))
    return std::nullopt;
  std::lock_guard lock(state->mutex);
  if (state->mutedIds.contains(id))
    return std::nullopt;
  if (const auto *entry = state->active->findEntry(id))
    return *entry;
  return std::nullopt;
}

std::optional<MemoryNote> MemoryStoreImpl::readNote(std::uint64_t seq) const {
  std::lock_guard lock(state->mutex);
  if (seq == 0 || seq <= state->active->watermark ||
      state->mutedNoteSeqs.contains(seq))
    return std::nullopt;
  const auto found =
      std::ranges::lower_bound(state->inbox, seq, {}, &MemoryNote::seq);
  if (found == state->inbox.end() || found->seq != seq)
    return std::nullopt;
  return *found;
}

namespace {
template <class T> struct Candidate {
  const T *item;
  double score;
};

template <class T, class Better>
void consider(std::vector<Candidate<T>> &heap, const T &item, double score,
              std::size_t limit, Better better) {
  if (score <= 0)
    return;
  Candidate<T> candidate{&item, score};
  if (heap.size() == limit) {
    if (!better(candidate, heap.front()))
      return;
    std::pop_heap(heap.begin(), heap.end(), better);
    heap.pop_back();
  }
  heap.push_back(candidate);
  std::push_heap(heap.begin(), heap.end(), better);
}

MemorySearchResult
searchImpl(const MemorySnapshot &snapshot, const std::vector<MemoryNote> &notes,
           const std::unordered_set<std::string> &mutedIds,
           const std::unordered_set<std::uint64_t> &mutedNotes,
           const MemoryQuery &query,
           std::vector<std::optional<SearchText>> *index) {
  MemorySearchResult result;
  result.revision = snapshot.revision;
  if (!query.limit)
    return result;
  const auto tokens = tokenizeCaseFolded(query.text);
  const auto better = [](const auto &a, const auto &b) {
    if (a.score != b.score)
      return a.score > b.score;
    if (a.item->updatedAt != b.item->updatedAt)
      return a.item->updatedAt > b.item->updatedAt;
    return a.item->id < b.item->id;
  };
  if (index && !tokens.empty())
    index->resize(snapshot.entries.size());
  std::vector<Candidate<MemoryEntry>> entries;
  for (std::size_t i = 0; i < snapshot.entries.size(); ++i) {
    const auto &entry = snapshot.entries[i];
    if (mutedIds.contains(entry.id) ||
        !matchesFilters(entry.kind, entry.scope, entry.scopeId, entry.tags,
                        query))
      continue;
    const double bonus = (entry.pinned ? 0.5 : 0.0) + entry.importance * 0.25;
    double score = 1.0 + bonus;
    if (!tokens.empty()) {
      std::optional<SearchText> temp;
      auto &text = index ? (*index)[i] : temp;
      if (!text)
        text.emplace(formatPageId(entry.id), entry);
      score = scoreTextMatch(tokens, *text, bonus);
    }
    consider(entries, entry, score, query.limit, better);
  }
  std::sort_heap(entries.begin(), entries.end(), better);
  for (const auto &[entry, score] : entries)
    result.entries.push_back({*entry, score});

  if (query.includeInbox) {
    const auto newer = [](const auto &a, const auto &b) {
      return a.score != b.score ? a.score > b.score : a.item->seq > b.item->seq;
    };
    std::vector<Candidate<MemoryNote>> hits;
    for (const auto &note : notes) {
      if (note.seq <= snapshot.watermark || mutedNotes.contains(note.seq) ||
          !matchesFilters(note.kind, note.scope, note.scopeId, note.tags,
                          query))
        continue;
      const double score =
          tokens.empty()
              ? 1.0
              : scoreTextMatch(tokens, SearchText(formatNoteId(note.seq), note),
                               0);
      consider(hits, note, score, query.limit, newer);
    }
    std::sort_heap(hits.begin(), hits.end(), newer);
    for (const auto &[note, score] : hits)
      result.notes.push_back({*note, score});
  }
  return result;
}
} // namespace

MemorySearchResult MemoryStoreImpl::search(const MemoryQuery &query) const {
  std::lock_guard lock(state->mutex);
  return searchImpl(*state->active, state->inbox, state->mutedIds,
                    state->mutedNoteSeqs, query, &state->searchIndex);
}

MemorySearchResult
searchMemory(const MemorySnapshot &snapshot,
             const std::vector<MemoryNote> &notes,
             const std::unordered_set<std::string> &mutedIds,
             const std::unordered_set<std::uint64_t> &mutedNotes,
             const MemoryQuery &query) {
  return searchImpl(snapshot, notes, mutedIds, mutedNotes, query, nullptr);
}

bool MemoryStoreImpl::forget(const std::string &identifier) {
  return forgetImpl(identifier, nullptr);
}
bool MemoryStoreImpl::forgetVisible(const std::string &identifier,
                                    const MemoryAccess &access) {
  return forgetImpl(identifier, &access);
}
bool MemoryStoreImpl::forgetImpl(const std::string &identifier,
                                 const MemoryAccess *access) {
  if (const auto seq = parseNoteId(identifier)) {
    std::lock_guard lock(state->mutex);
    const auto note =
        std::ranges::lower_bound(state->inbox, *seq, {}, &MemoryNote::seq);
    if (note == state->inbox.end() || note->seq != *seq ||
        *seq <= state->active->watermark ||
        state->mutedNoteSeqs.contains(*seq) ||
        (access && !access->allows(note->scope, note->scopeId)))
      return false;
    auto nextMutedSeqs = state->mutedNoteSeqs;
    nextMutedSeqs.insert(*seq);
    if (!state->directory.isEmpty()) {
      const QDir root(state->directory);
      MemoryLock fileLock(root);
      writeMutedJson(root, state->mutedIds, nextMutedSeqs);
    }
    state->mutedNoteSeqs = std::move(nextMutedSeqs);
    return true;
  }

  const std::string key(pageKeyFromId(identifier));
  std::lock_guard lock(state->mutex);
  const auto *entry = state->active->findEntry(key);
  if (!entry || state->mutedIds.contains(key) ||
      (access && !access->allows(entry->scope, entry->scopeId)))
    return false;
  auto nextMutedSeqs = state->mutedNoteSeqs;
  nextMutedSeqs.insert(entry->sourceNotes.begin(), entry->sourceNotes.end());
  auto nextMutedIds = state->mutedIds;
  nextMutedIds.insert(key);
  nextMutedIds.insert(entry->mergedIds.begin(), entry->mergedIds.end());
  auto filtered = std::make_shared<MemorySnapshot>(*state->active);
  filterMuted(*filtered, nextMutedIds);
  if (!state->directory.isEmpty()) {
    const QDir root(state->directory);
    MemoryLock fileLock(root);
    writeMutedJson(root, nextMutedIds, nextMutedSeqs);
  }
  state->mutedNoteSeqs = std::move(nextMutedSeqs);
  state->mutedIds = std::move(nextMutedIds);
  state->searchIndex.clear();
  state->active = std::move(filtered);
  return true;
}

PinnedMemoryContext
MemoryStoreImpl::pinContext(const std::string &workingDirectory) const {
  std::lock_guard lock(state->mutex);
  return {state->active, state->pendingNotesLocked(state->active->watermark),
          state->mutedIds, state->mutedNoteSeqs,
          MemoryAccess{workingDirectory}};
}

void MemoryStoreImpl::reload() {
  std::lock_guard lock(state->mutex);
  state->loadLocked();
}

} // namespace lyra::desktop

#include "dreamWorkspace.hpp"
#include "memory/wiki.hpp"

#include <QDateTime>
#include <QRegularExpression>
#include <algorithm>
#include <stdexcept>

namespace lyra::desktop {
namespace {

template <class T> void addUnique(std::vector<T> &items, const T &item) {
  if (!std::ranges::contains(items, item))
    items.push_back(item);
}

void mergeMetadata(MemoryEntry &target, const MemoryEntry &other) {
  for (const auto &ev : other.evidence)
    addUnique(target.evidence, ev);
  for (const auto &tag : other.tags)
    addUnique(target.tags, tag);
  for (auto seq : other.sourceNotes)
    addUnique(target.sourceNotes, seq);
  target.pinned |= other.pinned;
  target.importance = std::max(target.importance, other.importance);
  target.updatedAt = QDateTime::currentSecsSinceEpoch();
}

QString normalized(const std::string &text) {
  return QString::fromStdString(text).simplified().toCaseFolded();
}

std::size_t pageKey(const MemoryEntry &entry) {
  return qHashMulti(0, static_cast<int>(entry.scope),
                    QString::fromUtf8(entry.scopeId), normalized(entry.title),
                    std::hash<std::string>{}(entry.content));
}

} // namespace

void DreamWorkspaceImpl::rebuildIndex() {
  duplicates.clear();
  for (std::size_t i = 0; i < draft.entries.size(); ++i)
    duplicates[pageKey(draft.entries[i])].push_back(i);
}

DreamWorkspaceImpl::DreamWorkspaceImpl(Init init)
    : base(std::move(init.base)), batch(init.records), draft(*base.snapshot) {
  wiki::stripIndex(draft);
  rebuildIndex();
  // Stage explicit notes before inference so a valid empty response cannot
  // discard them. Newly appended notes belong to the next batch.
  for (const auto &note : base.pendingNotes) {
    stagedNotes.push_back(
        remember(MemoryEntry{.kind = note.kind,
                             .scope = note.scope,
                             .scopeId = note.scopeId,
                             .title = note.title,
                             .content = note.content,
                             .tags = note.tags,
                             .evidence = {note.evidence},
                             .createdAt = note.createdAt,
                             .pinned = note.scope == MemoryScope::User ||
                                       note.scope == MemoryScope::Workspace,
                             .sourceNotes = {note.seq}}));
  }
}

void DreamWorkspaceImpl::setSources(std::vector<DreamSource> page) {
  sources = std::move(page);
}

const DreamSource &DreamWorkspaceImpl::sourceAt(std::size_t index) const {
  if (index >= sources.size())
    throw std::invalid_argument("Invalid source index for this page");
  return sources[index];
}

MemorySearchResult DreamWorkspaceImpl::search(const MemoryQuery &query) const {
  return searchMemory(draft, base.pendingNotes, base.mutedIds,
                      base.mutedNoteSeqs, query);
}

std::string DreamWorkspaceImpl::remember(MemoryEntry entry) {
  const auto title = normalized(entry.title);
  auto &candidates = duplicates[pageKey(entry)];
  for (auto pos : candidates) {
    auto &existing = draft.entries[pos];
    if (existing.scope == entry.scope && existing.scopeId == entry.scopeId &&
        normalized(existing.title) == title &&
        existing.content == entry.content) {
      mergeMetadata(existing, entry);
      return existing.id;
    }
  }
  entry.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
  entry.updatedAt = QDateTime::currentSecsSinceEpoch();
  if (!entry.createdAt)
    entry.createdAt = entry.updatedAt;
  draft.entries.emplace_back(std::move(entry));
  candidates.push_back(draft.entries.size() - 1);
  return draft.entries.back().id;
}

std::string DreamWorkspaceImpl::create(std::string title, std::string content,
                                       MemoryKind kind, std::size_t source) {
  const auto &origin = sourceAt(source);
  if (normalized(title).isEmpty() || normalized(content).isEmpty())
    throw std::invalid_argument("Title and content are required");
  return remember(MemoryEntry{
      .kind = kind,
      .scope = origin.scope,
      .scopeId = origin.scopeId,
      .title = std::move(title),
      .content = std::move(content),
      .evidence = {origin.evidence},
      .sourceNotes = origin.noteSeq ? std::vector{origin.noteSeq}
                                    : std::vector<std::uint64_t>{}});
}

void DreamWorkspaceImpl::update(std::string id,
                                std::optional<std::string> title,
                                std::optional<std::string> content,
                                std::optional<bool> pinned,
                                std::optional<std::size_t> source) {
  if (id == "@core") {
    if (!content || title || pinned || source ||
        content->contains(wiki::indexMarker))
      throw std::invalid_argument(
          "Only editable Markdown content is accepted for @core");
    draft.coreMemory = std::move(*content);
    return;
  }
  auto it = std::ranges::find(draft.entries, id, &MemoryEntry::id);
  if (it == draft.entries.end())
    throw std::invalid_argument("Unknown memory page");
  if ((!title && !content && !pinned && !source) ||
      (title && normalized(*title).isEmpty()) ||
      (content && normalized(*content).isEmpty()))
    throw std::invalid_argument("Provide a non-empty page edit");
  if (source) {
    const auto &origin = sourceAt(*source);
    if (it->scope != origin.scope || it->scopeId != origin.scopeId)
      throw std::invalid_argument("Source and page scopes differ");
    addUnique(it->evidence, origin.evidence);
    if (origin.noteSeq)
      addUnique(it->sourceNotes, origin.noteSeq);
  }
  if (title)
    it->title = std::move(*title);
  if (content) {
    it->content = std::move(*content);
    it->related.clear();
  }
  if (pinned)
    it->pinned = *pinned;
  it->updatedAt = QDateTime::currentSecsSinceEpoch();
  if (title || content)
    rebuildIndex();
}

void DreamWorkspaceImpl::erase(std::string id, std::string mergeInto) {
  const auto *old = draft.findEntry(id);
  if (!old || id == mergeInto)
    throw std::invalid_argument("Invalid source page");
  if (!mergeInto.empty()) {
    auto target = std::ranges::find(draft.entries, mergeInto, &MemoryEntry::id);
    if (target == draft.entries.end() || target->scope != old->scope ||
        target->scopeId != old->scopeId)
      throw std::invalid_argument("Merge requires a target in the same scope");
    mergeMetadata(*target, *old);
    addUnique(target->mergedIds, old->id);
    for (const auto &ancestor : old->mergedIds)
      addUnique(target->mergedIds, ancestor);
    for (const auto &related : old->related)
      if (related != mergeInto)
        addUnique(target->related, related);
  }
  draft.removeEntry(id);
  wiki::removeLinks(draft, id, mergeInto);
  std::ranges::replace(stagedNotes, id, mergeInto);
  rebuildIndex();
}

MemorySnapshot DreamWorkspaceImpl::finish() {
  static const QRegularExpression link(
      QStringLiteral(R"(\[\[(?:pages/)?([a-zA-Z0-9_-]{1,128})\]\])"));
  std::unordered_set<std::string_view> ids;
  for (const auto &entry : draft.entries)
    ids.insert(entry.id);
  for (auto &entry : draft.entries) {
    const auto text = QString::fromStdString(entry.content);
    auto matches = link.globalMatch(text);
    while (matches.hasNext()) {
      auto id = matches.next().captured(1).toStdString();
      if (id != entry.id && ids.contains(id))
        addUnique(entry.related, id);
    }
  }
  wiki::appendIndex(draft);
  if (!base.pendingNotes.empty())
    draft.watermark = base.pendingNotes.back().seq;
  if (!batch.empty())
    draft.recordWatermark = batch.back().sequence;
  return std::move(draft);
}

} // namespace lyra::desktop

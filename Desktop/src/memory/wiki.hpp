#pragma once

#include "memoryTypes.hpp"

namespace lyra::desktop::wiki {

inline constexpr std::string_view indexMarker = "<!-- LyraLab:wiki-index -->";

inline bool stripIndex(MemorySnapshot &draft) {
  const auto pos = draft.coreMemory.rfind(indexMarker);
  if (pos == std::string::npos)
    return false;
  draft.coreMemory.erase(pos);
  return true;
}

inline void appendIndex(MemorySnapshot &draft) {
  std::string index;
  for (const auto &entry : draft.entries) {
    // Only user-wide pages belong in the global navigation block.
    if (entry.scope != MemoryScope::User)
      continue;
    const auto title =
        QString::fromStdString(entry.title).simplified().left(100);
    const auto line =
        "- [[" + formatPageId(entry.id) + "]] " + title.toStdString() + "\n";
    if (index.size() + line.size() > 4096)
      break;
    index += line;
  }
  if (!index.empty()) {
    if (!draft.coreMemory.empty() && !draft.coreMemory.ends_with('\n'))
      draft.coreMemory += '\n';
    draft.coreMemory += indexMarker;
    draft.coreMemory += "\n## Wiki\n" + index;
  }
}

inline void redirect(std::string &body, const std::string &id,
                     const std::string &target) {
  const auto replacement =
      target.empty() ? "" : "[[" + formatPageId(target) + "]]";
  for (const auto &key : {id, formatPageId(id)}) {
    const auto link = "[[" + key + "]]";
    for (auto pos = body.find(link); pos != std::string::npos;
         pos = body.find(link, pos + replacement.size()))
      body.replace(pos, link.size(), replacement);
  }
}

inline void removeLinks(MemorySnapshot &draft, const std::string &id,
                        const std::string &target) {
  redirect(draft.coreMemory, id, target);
  for (auto &entry : draft.entries) {
    redirect(entry.content, id, entry.id == target ? "" : target);
    if (std::erase(entry.related, id) && !target.empty() &&
        entry.id != target && !std::ranges::contains(entry.related, target))
      entry.related.push_back(target);
  }
}

} // namespace lyra::desktop::wiki

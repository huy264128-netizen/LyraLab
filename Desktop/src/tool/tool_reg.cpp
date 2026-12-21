#include "tool/tools.hpp"

namespace lyra {

std::vector<tool> memoryTools() { return toolsFrom<^^tools::memory>(); }

std::vector<tool> memoryNoteTools() {
  return toolsFrom<^^tools::memoryNotes>();
}

std::vector<tool> pageTools() { return toolsFrom<^^tools::page>(); }

std::vector<tool> webTools() { return toolsFrom<^^tools::web>(); }

std::vector<tool> webViewTools() { return toolsFrom<^^tools::webview>(); }

std::vector<tool> chatTools() {
  return mergeTools(memoryTools(), memoryNoteTools(), pageTools(), webTools(),
                    webViewTools(),
                    toolsFrom<^^tools::shared, ^^tools::chat, ^^tools>());
}

std::vector<tool> dreamTools() {
  return mergeTools(memoryTools(),
                    toolsFrom<^^tools::memoryEdit, ^^tools::record,
                              ^^tools::shared, ^^tools::dream>());
}

} // namespace lyra

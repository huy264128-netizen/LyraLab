#pragma once

#include "tool/toolContext.hpp"
#include "tool/tool_define.hpp"

namespace tools {

namespace memory {

[[= lyra::ToolMeta{
    .name = "memory_search",
    .description =
        "Search long-term memories and pending notes by text, kind, or "
        "tags.",
    .schema =
        R"json({"type":"object","properties":{"query":{"type":"string","description":"Space-separated keywords to match"},"kind":{"type":"string","enum":["preference","fact","experience","procedure","decision","relationship"]},"tags":{"type":"array","items":{"type":"string"}},"limit":{"type":"integer","minimum":1,"maximum":50,"default":10},"include_inbox":{"type":"boolean","default":true}},"additionalProperties":false})json",
}]] void memorySearch(lyra::desktop::ToolCall input,
                      lyra::ToolOutputCallback output,
                      lyra::ToolContext &context);

[[= lyra::ToolMeta{
    .name = "memory_read",
    .description =
        "Read the full Markdown content, metadata, and evidence of a memory "
        "entry (pages/<id>), pending note (notes/<seq>), or core Markdown "
        "(@core).",
    .schema =
        R"json({"type":"object","properties":{"id":{"type":"string","description":"Page ID (pages/<id>) or pending note ID (notes/<seq>)"}},"required":["id"],"additionalProperties":false})json",
}]] void memoryRead(lyra::desktop::ToolCall input,
                    lyra::ToolOutputCallback output,
                    lyra::ToolContext &context);

} // namespace memory

namespace memoryNotes {

[[= lyra::ToolMeta{
    .name = "memory_remember",
    .description =
        "Record a new pending memory note into the append-only inbox for "
        "immediate recall and later background consolidation. All memories "
        "are global across sessions.",
    .schema =
        R"json({"type":"object","properties":{"title":{"type":"string","description":"Short descriptive title"},"content":{"type":"string","description":"UTF-8 Markdown note content"},"kind":{"type":"string","enum":["preference","fact","experience","procedure","decision","relationship"],"default":"fact"},"tags":{"type":"array","items":{"type":"string"}}},"required":["title","content"],"additionalProperties":false})json",
}]] void memoryRemember(lyra::desktop::ToolCall input,
                        lyra::ToolOutputCallback output,
                        lyra::ToolContext &context);

[[= lyra::ToolMeta{
    .name = "memory_forget",
    .description = "Immediately hide and mute a memory entry or pending note "
                   "(notes/<seq>) "
                   "so it is excluded from recall and future consolidation.",
    .schema =
        R"json({"type":"object","properties":{"id":{"type":"string","description":"Page ID (pages/<id>) or pending note ID (notes/<seq>)"}},"required":["id"],"additionalProperties":false})json",
}]] void memoryForget(lyra::desktop::ToolCall input,
                      lyra::ToolOutputCallback output,
                      lyra::ToolContext &context);

} // namespace memoryNotes
} // namespace tools

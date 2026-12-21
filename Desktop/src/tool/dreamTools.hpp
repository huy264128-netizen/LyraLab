#pragma once

#include "tool/tool_define.hpp"

namespace tools::memoryEdit {

[[= lyra::ToolMeta{
    .name = "memory_list",
    .description = "List draft Wiki pages with IDs and titles.",
    .schema =
        R"json({"type":"object","properties":{"offset":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":50}},"required":[],"additionalProperties":false})json"}]] void
    memoryList(lyra::desktop::ToolCall input, lyra::ToolOutputCallback output,
               lyra::ToolContext &context);

[[= lyra::ToolMeta{
    .name = "memory_create",
    .description = "Create a Markdown page. Cite the current page source "
                   "index. Use [[pages/id]] links. All pages are global.",
    .schema =
        R"json({"type":"object","properties":{"title":{"type":"string"},"content":{"type":"string"},"kind":{"type":"string","enum":["preference","fact","experience","procedure","decision","relationship"]},"source":{"type":"integer","minimum":0}},"required":["title","content","source"],"additionalProperties":false})json"}]] void
    memoryCreate(lyra::desktop::ToolCall input, lyra::ToolOutputCallback output,
                 lyra::ToolContext &context);

[[= lyra::ToolMeta{
    .name = "memory_update",
    .description = "Edit a draft page by ID. Cite source to add evidence. For "
                   "@core supply only id and content. The navigation index is "
                   "generated separately.",
    .schema =
        R"json({"type":"object","properties":{"id":{"type":"string"},"title":{"type":"string"},"content":{"type":"string"},"pinned":{"type":"boolean"},"source":{"type":"integer","minimum":0}},"required":["id"],"additionalProperties":false})json"}]] void
    memoryUpdate(lyra::desktop::ToolCall input, lyra::ToolOutputCallback output,
                 lyra::ToolContext &context);

[[= lyra::ToolMeta{
    .name = "memory_delete",
    .description =
        "Remove a draft page. For a merge, first update the target body, then "
        "pass merge_into to transfer evidence and redirect links.",
    .schema =
        R"json({"type":"object","properties":{"id":{"type":"string"},"merge_into":{"type":"string"}},"required":["id"],"additionalProperties":false})json"}]] void
    memoryDelete(lyra::desktop::ToolCall input, lyra::ToolOutputCallback output,
                 lyra::ToolContext &context);

} // namespace tools::memoryEdit

namespace tools::record {

[[= lyra::ToolMeta{
    .name = "inbox_list",
    .description = "List the current batch of pending notes and their staged "
                   "Wiki page IDs.",
    .schema =
        R"json({"type":"object","properties":{"offset":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":50}},"required":[],"additionalProperties":false})json"}]] void
    inboxList(lyra::desktop::ToolCall input, lyra::ToolOutputCallback output,
              lyra::ToolContext &context);

[[= lyra::ToolMeta{
    .name = "record_list",
    .description =
        "List conversation records in this batch by zero-based index.",
    .schema =
        R"json({"type":"object","properties":{"offset":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":50}},"required":[],"additionalProperties":false})json"}]] void
    recordList(lyra::desktop::ToolCall input, lyra::ToolOutputCallback output,
               lyra::ToolContext &context);

[[= lyra::ToolMeta{
    .name = "record_read",
    .description = "Read messages from a batch record by index. Offset and "
                   "limit count messages.",
    .schema =
        R"json({"type":"object","properties":{"index":{"type":"integer","minimum":0},"offset":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":50}},"required":["index"],"additionalProperties":false})json"}]] void
    recordRead(lyra::desktop::ToolCall input, lyra::ToolOutputCallback output,
               lyra::ToolContext &context);

} // namespace tools::record

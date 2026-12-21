#pragma once

#include "tool/tool_define.hpp"

namespace tools::page {

inline bool hasPage(const lyra::desktop::Agent &agent) {
  return bool(agent.pageTypeMask());
}

inline constexpr lyra::StaticString pageIdSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1}},"required":["page_id"],"additionalProperties":false})json";

[[= lyra::ToolMeta{
    .name = "get_page_infos",
    .description = "List all open pages across windows without locking them. "
                   "Use get_page with a page_id to operate on a page.",
    .schema =
        R"json({"type":"object","properties":{},"additionalProperties":false})json",
}]] void getPageInfos(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                      lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "get_page",
    .description =
        "Lock an open page by page_id and return its details. Page-specific "
        "tools become available on the next turn. Cannot take a page from "
        "another agent. Use page_release when finished.",
    .schema = pageIdSchema,
}]] void getPage(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                 lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "page_list",
    .description = "List open pages, their window and page IDs, titles, types, "
                   "visible URIs, URI modes and ownership (self, free, other).",
    .schema =
        R"json({"type":"object","properties":{},"additionalProperties":false})json",
    .visibility = &hasPage,
}]] void pageList(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                  lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "page_info",
    .description =
        "Read a page's title, type, visible URI, URI mode and ownership.",
    .schema = pageIdSchema,
    .visibility = &hasPage,
}]] void pageInfo(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                  lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "page_create",
    .description =
        "Create and acquire a page of a supported type. Omit window_id "
        "to choose a compatible window or open one if available.",
    .schema =
        R"json({"type":"object","properties":{"type":{"type":"string","enum":["web","chat","word","spreadsheet","presentation","pdf"]},"window_id":{"type":"integer","minimum":1}},"required":["type"],"additionalProperties":false})json",
    .visibility = &hasPage,
}]] void pageCreate(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                    lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "page_acquire",
    .description =
        "Acquire an unoccupied page. Cannot take it from another agent.",
    .schema = pageIdSchema,
    .visibility = &hasPage,
}]] void pageAcquire(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                     lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "page_release",
    .description = "Release a page you hold without closing it. Releasing your "
                   "last page leaves get_page_infos and get_page available.",
    .schema = pageIdSchema,
    .visibility = &hasPage,
}]] void pageRelease(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                     lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "page_close",
    .description =
        "Close a page you hold. An empty window closes too. Closing "
        "your last page leaves get_page_infos and get_page available.",
    .schema = pageIdSchema,
    .visibility = &hasPage,
}]] void pageClose(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                   lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "page_set_uri",
    .description =
        "Request a new URI for an editable page you hold. Use a full "
        "HTTP(S) URL for web pages. Success means accepted, not loaded.",
    .schema =
        R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"uri":{"type":"string","minLength":1}},"required":["page_id","uri"],"additionalProperties":false})json",
    .visibility = &hasPage,
}]] void pageSetUri(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                    lyra::ToolContext &);

} // namespace tools::page

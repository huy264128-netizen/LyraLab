#pragma once

#include "tool/tool_define.hpp"

namespace tools::webview {

inline bool hasWebPage(const lyra::desktop::Agent &agent) {
  return agent.hasPageType(lyra::desktop::PageType::Web);
}

inline constexpr lyra::StaticString pageSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1}},"required":["page_id"],"additionalProperties":false})json";

inline constexpr lyra::StaticString urlSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"url":{"type":"string","minLength":1}},"required":["page_id","url"],"additionalProperties":false})json";

inline constexpr lyra::StaticString readSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"selector":{"type":"string","minLength":1}},"required":["page_id"],"additionalProperties":false})json";

inline constexpr lyra::StaticString selectorSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"selector":{"type":"string","minLength":1}},"required":["page_id","selector"],"additionalProperties":false})json";

inline constexpr lyra::StaticString fillSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"selector":{"type":"string","minLength":1},"text":{"type":"string"}},"required":["page_id","selector","text"],"additionalProperties":false})json";

inline constexpr lyra::StaticString scrollSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"delta_x":{"type":"number"},"delta_y":{"type":"number"}},"required":["page_id","delta_x","delta_y"],"additionalProperties":false})json";

[[= lyra::ToolMeta{
    .name = "webview_state",
    .description =
        "Read tab URL, title, loading, ready and history availability.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void state(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
               lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_navigate",
    .description =
        "Navigate to an HTTP(S) URL. Check webview_state for readiness.",
    .schema = urlSchema,
    .visibility = &hasWebPage,
}]] void navigate(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                  lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_back",
    .description = "Go back one history entry.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void back(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
              lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_forward",
    .description = "Go forward one history entry.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void forward(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                 lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_reload",
    .description = "Reload this tab.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void reload(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_stop",
    .description = "Stop loading this tab.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void stop(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
              lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_read",
    .description = "Read up to 16000 characters from the main document or "
                   "first CSS match.",
    .schema = readSchema,
    .visibility = &hasWebPage,
}]] void read(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
              lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_query",
    .description = "Count main-document CSS matches and list up to 50 with "
                   "text, links and viewport rectangles.",
    .schema = selectorSchema,
    .visibility = &hasWebPage,
}]] void query(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
               lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_click",
    .description = "Dispatch a DOM click on the first CSS match. Not a trusted "
                   "touch. Verify the result.",
    .schema = selectorSchema,
    .visibility = &hasWebPage,
}]] void click(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
               lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_fill",
    .description = "Replace the first matching editable text field or textarea "
                   "and dispatch input and change events.",
    .schema = fillSchema,
    .visibility = &hasWebPage,
}]] void fill(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
              lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_scroll",
    .description = "Scroll the main viewport by CSS pixel deltas and return "
                   "the resulting position.",
    .schema = scrollSchema,
    .visibility = &hasWebPage,
}]] void scroll(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "webview_snapshot",
    .description = "List numbered interactive targets and CSS paths.",
    .schema =
        R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"selector":{"type":"string","minLength":1}},"required":["page_id"],"additionalProperties":false})json",
    .visibility = &hasWebPage}]] void snapshot(lyra::desktop::ToolCall,
                                               lyra::ToolOutputCallback,
                                               lyra::ToolContext &);
[[= lyra::ToolMeta{
    .name = "webview_element",
    .description = "Click, fill, select, check or submit a CSS target. Pass "
                   "text for fill/select, checked for check.",
    .schema =
        R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"selector":{"type":"string","minLength":1},"action":{"type":"string","enum":["click","fill","select","check","submit"]},"text":{"type":"string"},"checked":{"type":"boolean"}},"required":["page_id","selector","action"],"additionalProperties":false})json",
    .visibility = &hasWebPage}]] void element(lyra::desktop::ToolCall,
                                              lyra::ToolOutputCallback,
                                              lyra::ToolContext &);
[[= lyra::ToolMeta{
    .name = "webview_extract",
    .description = "Read visible text, links or a table. Use ' >>> ' to enter "
                   "a same-origin frame or open shadow root.",
    .schema =
        R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"action":{"type":"string","enum":["read","links","table"]},"selector":{"type":"string","minLength":1}},"required":["page_id","action"],"additionalProperties":false})json",
    .visibility = &hasWebPage}]] void extract(lyra::desktop::ToolCall,
                                              lyra::ToolOutputCallback,
                                              lyra::ToolContext &);
[[= lyra::ToolMeta{
    .name = "webview_wait",
    .description = "On a loaded page wait up to ten seconds for a target or "
                   "stable markup.",
    .schema =
        R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"condition":{"type":"string","enum":["stable","present","absent","visible","hidden","enabled"]},"selector":{"type":"string","minLength":1}},"required":["page_id","condition"],"additionalProperties":false})json",
    .visibility = &hasWebPage}]] void wait(lyra::desktop::ToolCall,
                                           lyra::ToolOutputCallback,
                                           lyra::ToolContext &);
#ifdef Q_OS_ANDROID
[[= lyra::ToolMeta{
    .name = "webview_screenshot",
    .description = "Capture the visible held WebView as PNG.",
    .schema =
        R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1}},"required":["page_id"],"additionalProperties":false})json",
    .visibility = &hasWebPage}]] void screenshot(lyra::desktop::ToolCall,
                                                 lyra::ToolOutputCallback,
                                                 lyra::ToolContext &);
#endif
} // namespace tools::webview

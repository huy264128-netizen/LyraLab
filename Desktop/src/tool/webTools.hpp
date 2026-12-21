#pragma once

#include "tool/tool_define.hpp"

namespace tools::web {
#if defined(LYRALAB_HAS_BROWSER) && !defined(LYRALAB_USE_WEBVIEW)

inline bool hasWebPage(const lyra::desktop::Agent &agent) {
  return agent.hasPageType(lyra::desktop::PageType::Web);
}

inline constexpr lyra::StaticString urlSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"url":{"type":"string","minLength":1}},"required":["page_id","url"],"additionalProperties":false})json";

inline constexpr lyra::StaticString ignoreCacheSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"ignore_cache":{"type":"boolean","default":false}},"required":["page_id"],"additionalProperties":false})json";

inline constexpr lyra::StaticString pageSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1}},"required":["page_id"],"additionalProperties":false})json";

inline constexpr lyra::StaticString entryIdSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"entry_id":{"type":"integer","minimum":1,"maximum":2147483647}},"required":["page_id","entry_id"],"additionalProperties":false})json";

inline constexpr lyra::StaticString selectorSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"node_id":{"type":"integer","minimum":1,"maximum":2147483647},"selector":{"type":"string","minLength":1}},"required":["page_id","node_id","selector"],"additionalProperties":false})json";

inline constexpr lyra::StaticString nodeIdSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"node_id":{"type":"integer","minimum":1,"maximum":2147483647}},"required":["page_id","node_id"],"additionalProperties":false})json";

inline constexpr lyra::StaticString positionSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"x":{"type":"number"},"y":{"type":"number"}},"required":["page_id","x","y"],"additionalProperties":false})json";

inline constexpr lyra::StaticString scrollSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"x":{"type":"number"},"y":{"type":"number"},"delta_x":{"type":"number"},"delta_y":{"type":"number"}},"required":["page_id","x","y","delta_x","delta_y"],"additionalProperties":false})json";

inline constexpr lyra::StaticString textSchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"text":{"type":"string","minLength":1}},"required":["page_id","text"],"additionalProperties":false})json";

inline constexpr lyra::StaticString keySchema =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"key":{"type":"string","minLength":1}},"required":["page_id","key"],"additionalProperties":false})json";

[[= lyra::ToolMeta{
    .name = "web_navigate",
    .description = "Navigate this tab to an HTTP(S) URL. Wait for a fresh "
                   "document before using nodes.",
    .schema = urlSchema,
    .visibility = &hasWebPage,
}]] void navigate(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                  lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_reload",
    .description = "Reload this tab, optionally bypassing its cache.",
    .schema = ignoreCacheSchema,
    .visibility = &hasWebPage,
}]] void reload(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_stop_loading",
    .description = "Stop loading this tab.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void stopLoading(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                     lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_get_navigation_history",
    .description = "List history entries and the current index.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void getNavigationHistory(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                              lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_navigate_to_history_entry",
    .description =
        "Navigate to an entry ID returned by web_get_navigation_history.",
    .schema = entryIdSchema,
    .visibility = &hasWebPage,
}]] void navigateToHistoryEntry(lyra::desktop::ToolCall,
                                lyra::ToolOutputCallback, lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_get_layout_metrics",
    .description = "Read viewport and document dimensions in CSS pixels.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void getLayoutMetrics(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                          lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_screenshot",
    .description = "Capture the viewport as a PNG attachment.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void captureScreenshot(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                           lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_get_document",
    .description =
        "Read the document root and its nodeId. Refresh after navigation.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void getDocument(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                     lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_query_selector",
    .description =
        "Find the first CSS match below node_id. Returns nodeId or zero.",
    .schema = selectorSchema,
    .visibility = &hasWebPage,
}]] void querySelector(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                       lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_query_selector_all",
    .description = "List nodeIds matching a CSS selector below node_id.",
    .schema = selectorSchema,
    .visibility = &hasWebPage,
}]] void querySelectorAll(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                          lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_get_outer_html",
    .description = "Read the outer HTML of a DOM node.",
    .schema = nodeIdSchema,
    .visibility = &hasWebPage,
}]] void getOuterHTML(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                      lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_get_box_model",
    .description = "Read the CSS box coordinates of a DOM node.",
    .schema = nodeIdSchema,
    .visibility = &hasWebPage,
}]] void getBoxModel(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                     lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_focus",
    .description = "Focus a DOM node before entering text.",
    .schema = nodeIdSchema,
    .visibility = &hasWebPage,
}]] void focus(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
               lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_scroll_into_view",
    .description = "Scroll a DOM node into view.",
    .schema = nodeIdSchema,
    .visibility = &hasWebPage,
}]] void scrollIntoView(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                        lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_get_accessibility_tree",
    .description = "Read the full accessibility tree for this tab.",
    .schema = pageSchema,
    .visibility = &hasWebPage,
}]] void getAccessibilityTree(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                              lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_move_mouse",
    .description = "Move the pointer to viewport coordinates in CSS pixels.",
    .schema = positionSchema,
    .visibility = &hasWebPage,
}]] void moveMouse(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                   lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_click",
    .description = "Left-click at viewport coordinates in CSS pixels.",
    .schema = positionSchema,
    .visibility = &hasWebPage,
}]] void click(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
               lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_scroll",
    .description =
        "Send a wheel event at (x, y). Coordinates and deltas use CSS pixels.",
    .schema = scrollSchema,
    .visibility = &hasWebPage,
}]] void scroll(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_insert_text",
    .description = "Insert UTF-8 text at the current focus.",
    .schema = textSchema,
    .visibility = &hasWebPage,
}]] void insertText(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                    lyra::ToolContext &);

[[= lyra::ToolMeta{
    .name = "web_press_key",
    .description =
        "Press and release a key by its DOM key name, such as Enter.",
    .schema = keySchema,
    .visibility = &hasWebPage,
}]] void pressKey(lyra::desktop::ToolCall, lyra::ToolOutputCallback,
                  lyra::ToolContext &);

inline constexpr lyra::StaticString stateOptions =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"after":{"type":"integer","minimum":0}},"required":["page_id"],"additionalProperties":false})json";
[[= lyra::ToolMeta{
    .name = "web_state",
    .description = "Read navigation state, document generation, CDP "
                   "availability and tab events after a sequence number.",
    .schema = stateOptions,
    .visibility = &hasWebPage}]] void state(lyra::desktop::ToolCall,
                                            lyra::ToolOutputCallback,
                                            lyra::ToolContext &);

inline constexpr lyra::StaticString waitOptions =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"condition":{"type":"string","enum":["ready","stable","url","present","absent","visible","hidden","enabled","text"]},"selector":{"type":"string","minLength":1},"url":{"type":"string","minLength":1},"text":{"type":"string","minLength":1},"timeout_ms":{"type":"integer","minimum":1,"maximum":30000}},"required":["page_id","condition"],"additionalProperties":false})json";
[[= lyra::ToolMeta{
    .name = "web_wait",
    .description = "Wait for a document condition, exact URL, or CSS target. "
                   "Stable requires 400 ms without markup changes.",
    .schema = waitOptions,
    .visibility = &hasWebPage}]] void wait(lyra::desktop::ToolCall,
                                           lyra::ToolOutputCallback,
                                           lyra::ToolContext &);

inline constexpr lyra::StaticString snapshotOptions =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"selector":{"type":"string","minLength":1},"changes":{"type":"boolean"}},"required":["page_id"],"additionalProperties":false})json";
[[= lyra::ToolMeta{
    .name = "web_snapshot",
    .description = "Read numbered interactive targets and CSS selectors, "
                   "optionally only changes since your last snapshot.",
    .schema = snapshotOptions,
    .visibility = &hasWebPage}]] void snapshot(lyra::desktop::ToolCall,
                                               lyra::ToolOutputCallback,
                                               lyra::ToolContext &);

inline constexpr lyra::StaticString extractOptions =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"action":{"type":"string","enum":["read","links","table"]},"selector":{"type":"string","minLength":1}},"required":["page_id","action"],"additionalProperties":false})json";
[[= lyra::ToolMeta{
    .name = "web_extract",
    .description =
        "Read visible text, links or table rows. Optional CSS root. Use ' >>> "
        "' to enter an open shadow root or same-origin iframe.",
    .schema = extractOptions,
    .visibility = &hasWebPage}]] void extract(lyra::desktop::ToolCall,
                                              lyra::ToolOutputCallback,
                                              lyra::ToolContext &);

inline constexpr lyra::StaticString elementOptions =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"action":{"type":"string","enum":["click","fill","select","check","submit"]},"selector":{"type":"string","minLength":1},"text":{"type":"string"},"checked":{"type":"boolean"},"document":{"type":"integer","minimum":1}},"required":["page_id","action","selector"],"additionalProperties":false})json";
[[= lyra::ToolMeta{
    .name = "web_element",
    .description = "Act on a CSS selector. Pass text for fill/select, checked "
                   "for check. Optional document guards against navigation.",
    .schema = elementOptions,
    .visibility = &hasWebPage}]] void element(lyra::desktop::ToolCall,
                                              lyra::ToolOutputCallback,
                                              lyra::ToolContext &);

inline constexpr lyra::StaticString pointerOptions =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"action":{"type":"string","enum":["click","double_click","down","up","move","drag","tap","long_press","swipe"]},"button":{"type":"string","enum":["left","middle","right"]},"x":{"type":"number"},"y":{"type":"number"},"end_x":{"type":"number"},"end_y":{"type":"number"},"duration_ms":{"type":"integer","minimum":0,"maximum":5000}},"required":["page_id","action","x","y"],"additionalProperties":false})json";
[[= lyra::ToolMeta{
    .name = "web_pointer",
    .description = "Use CSS viewport coordinates. Drag/swipe require end_x and "
                   "end_y. Move means move while holding button.",
    .schema = pointerOptions,
    .visibility = &hasWebPage}]] void pointer(lyra::desktop::ToolCall,
                                              lyra::ToolOutputCallback,
                                              lyra::ToolContext &);

inline constexpr lyra::StaticString keyboardOptions =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"key":{"type":"string","minLength":1},"action":{"type":"string","enum":["press","down","up"]},"duration_ms":{"type":"integer","minimum":0,"maximum":5000}},"required":["page_id","key"],"additionalProperties":false})json";
[[= lyra::ToolMeta{
    .name = "web_keyboard",
    .description =
        "Press, hold or release a DOM key or chord, e.g. Ctrl+a, Shift+Tab.",
    .schema = keyboardOptions,
    .visibility = &hasWebPage}]] void keyboard(lyra::desktop::ToolCall,
                                               lyra::ToolOutputCallback,
                                               lyra::ToolContext &);

inline constexpr lyra::StaticString captureOptions =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"selector":{"type":"string","minLength":1},"x":{"type":"number"},"y":{"type":"number"},"width":{"type":"number"},"height":{"type":"number"},"annotate":{"type":"boolean"}},"required":["page_id"],"additionalProperties":false})json";
[[= lyra::ToolMeta{
    .name = "web_capture",
    .description =
        "PNG of full page by default, a CSS selector, or document rectangle "
        "x/y/width/height. Set annotate for numbered viewport targets.",
    .schema = captureOptions,
    .visibility = &hasWebPage}]] void capture(lyra::desktop::ToolCall,
                                              lyra::ToolOutputCallback,
                                              lyra::ToolContext &);

inline constexpr lyra::StaticString uploadOptions =
    R"json({"type":"object","properties":{"page_id":{"type":"integer","minimum":1},"node_id":{"type":"integer","minimum":1},"resource_id":{"type":"string","minLength":1}},"required":["page_id","node_id","resource_id"],"additionalProperties":false})json";
[[= lyra::ToolMeta{
    .name = "web_upload",
    .description = "Ask the user to approve attaching an imported resource to "
                   "a file input node. No filesystem paths.",
    .schema = uploadOptions,
    .visibility = &hasWebPage}]] void upload(lyra::desktop::ToolCall,
                                             lyra::ToolOutputCallback,
                                             lyra::ToolContext &);

#endif
} // namespace tools::web

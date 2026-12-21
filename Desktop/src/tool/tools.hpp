#pragma once

#include "tool/dreamTools.hpp"
#include "tool/memoryTools.hpp"
#include "tool/pageTools.hpp"
#include "tool/toolContext.hpp"
#include "tool/toolRegistry.hpp"
#include "tool/webTools.hpp"
#ifdef LYRALAB_USE_WEBVIEW
#include "tool/android/webViewTools.hpp"
#endif

#include <string>

namespace tools {

namespace webview {}
namespace shared {}
namespace dream {}

namespace chat {

// Example:
// [[=lyra::ToolMeta{
//     .name = "echo",
//     .description = "Return the input payload unchanged",
//     .schema = R"({"type":"object","properties":{"text":{"type":"string"}}})",
// }]]
// void exampleTool(lyra::desktop::ToolCall input,
//                  lyra::ToolOutputCallback output, lyra::ToolContext &context)
//                  {
//   output({.content = {{std::move(input.arguments)}}});
// }
//
// For an async tool, define the ordinary implementation (use ToolIgnore if
// it is in this namespace), and register its wrapper instead:
// [[=lyra::ToolMeta{.name = "echo_async"}]]
// inline constexpr auto echoAsync = lyra::async<&exampleTool>;

} // namespace chat
} // namespace tools

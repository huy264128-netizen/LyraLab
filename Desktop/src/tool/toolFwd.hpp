#pragma once

#include <MaoTL/dynamic_reflection/reflectable.hpp>

namespace lyra {
struct tool_define;
using tool = maotl::reflectable<tool_define, "tool">;
} // namespace lyra

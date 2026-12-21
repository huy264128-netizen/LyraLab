#pragma once

#include "tool/tool_define.hpp"

namespace lyra {
namespace detail {
consteval bool isToolFunction(std::meta::info member) {
  if (!std::meta::is_function(member) ||
      std::meta::is_function_template(member)) {
    return false;
  }
  if (!std::meta::is_same_type(std::meta::type_of(member), ^^ToolFunction)) {
    return false;
  }
  if (!std::meta::annotations_of_with_type(member, ^^ToolIgnore).empty()) {
    return false;
  }
  return true;
}

consteval bool isAsyncTool(std::meta::info member) {
  return std::meta::is_variable(member) &&
         std::meta::is_same_type(std::meta::type_of(member),
                                 ^^const AsyncTool) &&
         std::meta::annotations_of_with_type(member, ^^ToolIgnore).empty();
}

template <std::meta::info Namespace> static consteval auto toolMembers() {
  static_assert(std::meta::is_namespace(Namespace));
  std::vector<std::meta::info> selected;
  for (auto member : std::meta::members_of(
           Namespace, std::meta::access_context::unprivileged())) {
    if (isToolFunction(member) || isAsyncTool(member))
      selected.push_back(member);
  }
  return std::define_static_array(selected);
}

template <std::meta::info Namespace>
static void appendTools(std::vector<tool> &result) {
  template for (constexpr auto member : toolMembers<Namespace>()) {
    constexpr auto annotations = std::define_static_array(
        std::meta::annotations_of_with_type(member, ^^ToolMeta));
    static_assert(annotations.size() <= 1,
                  "A tool may have at most one ToolMeta annotation");

    tool_define def{};
    if constexpr (isAsyncTool(member))
      def.tool_function = [:member:];
    else
      def.tool_function = &[:member:];
    if constexpr (annotations.size() == 1) {
      constexpr auto meta = std::meta::extract<ToolMeta>(annotations[0]);
      def.tool = meta.name.empty()
                     ? std::string(std::meta::identifier_of(member))
                     : std::string(meta.name.view());
      def.visibility = meta.visibility;
      def.description = std::string(meta.description.view());
      def.tool_schema = std::string(meta.schema.view());
    } else {
      def.tool = std::string(std::meta::identifier_of(member));
      def.tool_schema = "{}";
    }
    result.emplace_back(std::move(def));
  }
}

} // namespace detail

// Reflection sees the declarations visible here in the calling translation
// unit.
template <std::meta::info... Namespaces> static std::vector<tool> toolsFrom() {
  std::vector<tool> result;
  result.reserve(
      (std::size_t{0} + ... + detail::toolMembers<Namespaces>().size()));
  (detail::appendTools<Namespaces>(result), ...);
  return result;
}
} // namespace lyra

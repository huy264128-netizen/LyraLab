#pragma once

#include <QFlags>
#include <array>
#include <cstdint>

namespace lyra::desktop {

using PageId = std::uint64_t;

enum class PageUriMode { Editable, ReadOnly, Hidden };

enum class PageType : std::uint32_t {
  Chat = 1u << 0,
  Web = 1u << 1,
  Word = 1u << 2,
  Spreadsheet = 1u << 3,
  Presentation = 1u << 4,
  Pdf = 1u << 5,
  Start = 1u << 6,
  Settings = 1u << 7,
};
inline constexpr std::array officePageTypes{
    PageType::Word, PageType::Spreadsheet, PageType::Presentation,
    PageType::Pdf};
Q_DECLARE_FLAGS(PageTypeMask, PageType)
Q_DECLARE_OPERATORS_FOR_FLAGS(PageTypeMask)

} // namespace lyra::desktop

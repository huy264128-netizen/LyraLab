#pragma once

#include "page/pageTypes.hpp"
#include <QIcon>
#include <QString>
#include <array>

namespace lyra::desktop {

// Stable IDs stored in QSettings, independent of menu order and translations.
enum class WindowLayout {
  Horizontal = 0,
  Vertical = 1,
  Mobile = 2,
  LargeMobile = 3
};

inline constexpr std::array windowLayouts{
    WindowLayout::Horizontal, WindowLayout::Vertical, WindowLayout::Mobile,
    WindowLayout::LargeMobile};

WindowLayout preferredWindowLayout();
QString layoutName(WindowLayout mode);
QIcon layoutIcon(WindowLayout mode);

enum class Symbol {
  Back,
  Forward,
  Reload,
  Stop,
  Add,
  ChevronDown,
  Close,
  Menu,
  Web,
  Chat,
  Tools,
  Send
};
QString officePageName(PageType type);
QIcon pageIcon(PageType type);
QIcon symbolIcon(Symbol symbol);

} // namespace lyra::desktop

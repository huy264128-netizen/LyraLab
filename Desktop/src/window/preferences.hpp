#pragma once

#include "page/pageTypes.hpp"
#include <QObject>

namespace lyra::desktop {

// Shared by the GUI thread. Window layout itself remains per-window.
class Preferences final : public QObject {
  Q_OBJECT
public:
  PageType startupPage() const;
  bool tabPreviews() const;
  bool ctrlEnterToSend() const;

  void setStartupPage(PageType type);
  void setTabPreviews(bool enabled);
  void setCtrlEnterToSend(bool enabled);

signals:
  void changed();
};

Preferences &preferences();

} // namespace lyra::desktop

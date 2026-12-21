#include "preferences.hpp"
#include <QApplicationStatic>
#include <QSettings>

namespace lyra::desktop {
namespace {
constexpr auto startupKey = "window/startupPage";
constexpr auto previewKey = "window/tabPreviews";
constexpr auto sendKey = "chat/ctrlEnterToSend";
Q_APPLICATION_STATIC(Preferences, sharedPreferences)
} // namespace

Preferences &preferences() { return *sharedPreferences; }

PageType Preferences::startupPage() const {
  return QSettings().value(startupKey).toString() == "chat" ? PageType::Chat
                                                            : PageType::Start;
}

bool Preferences::tabPreviews() const {
  return QSettings().value(previewKey, true).toBool();
}

bool Preferences::ctrlEnterToSend() const {
  return QSettings().value(sendKey, false).toBool();
}

void Preferences::setStartupPage(PageType type) {
  QSettings().setValue(startupKey, type == PageType::Chat ? "chat" : "start");
  emit changed();
}

void Preferences::setTabPreviews(bool enabled) {
  QSettings().setValue(previewKey, enabled);
  emit changed();
}

void Preferences::setCtrlEnterToSend(bool enabled) {
  QSettings().setValue(sendKey, enabled);
  emit changed();
}

} // namespace lyra::desktop

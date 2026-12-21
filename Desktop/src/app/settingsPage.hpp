#pragma once

#include "page/page.hpp"
#include "window/layout.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QStackedWidget;

namespace lyra::desktop {

class SettingsPage;
struct SettingsPageElements {
  SettingsPage *page = nullptr;
  QWidget *general = nullptr;
  QWidget *providers = nullptr;
  QStackedWidget *editors = nullptr;
  QHBoxLayout *outer = nullptr;
  QGridLayout *grid = nullptr;
  QButtonGroup *layouts = nullptr;
  QComboBox *startup = nullptr;
  QCheckBox *previews = nullptr;
  QComboBox *shortcut = nullptr;
  QLabel *shortcutHint = nullptr;
  QList<QLabel *> icons;
  int columns = 0;

  void onSection(bool providersVisible);
  void onProvider(int index);
  void syncPreferences();
  void onLayout(int id);
  void onStartup(int index);
  void onPreviews(bool enabled);
  void onShortcut(int index);
};

using ReflectedSettingsPageElements = maotl::reflectable<SettingsPageElements>;

class SettingsPage final : public TypedPage<PageType::Settings> {
  Q_OBJECT
public:
  SettingsPage();
  void selectLayout(WindowLayout mode);

signals:
  void layoutRequested(WindowLayout mode);
  void signInRequested();

private:
  void resizeEvent(QResizeEvent *event) override;
  ReflectedSettingsPageElements reflected{};
};

} // namespace lyra::desktop

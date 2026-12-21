#pragma once

#include <QString>
#include <QStringList>
#include <expected>

namespace lyra::desktop {

struct HelperLaunchSpec {
  QString program;
  QStringList arguments;
  bool elevated = false;
};

QString helperExecutablePath();
std::expected<HelperLaunchSpec, QString> helperLaunchSpec(bool elevated);

} // namespace lyra::desktop

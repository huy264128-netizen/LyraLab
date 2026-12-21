#include "helper/helperLocator.hpp"

#include <QCoreApplication>
#include <QStandardPaths>
#include <unistd.h>

namespace lyra::desktop {

QString helperExecutablePath() {
  return QCoreApplication::applicationDirPath() +
         QStringLiteral("/LyraLabHelper");
}

std::expected<HelperLaunchSpec, QString> helperLaunchSpec(bool elevated) {
  const auto helper = helperExecutablePath();
  if (!elevated)
    return HelperLaunchSpec{helper, {}, false};

  if (::geteuid() == 0)
    return HelperLaunchSpec{helper, {}, true};

  const auto pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
  if (pkexec.isEmpty())
    return std::unexpected(
        QStringLiteral("pkexec not found; cannot elevate Helper"));

  return HelperLaunchSpec{pkexec, {helper}, true};
}

} // namespace lyra::desktop

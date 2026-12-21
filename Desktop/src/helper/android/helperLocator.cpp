#include "helper/helperLocator.hpp"

#include <QCoreApplication>
#include <QFileInfo>

namespace lyra::desktop {

QString helperExecutablePath() {
  const auto appDir = QCoreApplication::applicationDirPath();
  // Android packages executables inside nativeLibraryDir as lib*.so so they
  // retain execute permissions under Android 10+ W^X restrictions.
  const auto bundled = appDir + QStringLiteral("/libLyraLabHelper.so");
  if (QFileInfo::exists(bundled))
    return bundled;
  return appDir + QStringLiteral("/LyraLabHelper");
}

std::expected<HelperLaunchSpec, QString> helperLaunchSpec(bool elevated) {
  if (!elevated)
    return HelperLaunchSpec{helperExecutablePath(), {}, false};

  // TODO: Implement Android Helper elevation later.
  return std::unexpected(
      QStringLiteral("Elevated Helper launch is not implemented on Android"));
}

} // namespace lyra::desktop

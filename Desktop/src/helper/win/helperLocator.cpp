#include "helper/helperLocator.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QCoreApplication>

namespace lyra::desktop {
namespace {

bool isProcessElevated() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return false;
  TOKEN_ELEVATION elevation{};
  DWORD size = 0;
  const bool ok = GetTokenInformation(token, TokenElevation, &elevation,
                                      sizeof(elevation), &size) != FALSE;
  CloseHandle(token);
  return ok && elevation.TokenIsElevated != 0;
}

} // namespace

QString helperExecutablePath() {
  return QCoreApplication::applicationDirPath() +
         QStringLiteral("/LyraLabHelper.exe");
}

std::expected<HelperLaunchSpec, QString> helperLaunchSpec(bool elevated) {
  const auto helper = helperExecutablePath();
  if (!elevated)
    return HelperLaunchSpec{helper, {}, false};

  if (isProcessElevated())
    return HelperLaunchSpec{helper, {}, true};

  return HelperLaunchSpec{helper, {QStringLiteral("--elevate")}, true};
}

} // namespace lyra::desktop

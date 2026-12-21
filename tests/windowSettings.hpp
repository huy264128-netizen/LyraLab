#pragma once

#include <QCoreApplication>
#include <QSettings>
#include <QTemporaryDir>

// Keep tests that switch layouts out of the user's native settings store.
inline void isolateWindowSettings(const QTemporaryDir &root) {
  QCoreApplication::setOrganizationName("LyraLabTests");
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root.path());
}

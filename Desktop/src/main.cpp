#include "app/launchServer.hpp"
#include "app/mainWindow.hpp"
#include "context/globalContext.hpp"
#include "memory/memoryStore.hpp"
#include "resource/resourceManager.hpp"
#include "window/preferences.hpp"

#ifdef LYRALAB_USE_WEBVIEW
#include <QtWebView/QtWebView>
#endif
#include <QApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QStandardPaths>
#ifdef QT_WEBENGINECORE_LIB
#include <QWebEngineProfile>
#endif
#include <cstdlib>

int main(int argc, char **argv) {
  // Use Qt's default RHI backend from the first window, before WebEngine
  // can trigger a native surface change.
  qputenv("QT_WIDGETS_RHI", "1");
#ifdef LYRALAB_USE_WEBVIEW
  QtWebView::initialize();
#endif
  QApplication app(argc, argv);
  app.setOrganizationName(QStringLiteral("LyraLab"));
  app.setApplicationName(QStringLiteral("LyraLab"));
  app.setApplicationDisplayName(QStringLiteral("LyraLab"));
  app.setApplicationVersion(QStringLiteral(LYRALAB_VERSION));

  using namespace lyra::desktop;
#ifndef Q_OS_ANDROID
  LaunchServer launches;
  const auto user = QCryptographicHash::hash(QDir::homePath().toUtf8(),
                                             QCryptographicHash::Sha256);
  switch (launches.start(QStringLiteral("org.lyralab.desktop.") +
                         QString::fromLatin1(user.toHex()))) {
  case LaunchStatus::Forwarded:
    return EXIT_SUCCESS;
  case LaunchStatus::Failed:
    return EXIT_FAILURE;
  case LaunchStatus::Primary:
    break;
  }
#endif

  // Resolve application-specific storage before constructing any views.
  for (const auto location :
       {QStandardPaths::AppConfigLocation, QStandardPaths::AppLocalDataLocation,
        QStandardPaths::CacheLocation}) {
    const auto path = QStandardPaths::writableLocation(location);
    if (path.isEmpty() || !QDir().mkpath(path)) {
      qCritical() << "Unable to create application directory:" << path;
      return EXIT_FAILURE;
    }
  }

  const auto resourceDirectory =
      lyra::desktop::ResourceManagerImpl::defaultDirectory();
  if (resourceDirectory.isEmpty() || !QDir().mkpath(resourceDirectory)) {
    qCritical() << "Unable to create resource directory:" << resourceDirectory;
    return EXIT_FAILURE;
  }

  const auto memoryDirectory =
      lyra::desktop::MemoryStoreImpl::defaultDirectory();
  if (memoryDirectory.isEmpty() || !QDir().mkpath(memoryDirectory)) {
    qCritical() << "Unable to create memory directory:" << memoryDirectory;
    return EXIT_FAILURE;
  }

#ifdef QT_WEBENGINECORE_LIB
  // Start Chromium before the first window without creating a spare tab.
  QWebEngineProfile::defaultProfile();
#endif
  lyra::GlobalContext global{lyra::desktop::ResourceManager{resourceDirectory}};
  global.makePageWindow = [&global](PageType type) {
#ifndef LYRALAB_HAS_BROWSER
    if (type == PageType::Web)
      return std::unique_ptr<MainWindow>{};
#endif
    return std::make_unique<MainWindow>(global, type);
  };
  const auto id = global.windows.addWindow(
      global.makePageWindow(preferences().startupPage()));
  global.windows.activateWindow(id);
#ifndef Q_OS_ANDROID
  QObject::connect(&app, &QCoreApplication::aboutToQuit, &launches,
                   &QLocalServer::close);
  launches.onLaunch([&global, id] {
    if (global.windows.activateWindow(id))
      return true;
    const auto remaining = global.windows.windowIds();
    return !remaining.empty() &&
           global.windows.activateWindow(remaining.front());
  });
#endif
  return app.exec();
}

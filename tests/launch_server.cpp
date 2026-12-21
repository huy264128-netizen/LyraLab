#include "app/launchServer.hpp"

#include <QCoreApplication>
#include <QProcess>
#include <QTest>
#include <QUuid>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <ranges>

using namespace lyra::desktop;

namespace {
int fail(const char *message) {
  std::cerr << message << '\n';
  return EXIT_FAILURE;
}
} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  LaunchServer server;
  if (argc == 2)
    return server.start(app.arguments().at(1)) == LaunchStatus::Forwarded
               ? EXIT_SUCCESS
               : EXIT_FAILURE;

  const auto name = QUuid::createUuid().toString(QUuid::WithoutBraces);
  if (server.start(name) != LaunchStatus::Primary)
    return fail("Initial launch did not become primary");

  // Let a launch arrive before the main window is ready.
  std::array<QProcess, 8> launches;
  for (auto &process : launches)
    process.setProcessChannelMode(QProcess::ForwardedChannels);
  launches.front().start(app.applicationFilePath(), {name});
  if (!server.waitForNewConnection(5000))
    return fail("No launch received during startup");

  int activations = 0;
  server.onLaunch([&] {
    ++activations;
    return true;
  });
  if (activations != 1)
    return fail("Queued launch was not delivered exactly once");

  for (auto &process : launches | std::views::drop(1))
    process.start(app.applicationFilePath(), {name});
  const auto finished = [&] {
    return std::ranges::all_of(launches, [](const auto &process) {
      return process.state() == QProcess::NotRunning;
    });
  };
  if (!QTest::qWaitFor(finished, 10000) ||
      activations != static_cast<int>(launches.size()))
    return fail("Concurrent launches did not each activate the primary");
  for (const auto &process : launches)
    if (process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != EXIT_SUCCESS)
      return fail("Secondary process failed to forward launch");

  server.close();
  LaunchServer restarted;
  if (restarted.start(name) != LaunchStatus::Primary)
    return fail("Could not restart after closing the primary");
  return EXIT_SUCCESS;
}

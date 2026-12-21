#pragma once

#include <QLocalServer>
#include <functional>

namespace lyra::desktop {

enum class LaunchStatus { Primary, Forwarded, Failed };

class LaunchServer final : public QLocalServer {
public:
  LaunchStatus start(const QString &name);
  void onLaunch(std::function<bool()> activate);
};

} // namespace lyra::desktop

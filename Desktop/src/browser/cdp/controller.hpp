#pragma once

#include "channel.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <deque>
#include <memory>

namespace lyra::desktop::browser {

// One queue per tab. A job owns the slot until the entire operation (including
// intermediate protocol replies) finishes. Raw CDP requests remain multiplexed.
using WebAction = std::function<void(CdpGuard, CdpCallback)>;
struct WebControllerImpl {
  void enqueue(WebAction action, CdpGuard allowed, CdpCallback done);
  void cancel(std::string reason);
  void setPaused(bool value);
  bool paused() const;

private:
  struct Queue;
  std::shared_ptr<Queue> queue;
};
using WebController = maotl::reflectable<WebControllerImpl, "WebController">;
} // namespace lyra::desktop::browser

#include "cdp/controller.hpp"
#include <utility>

namespace lyra::desktop::browser {
struct WebControllerImpl::Queue : std::enable_shared_from_this<Queue> {
  struct Job {
    WebAction action;
    CdpGuard allowed;
    CdpCallback done;
  };
  std::deque<Job> jobs;
  bool running = false;
  bool pumping = false;
  bool paused = false;
  quint64 serial = 0;

  static void deliver(CdpCallback done, CdpResult result) {
    try {
      done(std::move(result));
    } catch (...) {
      qWarning("Web action callback failed");
    }
  }

  void pump() {
    if (pumping || running)
      return;
    const auto self = shared_from_this();
    pumping = true;
    while (!running && !jobs.empty()) {
      auto &job = jobs.front();
      auto action = std::move(job.action);
      const auto ticket = ++serial;
      running = true;
      auto valid = [weak = weak_from_this(), ticket, allowed = job.allowed] {
        auto q = weak.lock();
        return q && q->running && ticket == q->serial && !q->paused &&
               allowed();
      };
      auto finish = [weak = weak_from_this(), ticket](CdpResult result) {
        auto q = weak.lock();
        if (!q || !q->running || ticket != q->serial)
          return;
        auto done = std::move(q->jobs.front().done);
        q->jobs.pop_front();
        q->running = false;
        deliver(std::move(done), std::move(result));
        q->pump();
      };
      try {
        if (!valid())
          finish(std::unexpected(paused ? "User has control"
                                        : "Page access revoked"));
        else
          action(valid, finish);
      } catch (const std::exception &e) {
        finish(std::unexpected(e.what()));
      } catch (...) {
        finish(std::unexpected("Browser action failed"));
      }
    }
    pumping = false;
  }
};

void WebControllerImpl::enqueue(WebAction action, CdpGuard allowed,
                                CdpCallback done) {
  if (!queue)
    queue = std::make_shared<Queue>();
  queue->jobs.push_back(
      {std::move(action), std::move(allowed), std::move(done)});
  queue->pump();
}
void WebControllerImpl::cancel(std::string reason) {
  if (!queue)
    return;
  ++queue->serial;
  queue->running = false;
  auto jobs = std::exchange(queue->jobs, {});
  for (auto &job : jobs)
    Queue::deliver(std::move(job.done), std::unexpected(reason));
}
void WebControllerImpl::setPaused(bool value) {
  if (!queue)
    queue = std::make_shared<Queue>();
  queue->paused = value;
  if (value)
    cancel("User has control");
}
bool WebControllerImpl::paused() const { return queue && queue->paused; }
} // namespace lyra::desktop::browser

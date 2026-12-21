#pragma once

#include "tool_define.hpp"

#include <QMetaObject>
#include <QObject>
#include <memory>
#include <mutex>
#include <utility>

namespace lyra {

// Converts a tool callback into a signal delivered on this object's thread.
class ToolResultEmitter : public QObject {
  Q_OBJECT

public:
  explicit ToolResultEmitter(QObject *parent = nullptr)
      : QObject(parent), state(std::make_shared<State>()) {
    state->emitter = this;
  }

  ~ToolResultEmitter() override {
    std::lock_guard lock(state->mutex);
    state->emitter = nullptr;
  }

  ToolOutputCallback callback() const {
    return [state = state](desktop::ToolResult result) {
      std::lock_guard lock(state->mutex);
      if (auto *emitter = state->emitter) {
        QMetaObject::invokeMethod(
            emitter,
            [emitter, result = std::move(result)]() mutable {
              emit emitter->finished(std::move(result));
            },
            Qt::QueuedConnection);
      }
    };
  }

signals:
  void finished(lyra::desktop::ToolResult result);

private:
  struct State {
    std::mutex mutex;
    ToolResultEmitter *emitter = nullptr;
  };

  std::shared_ptr<State> state;
};

} // namespace lyra

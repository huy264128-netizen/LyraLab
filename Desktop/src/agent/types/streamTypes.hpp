#pragma once

#include "errorTypes.hpp"
#include "outputTypes.hpp"
#include "requestTypes.hpp"
#include <QObject>

namespace lyra::desktop {
// Connect signals before calling start(). Termination is emitted exactly once.
class LLMStream : public QObject {
  Q_OBJECT

public:
  using QObject::QObject;

public slots:
  virtual void start() = 0;
  virtual void cancel() = 0;
  virtual void appendInput(LLMInputItem item) = 0;
  virtual void finishInput() = 0;

signals:
  void textDelta(const std::string &delta);
  void reasoningDelta(ReasoningTextKind kind, const std::string &delta);
  void toolCallStarted(const ToolCall &call);
  void toolCallDelta(const std::string &callId, const std::string &delta);
  void toolCallFinished(const ToolCall &call);
  void usageUpdated(const TokenUsage &usage);
  void finished(const LLMOutput &output);
  void failed(const LLMError &error);
  void canceled();
};
} // namespace lyra::desktop

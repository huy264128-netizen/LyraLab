#pragma once

#include "agentState.hpp"
#include <QObject>

namespace lyra::desktop {

class AgentNotifications : public QObject {
  Q_OBJECT

public:
  using QObject::QObject;

signals:
  void stateChanged(AgentStateKind state);
  void historyChanged();
  void asyncTasksChanged();
  void textDelta(const std::string &text);
  void reasoningDelta(ReasoningTextKind kind, const std::string &text);
  void finished(const LLMOutput &output);
  void failed(const LLMError &error);
  void canceled();
};

} // namespace lyra::desktop

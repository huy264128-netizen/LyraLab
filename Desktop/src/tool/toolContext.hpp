#pragma once

#include "session/session.hpp"

#include <optional>
#include <string>

namespace lyra {

struct ToolContext {
  desktop::Agent &agent;
  desktop::AgentRound round{};
  QUuid messageId{};
  std::optional<std::string> taskId{};

  std::optional<desktop::MemoryAccess> runAccess{};
  desktop::MemoryAccess memoryAccess() const {
    if (runAccess)
      return *runAccess;
    return {sessionContext().workingDirectory, sessionContext().projectId,
            agentId().toString(QUuid::WithoutBraces).toStdString()};
  }

  QUuid agentId() const noexcept { return agent.agentId(); }
  session &currentSession() const noexcept { return agent.owningSession(); }
  QUuid sessionId() const noexcept { return currentSession().sessionId(); }
  SessionContext &sessionContext() const noexcept {
    return currentSession().context();
  }
  GlobalContext &global() const noexcept { return currentSession().global(); }
  desktop::ResourceManager &resources() const noexcept {
    return global().resources;
  }
  const desktop::MemoryView &memory() const noexcept {
    return global().dream.memory();
  }
};

} // namespace lyra

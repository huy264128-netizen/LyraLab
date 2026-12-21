#pragma once

#include "agent/agent.hpp"
#include "context/globalContext.hpp"
#include "dream/dreamWorkspace.hpp"
#include "resource/resourceReferences.hpp"
#include "tool/tool_define.hpp"

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace lyra {

class session;

struct SessionContext {
  std::string workingDirectory{};
  std::string projectId{};
  bool injectMemory = true;
  bool recordRuns = true;
  desktop::DreamWorkspace *dreamWorkspace = nullptr; // Borrowed for one batch.
};

class SessionImpl {
public:
  struct Init {
    session &facade;
    GlobalContext &global;
    std::vector<tool> mainTools;
    QUuid id;
    SessionContext context{};
  };

  explicit SessionImpl(Init init)
      : facadeRef(init.facade), globalCtx(init.global), identity(init.id),
        sessionCtx(std::move(init.context)) {
    if (identity.isNull())
      throw std::invalid_argument("Session ID cannot be null");
    createAgent(std::move(init.mainTools));
  }

  ~SessionImpl() {
    for (auto &agent : agentList)
      if (!agent->heldPageIds().empty())
        globalCtx.windows.releaseAll(*agent);
  }

  SessionImpl(const SessionImpl &) = delete;
  SessionImpl &operator=(const SessionImpl &) = delete;
  SessionImpl(SessionImpl &&) = delete;
  SessionImpl &operator=(SessionImpl &&) = delete;

  QUuid sessionId() const noexcept { return identity; }
  GlobalContext &global() noexcept { return globalCtx; }
  const GlobalContext &globalView() const noexcept { return globalCtx; }
  SessionContext &context() noexcept { return sessionCtx; }
  const SessionContext &contextView() const noexcept { return sessionCtx; }

  desktop::Agent &mainAgent() noexcept { return *agentList.front(); }
  const desktop::Agent &mainAgentView() const noexcept {
    return *agentList.front();
  }

  desktop::Agent &createAgent(std::vector<tool> tools) {
    auto &agent = agentList.emplace_back(std::make_unique<desktop::Agent>(
        desktop::AgentImpl::Init{facadeRef, std::move(tools)}));
    agent->wrapped_object().selfWrapper = agent.get();
    return *agent;
  }

  const std::vector<std::unique_ptr<desktop::Agent>> &agents() const noexcept {
    return agentList;
  }

  void retainRestoredResources(const std::vector<QUuid> &ids) {
    if (restoredResources)
      throw std::logic_error("Session has already retained restored resources");
    restoredResources =
        std::make_unique<desktop::ResourceReferences>(globalCtx.resources, ids);
  }

private:
  session &facadeRef;
  GlobalContext &globalCtx;
  const QUuid identity;
  SessionContext sessionCtx;
  std::unique_ptr<desktop::ResourceReferences> restoredResources;
  std::vector<std::unique_ptr<desktop::Agent>> agentList;
};

using ReflectedSession = maotl::reflectable<SessionImpl, "session">;

class session {
public:
  explicit session(GlobalContext &global, std::vector<tool> mainTools = {},
                   QUuid id = QUuid::createUuid(), SessionContext context = {})
      : reflected(SessionImpl::Init{*this, global, std::move(mainTools), id,
                                    std::move(context)}) {}

  session(const session &) = delete;
  session &operator=(const session &) = delete;
  session(session &&) = delete;
  session &operator=(session &&) = delete;

  QUuid sessionId() const noexcept { return reflected.sessionId(); }
  GlobalContext &global() noexcept { return reflected.global(); }
  const GlobalContext &global() const noexcept {
    return reflected.globalView();
  }
  SessionContext &context() noexcept { return reflected.context(); }
  const SessionContext &context() const noexcept {
    return reflected.contextView();
  }

  desktop::Agent &mainAgent() noexcept { return reflected.mainAgent(); }
  const desktop::Agent &mainAgent() const noexcept {
    return reflected.mainAgentView();
  }

  desktop::Agent &createAgent(std::vector<tool> tools) {
    return reflected.createAgent(std::move(tools));
  }

  const std::vector<std::unique_ptr<desktop::Agent>> &agents() const noexcept {
    return reflected.agents();
  }

  void retainRestoredResources(const std::vector<QUuid> &ids) {
    reflected.retainRestoredResources(ids);
  }

private:
  ReflectedSession reflected;
};

} // namespace lyra

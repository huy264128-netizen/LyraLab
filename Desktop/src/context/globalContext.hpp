#pragma once

#include "auth/authenticationManager.hpp"
#include "dream/dreamJob.hpp"
#include "resource/resourceManager.hpp"
#include "sessionManager.hpp"
#include "windowManager.hpp"
#include <QNetworkAccessManager>

#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace lyra {

struct GlobalContext {
  explicit GlobalContext(
      desktop::ResourceManager resourceManager = desktop::ResourceManager{},
      QString memoryDirectory = {},
      std::optional<std::uint64_t> recoveryRevision = std::nullopt)
      : resources(std::move(resourceManager)),
        dream(desktop::DreamJobImpl::Init{*this, std::move(memoryDirectory),
                                          recoveryRevision}) {}

  desktop::ResourceManager resources;
  // Requests and credential lookups may outlive individual chats.
  desktop::AuthenticationManager authentication{};
  QNetworkAccessManager network{};
  desktop::WindowManager windows{};
  // Destroy sessions while windows can still release their Agent holdings.
  desktop::SessionManager sessions{*this};
  // One executor for all sessions. Bind the model only when explicitly started.
  desktop::DreamJob dream;
  // Desktop supplies a window with one initial page when no open window
  // supports the requested type. The Agent runtime has no browser dependency.
  std::function<std::unique_ptr<desktop::Window>(desktop::PageType)>
      makePageWindow;

  void startDreaming(desktop::ModelSpec model);
  std::uint64_t rollbackMemory(std::uint64_t revision);
};

} // namespace lyra

#pragma once

#include "LyraLab/types.hpp"
#include <memory>
#include <optional>
#include <string>

namespace lyra::desktop {

// Opaque provider state. Its payload is for replay by the original protocol,
// endpoint and model only; it is not displayable content.
struct ProviderContext {
  std::string protocol;
  std::string provider;
  std::string model;
  std::string payload;
};

enum class ImageDetail { Auto, Low, High };

enum class CacheTTL { Default, Short, Long };

// Request-time prompt cache breakpoint hint (not persisted in chat history).
struct CacheControl {
  CacheTTL ttl = CacheTTL::Default;
};

// Provider-scoped remote file reference cached on ResourceInput after upload.
struct UploadedFile {
  std::string protocol;
  std::string provider;
  std::string fileId;
  std::string mimeType;
  std::string filename;
  std::optional<ImageDetail> detail;
};

// External remote URL resource (e.g. an https:// image or document).
struct RemoteResource {
  std::string url;
  std::string mimeType;
  std::optional<std::string> filename;
  std::optional<ImageDetail> detail;
};

// Local resource input with optional image detail and provider upload cache.
struct ResourceInput {
  std::shared_ptr<const types::resource> resource;
  std::optional<ImageDetail> detail;
  std::optional<UploadedFile> uploaded;
};

// Model refusal text preserved distinctly from ordinary assistant output.
struct RefusalContent {
  std::string text;
};

} // namespace lyra::desktop

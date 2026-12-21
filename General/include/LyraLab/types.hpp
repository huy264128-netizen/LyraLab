#pragma once

#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QIODevice>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace lyra::types {
class ResourceImpl {
public:
  struct Metadata {
    std::string filename;
    std::string mimeType;
  };

  // UTF-8 local file path, or an Android content URI.
  explicit ResourceImpl(std::string location, std::optional<Metadata> metadata);

  std::string name() const;
  std::string mimeType() const;
  std::optional<qint64> size() const;
  std::optional<std::filesystem::path> localFilePath() const;

  // Returns a new, independent read-only device. Throws on open failure.
  std::unique_ptr<QIODevice> open() const;

private:
  std::string location;
  std::optional<Metadata> metadata;
};

using ReflectedResource = maotl::reflectable<ResourceImpl, "resource">;

// Preserve the value API and its two-argument constructor while routing
// resource operations through MaoTL.
class resource {
public:
  using Metadata = ResourceImpl::Metadata;

  explicit resource(std::string location,
                    std::optional<Metadata> metadata = std::nullopt)
      : reflected(ResourceImpl(std::move(location), std::move(metadata))) {}

  std::string name() const { return reflected.name(); }
  std::string mimeType() const { return reflected.mimeType(); }
  std::optional<qint64> size() const { return reflected.size(); }
  std::optional<std::filesystem::path> localFilePath() const {
    return reflected.localFilePath();
  }
  std::unique_ptr<QIODevice> open() const { return reflected.open(); }

private:
  ReflectedResource reflected;
};
} // namespace lyra::types

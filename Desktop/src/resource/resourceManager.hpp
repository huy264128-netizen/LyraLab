#pragma once

#include "LyraLab/types.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QFuture>
#include <QString>
#include <QUuid>

namespace lyra::desktop {
class ResourceManagerImpl {
public:
  static QString defaultDirectory();

  explicit ResourceManagerImpl(QString directory = defaultDirectory());

  // The caller owns the initial persistent reference on successful import.
  QFuture<QUuid> importResource(const types::resource &source) const;
  types::resource getResource(const QUuid &id) const;
  // Recognizes a resource opened from this store without changing its count.
  std::optional<QUuid> resourceId(const types::resource &source) const;

  // These count persistent references, independently of resource object copies.
  void retain(const QUuid &id) const;
  void release(const QUuid &id) const;

private:
  QString directory;
};

using ResourceManager =
    maotl::reflectable<ResourceManagerImpl, "ResourceManager">;
} // namespace lyra::desktop

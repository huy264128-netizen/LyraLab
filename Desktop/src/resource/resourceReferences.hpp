#pragma once

#include "resourceManager.hpp"

#include <QDebug>
#include <exception>
#include <vector>

namespace lyra::desktop {

inline void releaseResourceReferences(const ResourceManager &resources,
                                      const std::vector<QUuid> &ids) noexcept {
  for (const auto &id : ids) {
    try {
      resources.release(id);
    } catch (const std::exception &error) {
      qWarning() << "Unable to release snapshot resource" << id << error.what();
    } catch (...) {
      qWarning() << "Unable to release snapshot resource" << id;
    }
  }
}

// Owns persistent references until transferred to a committed file or until
// a restored session is destroyed.
class ResourceReferences {
public:
  ResourceReferences(const ResourceManager &resources,
                     const std::vector<QUuid> &ids)
      : resources(resources) {
    retained.reserve(ids.size());
    try {
      for (const auto &id : ids) {
        this->resources.retain(id);
        retained.push_back(id);
      }
    } catch (...) {
      releaseResourceReferences(this->resources, retained);
      throw;
    }
  }

  ~ResourceReferences() { releaseResourceReferences(resources, retained); }

  ResourceReferences(const ResourceReferences &) = delete;
  ResourceReferences &operator=(const ResourceReferences &) = delete;

  void transferToFile() noexcept { retained.clear(); }

private:
  ResourceManager resources;
  std::vector<QUuid> retained;
};

} // namespace lyra::desktop

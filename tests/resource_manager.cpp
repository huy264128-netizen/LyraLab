#include "resource/resourceManager.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <atomic>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

using lyra::desktop::ResourceManager;
using lyra::types::resource;

namespace {
void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

void writeFile(const QString &path, const QByteArray &content) {
  QFile file(path);
  check(file.open(QIODevice::WriteOnly) &&
            file.write(content) == content.size(),
        "Unable to write test source");
}

QJsonObject metadata(const QString &path) {
  QFile file(path);
  check(file.open(QIODevice::ReadOnly), "Unable to open metadata");
  return QJsonDocument::fromJson(file.readAll()).object();
}

void exerciseReferences(const QString &store, const QUuid &id, bool retain) {
  std::atomic<bool> failed = false;
  ResourceManager sharedManager(store);
  std::vector<std::jthread> workers;
  for (int index = 0; index < 4; ++index) {
    workers.emplace_back([&, index, retain] {
      try {
        ResourceManager separateManager(store);
        const auto &manager = index % 2 == 0 ? sharedManager : separateManager;
        for (int operation = 0; operation < 5; ++operation) {
          if (retain)
            manager.retain(id);
          else
            manager.release(id);
        }
      } catch (...) {
        failed = true;
      }
    });
  }
  workers.clear(); // Join all workers before reading the metadata.
  check(!failed, "Concurrent reference operations failed");
}

void verifyCopyFallback(ResourceManager &manager, const QDir &store) {
#ifdef Q_OS_LINUX
  QTemporaryDir external(QStringLiteral("/dev/shm/lyralab-resource-XXXXXX"));
  if (!external.isValid()) {
    std::cout << "Cross-filesystem fallback skipped: /dev/shm is unavailable\n";
    return;
  }
  const auto sourcePath = external.filePath("fallback.txt");
  writeFile(sourcePath, "copy data");
  const auto probe = store.filePath("link-probe");
  std::error_code error;
  std::filesystem::create_hard_link(QFileInfo(sourcePath).filesystemFilePath(),
                                    QFileInfo(probe).filesystemFilePath(),
                                    error);
  if (!error) {
    QFile::remove(probe);
    return; // This host does not provide a distinct filesystem for the test.
  }
  const auto id =
      manager.importResource(resource(sourcePath.toStdString())).result();
  const auto idName = id.toString(QUuid::WithoutBraces);
  check(metadata(store.filePath(idName + ".json")).value("storage") == "copy",
        "Expected copy fallback");
  check(QFile::remove(sourcePath), "Unable to remove original copy source");
  check(manager.getResource(id).open()->readAll() == "copy data",
        "Copied resource is unreadable");
  manager.release(id);
  std::cout << "Cross-filesystem copy fallback verified\n";
#else
  Q_UNUSED(manager);
  Q_UNUSED(store);
#endif
}
} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  try {
    QTemporaryDir root;
    check(root.isValid(), "Temporary directory creation failed");
    const auto sourcePath = root.filePath("original.txt");
    writeFile(sourcePath, "original resource");
    const auto storePath = root.filePath("Resources");
    const QDir store(storePath);
    ResourceManager manager(storePath);
    const auto id =
        manager.importResource(resource(sourcePath.toStdString())).result();
    const auto idName = id.toString(QUuid::WithoutBraces);
    const auto dataPath = store.filePath(idName);
    const auto metadataPath = store.filePath(idName + ".json");

    auto record = metadata(metadataPath);
    check(record.value("filename") == "original.txt" &&
              record.value("type") == "text/plain" &&
              record.value("ref_count").toInteger() == 1,
          "Unexpected metadata");
    if (record.value("storage") == "hardlink") {
      check(std::filesystem::equivalent(
                QFileInfo(sourcePath).filesystemFilePath(),
                QFileInfo(dataPath).filesystemFilePath()),
            "Resource is not hard linked");
    } else {
      // Some platforms/filesystems disallow linking. Verify this is a real
      // fallback rather than an implementation that always copies.
      std::error_code error;
      const auto probe = store.filePath("link-probe");
      std::filesystem::create_hard_link(
          QFileInfo(sourcePath).filesystemFilePath(),
          QFileInfo(probe).filesystemFilePath(), error);
      check(static_cast<bool>(error) && record.value("storage") == "copy",
            "Expected hardlink when supported");
    }
    using GetResource =
        resource(const lyra::desktop::ResourceManagerImpl &, const QUuid &);
    static bool resourceHookCalled = false;
    check(ResourceManager::reflection_info.replace_method<GetResource>(
              "getResource",
              +[](const lyra::desktop::ResourceManagerImpl &impl,
                  const QUuid &resourceId) {
                resourceHookCalled = true;
                return impl.getResource(resourceId);
              }),
          "Unable to install resource manager hook");
    auto imported = manager.getResource(id);
    check(ResourceManager::reflection_info.restore_method<GetResource>(
              "getResource") &&
              resourceHookCalled,
          "Resource manager did not dispatch through its reflected alias");

    using Name = std::string(const lyra::types::ResourceImpl &);
    const auto &resourceInfo = lyra::types::ReflectedResource::reflection_info;
    check(resourceInfo.replace_method<Name>(
              "name",
              +[](const lyra::types::ResourceImpl &) -> std::string {
                return "hooked";
              }),
          "Unable to install resource name hook");
    const auto hookedName = imported.name();
    check(resourceInfo.restore_method<Name>("name") && hookedName == "hooked",
          "Resource value did not dispatch through its reflected member");
    check(imported.name() == "original.txt" &&
              imported.mimeType() == "text/plain" &&
              imported.open()->readAll() == "original resource",
          "Resource metadata override");
    check(QFile::remove(sourcePath), "Unable to remove original");
    check(imported.open()->readAll() == "original resource",
          "Resource did not survive removal of source");

    exerciseReferences(storePath, id, true);
    check(metadata(metadataPath).value("ref_count").toInteger() == 21,
          "Concurrent retains lost updates");
    exerciseReferences(storePath, id, false);
    check(metadata(metadataPath).value("ref_count").toInteger() == 1,
          "Concurrent releases lost updates");
    manager.release(id);
    check(!QFileInfo::exists(dataPath) && !QFileInfo::exists(metadataPath),
          "Last reference did not remove both files");
    bool missing = false;
    try {
      manager.getResource(id);
    } catch (const std::exception &) {
      missing = true;
    }
    check(missing, "Deleted resource remained accessible");

    verifyCopyFallback(manager, store);

    // Invalid metadata should not be overwritten by a reference update.
    const auto badId = QUuid::createUuid();
    const auto badPath =
        store.filePath(badId.toString(QUuid::WithoutBraces) + ".json");
    writeFile(badPath, "{}");
    bool rejected = false;
    try {
      manager.retain(badId);
    } catch (const std::exception &) {
      rejected = true;
    }
    check(rejected && metadata(badPath).isEmpty(), "Invalid metadata accepted");
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

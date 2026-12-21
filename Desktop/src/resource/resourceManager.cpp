#include "resourceManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QPromise>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <filesystem>
#include <limits>
#include <stdexcept>

namespace lyra::desktop {
namespace {
struct ResourcePaths {
  QString data;
  QString metadata;
};

struct StoredMetadata {
  types::resource::Metadata resource;
  qint64 refCount;
  QString storage;
};

[[noreturn]] void fail(const QString &message) {
  throw std::runtime_error(message.toStdString());
}

// A file lock coordinates independent manager instances, threads and processes.
class StoreLock {
public:
  explicit StoreLock(const QDir &directory)
      : lock(directory.filePath(QStringLiteral(".resources.lock"))) {
    // Never expire a live process's lock during a large import.
    lock.setStaleLockTime(0);
    if (!lock.tryLock(30000))
      fail(QStringLiteral("Unable to lock resource store: ") +
           directory.absolutePath());
  }

private:
  QLockFile lock;
};

ResourcePaths pathsFor(const QDir &directory, const QUuid &id) {
  if (id.isNull())
    throw std::invalid_argument("Resource ID cannot be null");
  const auto name = id.toString(QUuid::WithoutBraces);
  return {directory.filePath(name),
          directory.filePath(name + QStringLiteral(".json"))};
}

StoredMetadata readMetadata(const ResourcePaths &paths) {
  QFile file(paths.metadata);
  if (!file.open(QIODevice::ReadOnly))
    fail(QStringLiteral("Unable to read resource metadata: ") +
         file.errorString());
  QJsonParseError error;
  const auto document = QJsonDocument::fromJson(file.readAll(), &error);
  const auto object = document.object();
  const auto filename = object.value("filename").toString();
  const auto mime = object.value("type").toString();
  const auto storage = object.value("storage").toString();
  const auto count = object.value("ref_count").toInteger(-1);
  if (error.error != QJsonParseError::NoError || !document.isObject() ||
      filename.isEmpty() || mime.isEmpty() || count < 0 ||
      (storage != "hardlink" && storage != "copy"))
    fail(QStringLiteral("Invalid resource metadata: ") + paths.metadata);
  return {{filename.toStdString(), mime.toStdString()}, count, storage};
}

void writeMetadata(const ResourcePaths &paths, const StoredMetadata &metadata) {
  const QJsonObject object{
      {"filename", QString::fromUtf8(metadata.resource.filename)},
      {"type", QString::fromUtf8(metadata.resource.mimeType)},
      {"ref_count", metadata.refCount},
      {"storage", metadata.storage}};
  const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Indented);
  QSaveFile file(paths.metadata);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit())
    fail(QStringLiteral("Unable to write resource metadata: ") +
         file.errorString());
}

void requireLive(const ResourcePaths &paths, const StoredMetadata &metadata) {
  if (metadata.refCount <= 0 || !QFileInfo(paths.data).isFile())
    fail(QStringLiteral("Resource is no longer available: ") + paths.data);
}

void removeIfPresent(const QString &path) {
  if (QFileInfo::exists(path) && !QFile::remove(path))
    fail(QStringLiteral("Unable to remove resource file: ") + path);
}

// The zero-count metadata is retained until data removal succeeds, so a failed
// deletion can be retried without decrementing a second time.
void removeUnreferenced(const ResourcePaths &paths) {
  removeIfPresent(paths.data);
  removeIfPresent(paths.metadata);
}

QString storeData(const types::resource &source, const QString &destination) {
  if (const auto local = source.localFilePath()) {
    std::error_code error;
    std::filesystem::create_hard_link(
        *local, QFileInfo(destination).filesystemFilePath(), error);
    if (!error)
      return QStringLiteral("hardlink");
  }

  auto input = source.open();
  QSaveFile output(destination);
  if (!output.open(QIODevice::WriteOnly))
    fail(QStringLiteral("Unable to open resource destination: ") +
         output.errorString());

  QByteArray buffer(64 * 1024, Qt::Uninitialized);
  for (;;) {
    const auto size = input->read(buffer.data(), buffer.size());
    if (size == 0 && input->atEnd())
      break;
    if (size <= 0)
      fail(QStringLiteral("Unable to read resource: ") + input->errorString());
    if (output.write(buffer.constData(), size) != size)
      fail(QStringLiteral("Unable to copy resource: ") + output.errorString());
  }
  if (!output.commit())
    fail(QStringLiteral("Unable to commit resource: ") + output.errorString());
  return QStringLiteral("copy");
}

QUuid importInto(const QDir &directory, const types::resource &source) {
  StoredMetadata metadata{{source.name(), source.mimeType()}, 1, {}};
  if (metadata.resource.filename.empty() || metadata.resource.mimeType.empty())
    throw std::invalid_argument("Resource must have a filename and MIME type");

  StoreLock lock(directory);
  QUuid id;
  ResourcePaths paths;
  do {
    id = QUuid::createUuid();
    paths = pathsFor(directory, id);
  } while (QFileInfo::exists(paths.data) || QFileInfo::exists(paths.metadata));

  metadata.storage = storeData(source, paths.data);
  try {
    writeMetadata(paths, metadata);
  } catch (...) {
    removeIfPresent(paths.data);
    throw;
  }
  return id;
}
} // namespace

QString ResourceManagerImpl::defaultDirectory() {
  const auto root =
      QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  if (root.isEmpty())
    return {};
  return QDir(root).filePath(QStringLiteral("Resources"));
}

ResourceManagerImpl::ResourceManagerImpl(QString directory) {
  if (directory.isEmpty() || !QDir().mkpath(directory))
    fail(QStringLiteral("Unable to create resource directory: ") + directory);
  this->directory = QDir(directory).absolutePath();
}

QFuture<QUuid>
ResourceManagerImpl::importResource(const types::resource &source) const {
  QPromise<QUuid> promise;
  promise.start();
  auto future = promise.future();
  QThreadPool::globalInstance()->start(
      [directory = directory, source = source,
       promise = std::move(promise)]() mutable {
        try {
          if (!promise.isCanceled()) {
            const auto id = importInto(QDir(directory), source);
            if (!promise.addResult(id))
              ResourceManager(directory).release(id);
          }
        } catch (...) {
          promise.setException(std::current_exception());
        }
        promise.finish();
      });
  return future;
}

types::resource ResourceManagerImpl::getResource(const QUuid &id) const {
  const QDir store(directory);
  StoreLock lock(store);
  const auto paths = pathsFor(store, id);
  const auto metadata = readMetadata(paths);
  requireLive(paths, metadata);
  return types::resource(paths.data.toStdString(), metadata.resource);
}

std::optional<QUuid>
ResourceManagerImpl::resourceId(const types::resource &source) const {
  const QDir store(directory);
  StoreLock lock(store);
  const auto path = source.localFilePath();
  if (!path)
    return std::nullopt;

  const QFileInfo info(*path);
  const auto name = info.fileName();
  const QUuid id(name);
  if (id.isNull() || id.toString(QUuid::WithoutBraces) != name ||
      info.canonicalPath() != store.canonicalPath())
    return std::nullopt;

  const auto paths = pathsFor(store, id);
  const auto metadata = readMetadata(paths);
  requireLive(paths, metadata);
  return id;
}

void ResourceManagerImpl::retain(const QUuid &id) const {
  const QDir store(directory);
  StoreLock lock(store);
  const auto paths = pathsFor(store, id);
  auto metadata = readMetadata(paths);
  requireLive(paths, metadata);
  if (metadata.refCount == std::numeric_limits<qint64>::max())
    throw std::overflow_error("Resource reference count overflow");
  ++metadata.refCount;
  writeMetadata(paths, metadata);
}

void ResourceManagerImpl::release(const QUuid &id) const {
  const QDir store(directory);
  StoreLock lock(store);
  const auto paths = pathsFor(store, id);
  auto metadata = readMetadata(paths);
  if (metadata.refCount > 0) {
    --metadata.refCount;
    writeMetadata(paths, metadata);
  }
  if (metadata.refCount == 0)
    removeUnreferenced(paths);
}
} // namespace lyra::desktop

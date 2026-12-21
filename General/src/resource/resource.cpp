#include "LyraLab/types.hpp"

#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <stdexcept>
#include <utility>

namespace lyra::types {
namespace {
bool isContentUri(const QString &location) {
#ifdef Q_OS_ANDROID
  return location.startsWith(QStringLiteral("content://"));
#else
  return false;
#endif
}
} // namespace

ResourceImpl::ResourceImpl(std::string location,
                           std::optional<Metadata> metadata)
    : location(std::move(location)), metadata(std::move(metadata)) {
  const auto path = QString::fromUtf8(this->location);
  if (path.isEmpty() || path.contains(QChar::Null))
    throw std::invalid_argument("Invalid resource location");
  if (!isContentUri(path))
    this->location = QFileInfo(path).absoluteFilePath().toStdString();
}

std::string ResourceImpl::name() const {
  if (metadata)
    return metadata->filename;
  return QFileInfo(QString::fromUtf8(location)).fileName().toStdString();
}

std::string ResourceImpl::mimeType() const {
  if (metadata)
    return metadata->mimeType;
  auto device = open();
  return QMimeDatabase()
      .mimeTypeForFileNameAndData(QString::fromUtf8(name()), device.get())
      .name()
      .toStdString();
}

std::optional<qint64> ResourceImpl::size() const {
  auto device = open();
  if (device->isSequential() || device->size() < 0)
    return std::nullopt;
  return device->size();
}

std::optional<std::filesystem::path> ResourceImpl::localFilePath() const {
  const auto path = QString::fromUtf8(location);
  if (isContentUri(path))
    return std::nullopt;
  const QFileInfo info(path);
  if (!info.isFile())
    return std::nullopt;
  const auto canonical = info.canonicalFilePath();
  if (canonical.isEmpty())
    return std::nullopt;
  return QFileInfo(canonical).filesystemFilePath();
}

std::unique_ptr<QIODevice> ResourceImpl::open() const {
  const auto path = QString::fromUtf8(location);
  if (!isContentUri(path) && !QFileInfo(path).isFile())
    throw std::runtime_error("Resource is not a regular file: " + location);

  auto file = std::make_unique<QFile>(path);
  if (!file->open(QIODevice::ReadOnly))
    throw std::runtime_error(file->errorString().toStdString());
  return file;
}
} // namespace lyra::types

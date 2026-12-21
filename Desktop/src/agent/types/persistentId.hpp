#pragma once

#include <QUuid>
#include <stdexcept>

namespace lyra::desktop {

inline QString uuidString(const QUuid &id) {
  if (id.isNull())
    throw std::invalid_argument("Persistent UUID cannot be null");
  return id.toString(QUuid::WithoutBraces);
}

inline QUuid parseUuid(const QString &value) {
  const QUuid id(value);
  if (value != uuidString(id))
    throw std::invalid_argument("Invalid persistent UUID");
  return id;
}

} // namespace lyra::desktop

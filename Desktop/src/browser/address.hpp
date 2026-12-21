#pragma once

#include <QUrl>

namespace lyra::desktop::browser {

inline bool isWebAddress(const QUrl &url) {
  return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty() &&
         (url.scheme() == QStringLiteral("https") ||
          url.scheme() == QStringLiteral("http"));
}

// Never infer a local file, an executable scheme or a search from user input.
inline QUrl addressUrl(QString text) {
  text = text.trimmed();
  if (text.isEmpty())
    return {};
  if (!text.contains(QStringLiteral("://")))
    text.prepend(QStringLiteral("https://"));
  const QUrl url(text);
  return isWebAddress(url) ? url : QUrl{};
}

// Search is explicit and UI-only. Protocol tools always require a URL.
inline QUrl userAddress(QString text) {
  text = text.trimmed();
  if (!text.startsWith('?'))
    return addressUrl(text);
  text = text.mid(1).trimmed();
  if (text.isEmpty())
    return {};
  return QUrl::fromEncoded("https://duckduckgo.com/?q=" +
                           QUrl::toPercentEncoding(text));
}
} // namespace lyra::desktop::browser

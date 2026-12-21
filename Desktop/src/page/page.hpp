#pragma once

#include "pageTypes.hpp"
#include <QImage>
#include <QUrl>
#include <QWidget>
#include <bit>
#include <functional>

namespace lyra::desktop {

// The identity belongs to the view, independent of its tab index or window.
class Page : public QWidget {
  Q_OBJECT
public:
  PageId pageId() const noexcept { return id; }
  virtual PageType pageType() const noexcept = 0;
  QString pageTitle() const;
  PageUriMode pageUriMode() const noexcept { return uriMode; }
  QUrl pageUri() const { return uri; }
  // The browser still navigates with the full URL. Keep codes and token
  // hints out of the address bar, tab previews and Agent tools.
  void markAuthorization() { authorization = true; }
  bool isAuthorization() const { return authorization; }
  QUrl displayUri() const {
    return authorization ? uri.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment)
                         : uri;
  }
  const QImage &thumbnail() const { return preview; }
  bool requestPageUri(const QUrl &value);

signals:
  void pageUriChanged();
  void thumbnailChanged();

protected:
  // Backend updates (e.g. redirects) do not initiate another navigation.
  void updatePageUri(const QUrl &value);
  // Native surfaces may complete asynchronously on the GUI thread.
  using ThumbnailCallback = std::function<void(QImage)>;
  virtual void renderThumbnail(QSize target, ThumbnailCallback done);
  virtual bool applyPageUri(const QUrl &value);

private:
  friend struct WindowElements;
  friend class Window;
  virtual bool canClose() { return true; }
  void captureThumbnail();
  virtual void onClosing() {}
  template <PageType> friend class TypedPage;
  Page(QWidget *parent, PageUriMode mode);

  const PageId id;
  const PageUriMode uriMode;
  bool authorization = false;
  QUrl uri;
  QImage preview;
  quint64 captureId = 0;
};

template <PageType Type> class TypedPage : public Page {
public:
  static_assert(std::has_single_bit(static_cast<std::uint32_t>(Type)));
  static constexpr PageType type = Type;
  PageType pageType() const noexcept final { return type; }

protected:
  explicit TypedPage(QWidget *parent = nullptr,
                     PageUriMode mode = PageUriMode::Hidden)
      : Page(parent, mode) {}
};

} // namespace lyra::desktop

#include "page.hpp"
#include <QPointer>

namespace lyra::desktop {
namespace {
// All QWidget construction is confined to the GUI thread.
PageId nextPageId = 1;
} // namespace

Page::Page(QWidget *parent, PageUriMode mode)
    : QWidget(parent), id(nextPageId++), uriMode(mode) {}

QString Page::pageTitle() const {
  auto title = windowTitle();
  if (title.isEmpty() && uriMode != PageUriMode::Hidden)
    title = uri.host();
  return title.isEmpty() ? tr("New tab") : title;
}

void Page::captureThumbnail() {
  if (authorization || !isVisible() || size().isEmpty())
    return;
  const auto target = size().boundedTo({512, 512});
  const auto bounds = size().scaled(target, Qt::KeepAspectRatio);
  if (bounds.isEmpty())
    return;
  renderThumbnail(bounds, [self = QPointer(this), request = ++captureId,
                           bounds](QImage image) {
    if (!self || request != self->captureId)
      return;
    if (!image.isNull() && image.size() != bounds)
      image =
          image.scaled(bounds, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (!image.isNull())
      image.setDevicePixelRatio(1);
    self->preview = std::move(image);
    emit self->thumbnailChanged();
  });
}

void Page::renderThumbnail(QSize, ThumbnailCallback done) {
  done(grab().toImage());
}

bool Page::requestPageUri(const QUrl &value) {
  return uriMode == PageUriMode::Editable && value.isValid() &&
         applyPageUri(value);
}

bool Page::applyPageUri(const QUrl &value) {
  updatePageUri(value);
  return true;
}

void Page::updatePageUri(const QUrl &value) {
  if (uri == value)
    return;
  uri = value;
  emit pageUriChanged();
}

} // namespace lyra::desktop

#pragma once

#include <QPainter>
#include <QPainterPath>

namespace lyra::desktop {

// Share the same crop for hover previews and mobile cards. Preserve the top
// of tall web viewports so the first visible line remains identifiable.
inline void paintThumbnail(QPainter &p, const QRect &body, const QImage &image,
                           bool alignTop) {
  if (image.isNull() || body.isEmpty())
    return;
  QRectF area(QPointF{},
              QSizeF(body.size()).scaled(image.size(), Qt::KeepAspectRatio));
  area.moveCenter(QRectF(image.rect()).center());
  if (alignTop)
    area.moveTop(0);
  QPainterPath mask;
  mask.addRoundedRect(body, 7, 7);
  p.save();
  p.setClipPath(mask, Qt::IntersectClip);
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  p.drawImage(body, image, area);
  p.restore();
}

} // namespace lyra::desktop

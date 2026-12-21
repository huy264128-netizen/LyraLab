#include "tabPreview.hpp"
#include "thumbnail.hpp"
#include <QGuiApplication>
#include <QScreen>

namespace lyra::desktop {
TabPreview::TabPreview(QWidget *parent)
    : QWidget(parent, Qt::ToolTip | Qt::WindowTransparentForInput |
                          Qt::WindowDoesNotAcceptFocus) {
  setObjectName("tabPreview");
  setAttribute(Qt::WA_ShowWithoutActivating);
  setAttribute(Qt::WA_TranslucentBackground);
}

void TabPreview::showFor(Page *page, QRect rect, bool side) {
  source = page;
  anchor = rect;
  auto *display = QGuiApplication::screenAt(anchor.center());
  const QRect bounds = (display ? display : parentWidget()->screen())
                           ->availableGeometry()
                           .adjusted(4, 4, -4, -4);
  const auto &image = page->thumbnail();
  const int previewWidth = qMin(284, bounds.width());
  const int imageHeight =
      qMin(196, qRound((previewWidth - 18) * double(image.height()) /
                       image.width()));
  const int line = fontMetrics().height();
  const int header = page->pageUriMode() == PageUriMode::Hidden ||
                             page->pageUri().host().isEmpty()
                         ? line
                         : 2 * line + 3;
  resize(previewWidth, qMin(bounds.height(), header + 28 + imageHeight));
  int x = anchor.left(), y = anchor.top();
  if (side) {
    x = anchor.right() + 8;
    if (x + width() > bounds.right())
      x = anchor.left() - width() - 8;
  } else {
    y = anchor.bottom() + 8;
    if (y + height() > bounds.bottom())
      y = anchor.top() - height() - 8;
  }
  move(qBound(bounds.left(), x, bounds.right() - width() + 1),
       qBound(bounds.top(), y, bounds.bottom() - height() + 1));
  show();
}

void TabPreview::paintEvent(QPaintEvent *) {
  if (!source)
    return;
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(palette().mid().color());
  p.setBrush(palette().base());
  p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 12, 12);

  const auto host = source->pageUriMode() == PageUriMode::Hidden
                        ? QString{}
                        : source->pageUri().host();
  const int line = fontMetrics().height();
  QRect label(14, 10, width() - 28, line);
  auto bold = font();
  bold.setBold(true);
  p.setFont(bold);
  p.setPen(palette().text().color());
  p.drawText(label, Qt::AlignVCenter | Qt::TextSingleLine,
             p.fontMetrics().elidedText(source->pageTitle(), Qt::ElideRight,
                                        label.width()));
  if (!host.isEmpty()) {
    label.translate(0, line + 3);
    p.setFont(font());
    p.setPen(palette().color(QPalette::PlaceholderText));
    p.drawText(label, Qt::AlignVCenter | Qt::TextSingleLine,
               fontMetrics().elidedText(host, Qt::ElideMiddle, label.width()));
  }
  QRect body = rect().adjusted(9, label.bottom() + 10, -9, -9);
  paintThumbnail(p, body, source->thumbnail(), !host.isEmpty());
}
} // namespace lyra::desktop

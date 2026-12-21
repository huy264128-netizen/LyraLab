#include "pageButton.hpp"
#include "layout.hpp"
#include "thumbnail.hpp"
#include <QEvent>
#include <QHBoxLayout>
#include <QToolButton>

namespace lyra::desktop {
namespace {
constexpr int rowHeight = 40;
constexpr int cardHeader = 44;
constexpr int cardInset = 8;
constexpr int previewHeight = 100;
constexpr int iconExtent = 18;
constexpr int iconLeft = 12;
constexpr int titleLeft = iconLeft + iconExtent + 8;
} // namespace

PageButton::PageButton(Page *page, QWidget *parent)
    : QAbstractButton(parent), source(page), closePage(new QToolButton(this)) {
  connect(page, &Page::thumbnailChanged, this, [this] { update(); });
  setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  setCursor(Qt::PointingHandCursor);
  setAttribute(Qt::WA_Hover);
  closePage->setObjectName("closePage");
  closePage->setAutoRaise(true);
  closePage->setIconSize({20, 20});
  closePage->setIcon(symbolIcon(Symbol::Close));
  closePage->setStyleSheet(R"(
    QToolButton { border: none; border-radius: 12px; margin: 8px 10px; }
    QToolButton:hover, QToolButton:focus { background: palette(midlight); }
  )");
  auto *line = new QHBoxLayout(this);
  line->setContentsMargins(0, 0, 0, 0);
  line->addWidget(closePage, 0, Qt::AlignRight | Qt::AlignTop);
}

bool PageButton::event(QEvent *event) {
  if (event->type() == QEvent::Enter || event->type() == QEvent::Leave)
    closePage->setVisible(showCard());
  return QAbstractButton::event(event);
}

void PageButton::sync(const Page &page, bool selected, bool grid) {
  card = grid;
  active = selected;
  closePage->setFixedSize(44, card ? cardHeader : rowHeight);
  closePage->setVisible(showCard());
  host = page.pageUriMode() == PageUriMode::Hidden ? QString{}
                                                   : page.pageUri().host();
  setText(page.pageTitle());
  setToolTip(text());
  setAccessibleName(text());
  updateGeometry();
  update();
}

QSize PageButton::sizeHint() const {
  return {160, card ? cardHeader + previewHeight + cardInset : rowHeight};
}

void PageButton::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const bool dark = palette().window().color().lightness() < 128;
  const QColor accent(dark ? "#a9b8ff" : "#4256c6");
  QColor tint = accent;
  tint.setAlpha(active ? 34 : 17);
  if (showCard()) {
    p.setPen(active || hasFocus() ? QPen(accent, active ? 2 : 1) : Qt::NoPen);
    p.setBrush(active || underMouse() ? QBrush(tint) : palette().base());
    p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 10, 10);
  }

  const int header = card ? cardHeader : rowHeight;
  icon().paint(&p, iconLeft, (header - iconExtent) / 2, iconExtent, iconExtent);
  p.setPen(palette().windowText().color());
  auto title = font();
  title.setBold(active);
  if (!showCard() && hasFocus())
    title.setUnderline(true);
  p.setFont(title);
  const int right = showCard() ? closePage->width() : iconLeft;
  QRect label(titleLeft, 0, qMax(0, width() - titleLeft - right), header);
  p.drawText(label, Qt::AlignVCenter | Qt::TextSingleLine,
             p.fontMetrics().elidedText(text(), Qt::ElideRight, label.width()));
  if (!card)
    return;

  QRect body = rect().adjusted(cardInset, header, -cardInset, -cardInset);
  p.setPen(Qt::NoPen);
  p.setBrush(tint);
  p.drawRoundedRect(body, 7, 7);
  if (source && !source->thumbnail().isNull()) {
    paintThumbnail(p, body, source->thumbnail(), !host.isEmpty());
    return;
  }
  if (host.isEmpty()) {
    icon().paint(&p, body.center().x() - 18, body.center().y() - 18, 36, 36);
    return;
  }
  title.setPixelSize(32);
  title.setBold(true);
  p.setFont(title);
  p.setPen(accent);
  p.drawText(body.adjusted(0, 0, 0, -22), Qt::AlignCenter,
             host.left(1).toUpper());
  p.setFont(font());
  p.drawText(
      body.adjusted(0, 0, 0, -14), Qt::AlignHCenter | Qt::AlignBottom,
      p.fontMetrics().elidedText(host, Qt::ElideMiddle, body.width() - 12));
}
} // namespace lyra::desktop

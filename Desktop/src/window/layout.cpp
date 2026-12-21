#include "layout.hpp"
#include <QApplication>
#include <QPainter>
#include <QPalette>

namespace lyra::desktop {

QString layoutName(WindowLayout mode) {
  switch (mode) {
  case WindowLayout::Horizontal:
    return QObject::tr("Horizontal");
  case WindowLayout::Vertical:
    return QObject::tr("Vertical");
  case WindowLayout::Mobile:
    return QObject::tr("Mobile");
  case WindowLayout::LargeMobile:
    return QObject::tr("Large mobile");
  }
  return {};
}

QIcon layoutIcon(WindowLayout mode) {
  QPixmap image(144, 96);
  image.fill(Qt::transparent);
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  p.scale(2, 2);
  const bool phone = mode == WindowLayout::Mobile;
  const int x = phone ? 22 : 2, w = 72 - 2 * x;
  p.setPen(QPen(QColor("#7081ad"), 1.5));
  p.setBrush(QColor("#f6f8ff"));
  p.drawRoundedRect(x, 2, w, 44, 5, 5);
  p.setPen(Qt::NoPen);
  p.setBrush(QColor("#5367dc"));
  if (mode == WindowLayout::Vertical) {
    for (int y : {7, 14, 21}) {
      p.drawRoundedRect(6, y, 15, 5, 2, 2);
      p.setBrush(QColor("#c4cff4"));
    }
    p.drawRoundedRect(25, 7, 40, 5, 2, 2);
  } else if (mode == WindowLayout::Horizontal) {
    for (int left : {6, 25, 44}) {
      p.drawRoundedRect(left, 7, 17, 5, 2, 2);
      p.setBrush(QColor("#c4cff4"));
    }
    p.drawRoundedRect(6, 14, 59, 4, 2, 2);
  } else {
    int y = phone ? 36 : 7;
    p.drawRoundedRect(x + w - 10, y, 6, 6, 2, 2);
    p.setBrush(QColor("#c4cff4"));
    p.drawRoundedRect(x + 4, y, w - 16, 6, 2, 2);
  }
  p.end();
  return QIcon(image);
}

QIcon symbolIcon(Symbol symbol) {
  QPixmap image(72, 72);
  image.fill(Qt::transparent);
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  p.scale(3, 3);
  p.setPen(QPen(QApplication::palette().color(QPalette::WindowText), 1.8,
                Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  switch (symbol) {
  case Symbol::Back:
  case Symbol::Forward:
    if (symbol == Symbol::Forward) {
      p.translate(24, 0);
      p.scale(-1, 1);
    }
    p.drawPolyline(QPolygon{{11, 5}, {4, 12}, {11, 19}});
    p.drawLine(4, 12, 20, 12);
    break;
  case Symbol::Reload:
    p.drawArc(QRect(4, 4, 16, 16), 85 * 16, 295 * 16);
    p.drawPolyline(QPolygon{{8, 1}, {13, 4}, {10, 9}});
    break;
  case Symbol::Stop:
  case Symbol::Close:
    p.drawLine(6, 6, 18, 18);
    p.drawLine(6, 18, 18, 6);
    break;
  case Symbol::Send:
    p.setPen(QPen(QApplication::palette().color(QPalette::Base), 2.2,
                  Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(QPolygon{{5, 11}, {12, 4}, {19, 11}});
    p.drawLine(12, 4, 12, 20);
    break;
  case Symbol::Tools:
    p.drawLine(3, 7, 6, 7);
    p.drawEllipse(6, 5, 4, 4);
    p.drawLine(10, 7, 21, 7);
    p.drawLine(3, 17, 14, 17);
    p.drawEllipse(14, 15, 4, 4);
    p.drawLine(18, 17, 21, 17);
    break;
  case Symbol::Add:
    p.drawLine(4, 12, 20, 12);
    p.drawLine(12, 4, 12, 20);
    break;
  case Symbol::ChevronDown:
    p.drawPolyline(QPolygon{{6, 9}, {12, 15}, {18, 9}});
    break;
  case Symbol::Menu:
    for (int y : {6, 12, 18})
      p.drawLine(4, y, 20, y);
    break;
  case Symbol::Chat:
    p.drawRoundedRect(3, 4, 18, 14, 4, 4);
    p.drawLine(9, 18, 6, 21);
    p.drawLine(8, 11, 16, 11);
    break;
  case Symbol::Web:
    p.drawEllipse(3, 3, 18, 18);
    p.drawEllipse(8, 3, 8, 18);
    p.drawLine(3, 12, 21, 12);
    break;
  }
  p.end();
  return QIcon(image);
}
} // namespace lyra::desktop

namespace lyra::desktop {
QString officePageName(PageType type) {
  switch (type) {
  case PageType::Word:
    return QObject::tr("Word document");
  case PageType::Spreadsheet:
    return QObject::tr("Spreadsheet");
  case PageType::Presentation:
    return QObject::tr("Presentation");
  case PageType::Pdf:
    return QObject::tr("PDF");

  default:
    return {};
  }
}
QIcon pageIcon(PageType type) {
  QString label;
  QColor color;
  switch (type) {
  case PageType::Settings:
    return symbolIcon(Symbol::Tools);
  case PageType::Start:
    label = "L";
    color = QColor("#5367dc");
    break;
  case PageType::Chat:
    return symbolIcon(Symbol::Chat);
  case PageType::Web:
    return symbolIcon(Symbol::Web);
  case PageType::Word:
    label = "W";
    color = QColor("#3064b5");
    break;
  case PageType::Spreadsheet:
    label = "X";
    color = QColor("#207950");
    break;
  case PageType::Presentation:
    label = "P";
    color = QColor("#b95127");
    break;
  case PageType::Pdf:
    label = "PDF";
    color = QColor("#b93140");
    break;
  }
  QPixmap pixmap(64, 64);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(color);
  painter.drawRoundedRect(3, 3, 58, 58, 9, 9);
  auto font = painter.font();
  font.setBold(true);
  font.setPixelSize(label.size() > 1 ? 21 : 40);
  painter.setFont(font);
  painter.setPen(Qt::white);
  painter.drawText(pixmap.rect(), Qt::AlignCenter, label);
  painter.end();
  return QIcon(pixmap);
}
} // namespace lyra::desktop

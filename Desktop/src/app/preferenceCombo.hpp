#pragma once
#include <QComboBox>
#include <QPainter>
#include <QWheelEvent>

namespace lyra::desktop {
class PreferenceCombo final : public QComboBox {
public:
  using QComboBox::QComboBox;

private:
  void paintEvent(QPaintEvent *event) override {
    QComboBox::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(width() - 17, height() / 2);
    p.setPen(QPen(palette().text(), 1.6, Qt::SolidLine, Qt::RoundCap,
                  Qt::RoundJoin));
    p.drawPolyline(QPolygon{{-4, -2}, {0, 2}, {4, -2}});
  }

  // Scrolling the settings page must not silently change a preference.
  void wheelEvent(QWheelEvent *event) override { event->ignore(); }
};

} // namespace lyra::desktop

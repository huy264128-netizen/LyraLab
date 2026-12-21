#pragma once

#include "page/page.hpp"
#include <QPointer>

namespace lyra::desktop {

// A non-interactive tooltip. The page owns the only cached image.
class TabPreview final : public QWidget {
public:
  explicit TabPreview(QWidget *parent);
  void showFor(Page *page, QRect anchor, bool side);
  bool anchorContains(QPoint global) const { return anchor.contains(global); }

private:
  void paintEvent(QPaintEvent *) override;
  QPointer<Page> source;
  QRect anchor;
};

} // namespace lyra::desktop

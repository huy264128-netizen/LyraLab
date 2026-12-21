#pragma once

#include "page/page.hpp"
#include <QAbstractButton>
#include <QPointer>

class QToolButton;

namespace lyra::desktop {

// A lightweight view of a page. No renderer or page widget is reparented.
class PageButton final : public QAbstractButton {
public:
  PageButton(Page *page, QWidget *parent);
  void sync(const Page &page, bool active, bool card);
  Page *page() const { return source; }
  QToolButton *closeButton() const { return closePage; }
  QSize sizeHint() const override;

private:
  bool showCard() const { return card || active || underMouse(); }
  bool event(QEvent *event) override;
  void paintEvent(QPaintEvent *) override;
  QPointer<Page> source;
  QToolButton *closePage;
  QString host;
  bool active = false;
  bool card = false;
};

} // namespace lyra::desktop

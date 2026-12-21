#pragma once

#include "page/page.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>

class QGridLayout;
class QLineEdit;
class QToolButton;

namespace lyra::desktop {

class StartPage;
struct StartPageElements {
  StartPage *page = nullptr;
  QLineEdit *address = nullptr;
  QGridLayout *grid = nullptr;
  QList<QToolButton *> choices;
  int columns = 0;

  void onOpen(PageType type);
  void onSubmit();
};

using ReflectedStartPageElements = maotl::reflectable<StartPageElements>;

class StartPage final : public TypedPage<PageType::Start> {
  Q_OBJECT
public:
  struct Choice {
    PageType type;
    QString label;
    QString name;
  };
  static QList<Choice> choices();

  StartPage();
  void focusAddress();

signals:
  void openRequested(PageType type, const QString &address);

private:
  void resizeEvent(QResizeEvent *event) override;
  void arrangeChoices();
  ReflectedStartPageElements reflected{};
};

} // namespace lyra::desktop

#include "startPage.hpp"
#include "window/layout.hpp"
#ifdef LYRALAB_HAS_BROWSER
#include "browser/address.hpp"
#endif
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QScroller>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

namespace lyra::desktop {
void StartPageElements::onOpen(PageType type) {
  emit page->openRequested(type, {});
}

void StartPageElements::onSubmit() {
#ifdef LYRALAB_HAS_BROWSER
  const auto text = address->text().trimmed();
  if (!text.isEmpty() && browser::userAddress(text).isEmpty()) {
    address->setFocus();
    address->selectAll();
    QToolTip::showText(address->mapToGlobal(address->rect().bottomLeft()),
                       QObject::tr("Enter an HTTP or HTTPS address"), address);
    return;
  }
  emit page->openRequested(PageType::Web, text);
#endif
}

QList<StartPage::Choice> StartPage::choices() {
  return {
      {PageType::Chat, tr("New chat"), "newChat"},
#ifdef LYRALAB_HAS_BROWSER
      {PageType::Web, tr("Web page"), "newWeb"},
#endif
      {PageType::Word, officePageName(PageType::Word), "newWord"},
      {PageType::Spreadsheet, officePageName(PageType::Spreadsheet),
       "newSpreadsheet"},
      {PageType::Presentation, officePageName(PageType::Presentation),
       "newPresentation"},
      {PageType::Pdf, officePageName(PageType::Pdf), "newPdf"},
  };
}

StartPage::StartPage() {
  auto &ui = reflected.wrapped_object();
  ui.page = this;
  setWindowTitle(tr("New tab"));
  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  auto *scroll = new QScrollArea(this);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidgetResizable(true);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  QScroller::grabGesture(scroll->viewport(), QScroller::TouchGesture);
  root->addWidget(scroll);
  auto *canvas = new QWidget;
  scroll->setWidget(canvas);
  auto *outer = new QVBoxLayout(canvas);
  outer->setContentsMargins(16, 24, 16, 24);
  outer->addStretch(4);
  auto *panel = new QWidget(canvas);
  panel->setMaximumWidth(540);
  panel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  auto *column = new QVBoxLayout(panel);
  column->setContentsMargins(0, 0, 0, 0);
  column->setSpacing(24);
  auto *title = new QLabel(
      QStringLiteral("Lyra<span style='color:#6579e6'>Lab</span>"), panel);
  title->setAlignment(Qt::AlignCenter);
  title->setStyleSheet("font-size: 44px; font-weight: bold;");
  column->addWidget(title);
#ifdef LYRALAB_HAS_BROWSER
  ui.address = new QLineEdit(panel);
  ui.address->setObjectName("startAddress");
  ui.address->setMinimumHeight(50);
  ui.address->setPlaceholderText(tr("Address or ? search"));
  ui.address->setAccessibleName(tr("Web address"));
  ui.address->setStyleSheet(R"(
    QLineEdit { background: palette(base); border: 2px solid transparent;
                border-radius: 24px; font-size: 15px; }
    QLineEdit:focus { border-color: #7487ec; }
  )");
  ui.address->setTextMargins(42, 0, 48, 0);
  auto *field = new QHBoxLayout(ui.address);
  field->setContentsMargins(16, 0, 4, 0);
  auto *globe = new QLabel(ui.address);
  globe->setAttribute(Qt::WA_TransparentForMouseEvents);
  globe->setPixmap(pageIcon(PageType::Web).pixmap(18, 18));
  field->addWidget(globe);
  field->addStretch();
  auto *go = new QToolButton(ui.address);
  go->setCursor(Qt::PointingHandCursor);
  go->setIcon(symbolIcon(Symbol::Forward));
  go->setIconSize({20, 20});
  go->setFixedSize(44, 44);
  go->setAccessibleName(tr("Open web page"));
  go->setStyleSheet(R"(
    QToolButton { border: none; border-radius: 18px; margin: 4px; }
    QToolButton:hover, QToolButton:focus { background: palette(midlight); }
  )");
  field->addWidget(go);
  connect(go, &QToolButton::clicked, this, [this] { reflected.onSubmit(); });
  connect(ui.address, &QLineEdit::returnPressed, this,
          [this] { reflected.onSubmit(); });
  column->addWidget(ui.address);
#endif
  ui.grid = new QGridLayout;
  ui.grid->setSpacing(12);
  column->addLayout(ui.grid);
  for (const auto &[type, label, name] : choices()) {
    auto *button = new QToolButton(panel);
    button->setObjectName(name);
    button->setText(label);
    button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    button->setIcon(pageIcon(type));
    button->setIconSize({28, 28});
    button->setCursor(Qt::PointingHandCursor);
    button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    button->setMinimumHeight(88);
    button->setStyleSheet(R"(
      QToolButton { background: palette(base); border: 2px solid transparent;
                    border-radius: 14px; padding: 10px 2px; font-weight: 600; }
      QToolButton:hover, QToolButton:focus { border-color: #7487ec; }
      QToolButton:pressed { background: palette(midlight); }
    )");
    ui.choices.append(button);
    connect(button, &QToolButton::clicked, this,
            [this, type] { reflected.onOpen(type); });
  }
  arrangeChoices();
  auto *row = new QHBoxLayout;
  row->addStretch();
  row->addWidget(panel, 1);
  row->addStretch();
  outer->addLayout(row);
  outer->addStretch(5);
}

void StartPage::focusAddress() {
  if (auto *address = reflected.wrapped_object().address) {
    address->setFocus();
    address->selectAll();
  }
}

void StartPage::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  arrangeChoices();
}

void StartPage::arrangeChoices() {
  auto &ui = reflected.wrapped_object();
  const int columns = width() >= 500 ? 3 : 2;
  if (columns == ui.columns)
    return;
  ui.columns = columns;
  for (int i = 0; i < ui.choices.size(); ++i)
    ui.grid->addWidget(ui.choices[i], i / columns, i % columns);
}
} // namespace lyra::desktop

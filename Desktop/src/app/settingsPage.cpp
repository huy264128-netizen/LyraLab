#include "settingsPage.hpp"
#include "chatGPTSignIn.hpp"
#include "preferenceCombo.hpp"
#include "providerSettings.hpp"
#include "window/preferences.hpp"
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QScroller>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace lyra::desktop {
namespace {
QIcon providerIcon(bool gemini) {
  QPixmap image(72, 72);
  image.fill(Qt::transparent);
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  p.scale(3, 3);
  if (gemini) {
    QLinearGradient gradient(2, 3, 21, 21);
    gradient.setColorAt(0, QColor("#df69a5"));
    gradient.setColorAt(0.5, QColor("#7669e8"));
    gradient.setColorAt(1, QColor("#2b90e7"));
    QPainterPath star;
    star.moveTo(12, 0);
    star.quadTo(13, 11, 24, 12);
    star.quadTo(13, 13, 12, 24);
    star.quadTo(11, 13, 0, 12);
    star.quadTo(11, 11, 12, 0);
    p.fillPath(star, gradient);
  } else {
    p.setPen(QPen(QColor("#12816c"), 1.9, Qt::SolidLine, Qt::RoundCap,
                  Qt::RoundJoin));
    p.drawRoundedRect(2, 3, 20, 16, 5, 5);
    p.drawPolyline(QPolygon{{6, 19}, {6, 22}, {11, 19}});
    p.drawLine(7, 9, 17, 9);
    p.drawLine(7, 13, 13, 13);
  }
  return QIcon(image);
}

class LayoutButton final : public QToolButton {
public:
  explicit LayoutButton(WindowLayout mode) {
    setText(layoutName(mode));
    setIcon(layoutIcon(mode));
    setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setStyleSheet(R"(
      QToolButton { background: palette(base); border: 2px solid transparent;
        border-radius: 14px; font-size: 14px; font-weight: 600; padding: 10px 0; }
      QToolButton:hover, QToolButton:focus { border-color: #97a6f5; }
      QToolButton:checked { border-color: #6579e6; background: #eef1ff; color: #394fbf; }
      QToolButton:checked:focus { border-color: #394fbf; }
    )");
  }

private:
  void paintEvent(QPaintEvent *event) override {
    QToolButton::paintEvent(event);
    if (!isChecked())
      return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(width() - 16, 16);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#5367dc"));
    p.drawEllipse(QPoint(), 9, 9);
    p.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(QPolygon{{-4, 0}, {-1, 3}, {4, -3}});
  }
};

class PreviewSwitch final : public QCheckBox {
public:
  PreviewSwitch() {
    setFixedSize(50, 44);
    setCursor(Qt::PointingHandCursor);
  }

private:
  bool hitButton(const QPoint &pos) const override {
    return rect().contains(pos);
  }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor accent("#5367dc");
    p.setPen(Qt::NoPen);
    p.setBrush(isChecked() ? accent : palette().mid());
    p.drawRoundedRect(4, 10, 42, 24, 12, 12);
    p.setBrush(Qt::white);
    p.drawEllipse(isChecked() ? 25 : 7, 13, 18, 18);
    if (hasFocus()) {
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(accent, 1.5));
      p.drawRoundedRect(1, 7, 48, 30, 15, 15);
    }
  }
};

QLabel *label(const QString &text, int size, bool bold = false) {
  auto *item = new QLabel(text);
  auto font = item->font();
  font.setPixelSize(size);
  font.setWeight(bold ? QFont::Bold : QFont::Normal);
  item->setFont(font);
  item->setWordWrap(true);
  if (!bold) {
    auto palette = item->palette();
    auto color = palette.windowText().color();
    color.setAlphaF(0.70);
    palette.setColor(QPalette::WindowText, color);
    item->setPalette(palette);
  }
  return item;
}

enum class RowIcon { Startup, Preview, Chat };

QPixmap rowIcon(RowIcon icon) {
  QPixmap image(72, 72);
  image.setDevicePixelRatio(2);
  image.fill(Qt::transparent);
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  const QColor color(icon == RowIcon::Startup   ? "#5266d8"
                     : icon == RowIcon::Preview ? "#138278"
                                                : "#8653c7");
  auto background = color;
  background.setAlphaF(0.11);
  p.setPen(Qt::NoPen);
  p.setBrush(background);
  p.drawRoundedRect(0, 0, 36, 36, 10, 10);
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  switch (icon) {
  case RowIcon::Startup:
    p.drawPolygon(QPolygon{{10, 16},
                           {18, 9},
                           {26, 16},
                           {26, 26},
                           {21, 26},
                           {21, 20},
                           {15, 20},
                           {15, 26},
                           {10, 26}});
    break;
  case RowIcon::Preview:
    p.drawRoundedRect(9, 11, 18, 14, 2, 2);
    p.drawLine(9, 15, 27, 15);
    p.drawLine(16, 11, 16, 15);
    break;
  case RowIcon::Chat:
    p.drawRoundedRect(9, 10, 18, 14, 4, 4);
    p.drawLine(15, 24, 12, 27);
    p.drawLine(14, 17, 22, 17);
    break;
  }
  return image;
}

QLabel *addRow(QVBoxLayout *rows, QList<QLabel *> &icons, RowIcon icon,
               const QString &title, const QString &hint, QWidget *control) {
  if (rows->count()) {
    auto *line = new QFrame;
    line->setFixedHeight(1);
    line->setStyleSheet("background: palette(window);");
    rows->addWidget(line);
  }
  auto *row = new QHBoxLayout;
  row->setContentsMargins(0, 15, 0, 15);
  row->setSpacing(12);
  auto *badge = new QLabel;
  badge->setPixmap(rowIcon(icon));
  icons.append(badge);
  row->addWidget(badge);
  auto *copy = new QVBoxLayout;
  copy->setSpacing(4);
  copy->addWidget(label(title, 15, true));
  auto *description = label(hint, 13);
  copy->addWidget(description);
  row->addLayout(copy, 1);
  control->setAccessibleName(title);
  row->addWidget(control);
  rows->addLayout(row);
  return description;
}
} // namespace

void SettingsPageElements::onSection(bool providersVisible) {
  general->setVisible(!providersVisible);
  providers->setVisible(providersVisible);
}

void SettingsPageElements::onProvider(int index) {
  editors->setCurrentIndex(index);
}

void SettingsPageElements::syncPreferences() {
  const auto &prefs = preferences();
  startup->setCurrentIndex(prefs.startupPage() == PageType::Chat ? 1 : 0);
  previews->setChecked(prefs.tabPreviews());
  const bool ctrl = prefs.ctrlEnterToSend();
  shortcut->setCurrentIndex(ctrl ? 1 : 0);
  shortcutHint->setText(
      ctrl ? SettingsPage::tr("Press Enter for a new line.")
           : SettingsPage::tr("Press Shift+Enter for a new line."));
}

void SettingsPageElements::onLayout(int id) {
  emit page->layoutRequested(static_cast<WindowLayout>(id));
}

void SettingsPageElements::onStartup(int index) {
  preferences().setStartupPage(index == 1 ? PageType::Chat : PageType::Start);
}

void SettingsPageElements::onPreviews(bool enabled) {
  preferences().setTabPreviews(enabled);
}

void SettingsPageElements::onShortcut(int index) {
  preferences().setCtrlEnterToSend(index == 1);
}

SettingsPage::SettingsPage() {
  auto &ui = reflected.wrapped_object();
  ui.page = this;
  setWindowTitle(tr("Settings"));
  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  auto *scroll = new QScrollArea(this);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidgetResizable(true);
  QScroller::grabGesture(scroll->viewport(), QScroller::TouchGesture);
  root->addWidget(scroll);
  auto *canvas = new QWidget;
  scroll->setWidget(canvas);
  ui.outer = new QHBoxLayout(canvas);
  auto *panel = new QWidget(canvas);
  panel->setMaximumWidth(736);
  ui.outer->addWidget(panel);
  auto *content = new QVBoxLayout(panel);
  content->setContentsMargins(0, 0, 0, 0);
  content->setSpacing(14);
  content->addWidget(label(windowTitle(), 30, true));
  auto *sections = new QTabBar(panel);
  sections->setObjectName("settingsSections");
  sections->setExpanding(false);
  sections->setDrawBase(false);
  sections->setStyleSheet(R"(
    QTabBar::tab { padding: 9px 16px; border-bottom: 2px solid transparent;
      font-weight: 600; font-size: 15px; }
    QTabBar::tab:hover { background: palette(alternate-base); }
    QTabBar::tab:selected { color: #5367dc; border-bottom: 2px solid #6579e6; }
  )");
  sections->addTab(tr("General"));
  sections->addTab(tr("Providers"));
  content->addWidget(sections);
  ui.general = new QWidget(panel);
  content->addWidget(ui.general);
  auto *column = new QVBoxLayout(ui.general);
  column->setContentsMargins(0, 0, 0, 0);
  column->setSpacing(0);
  column->addWidget(label(tr("Page layout"), 18, true));
  column->addSpacing(5);
  column->addWidget(label(tr("Applies to this window and new windows."), 14));
  column->addSpacing(14);
  ui.grid = new QGridLayout;
  ui.grid->setSpacing(12);
  ui.layouts = new QButtonGroup(this);
  int i = 0;
  for (auto mode : windowLayouts) {
    auto *button = new LayoutButton(mode);
    ui.layouts->addButton(button, static_cast<int>(mode));
    ui.grid->addWidget(button, 0, i++);
  }
  column->addLayout(ui.grid);
  column->addSpacing(22);
  column->addWidget(label(tr("Preferences"), 18, true));
  column->addSpacing(14);
  auto *card = new QFrame(ui.general);
  card->setObjectName("preferences");
  card->setStyleSheet(R"(
    QFrame#preferences { background: palette(base); border-radius: 14px; }
    QComboBox { background: palette(alternate-base); color: palette(text);
      border: 1px solid palette(midlight); border-radius: 8px;
      padding: 0 10px; font-size: 14px; }
    QComboBox::drop-down { border: none; width: 30px; }
    QComboBox:hover, QComboBox:focus { border-color: #6579e6; }
  )");
  auto *rows = new QVBoxLayout(card);
  rows->setContentsMargins(20, 2, 20, 2);
  rows->setSpacing(0);
  auto combo = [card](const QString &name, const QStringList &choices) {
    auto *box = new PreferenceCombo(card);
    box->setObjectName(name);
    box->addItems(choices);
    box->setMinimumSize(122, 40);
    box->setCursor(Qt::PointingHandCursor);
    box->setFocusPolicy(Qt::StrongFocus);
    return box;
  };
  ui.startup = combo("startupPage", {tr("New tab"), tr("New chat")});
  addRow(rows, ui.icons, RowIcon::Startup, tr("On startup"),
         tr("First page when LyraLab opens."), ui.startup);
  ui.previews = new PreviewSwitch;
  ui.previews->setObjectName("tabPreviews");
  addRow(rows, ui.icons, RowIcon::Preview, tr("Tab previews"),
         tr("Show a preview on hover."), ui.previews);
  ui.shortcut = combo("sendShortcut", {tr("Enter"), tr("Ctrl+Enter")});
  ui.shortcutHint = addRow(rows, ui.icons, RowIcon::Chat, tr("Send messages"),
                           {}, ui.shortcut);
  column->addWidget(card);
  ui.providers = new QWidget(panel);
  content->addWidget(ui.providers);
  content->addStretch();
  auto *providers = new QVBoxLayout(ui.providers);
  providers->setContentsMargins(0, 0, 0, 0);
  providers->setSpacing(12);
  providers->addWidget(
      label(tr("Set up connections here. Choose a model in chat."), 14));
  auto *choices = new QHBoxLayout;
  ui.editors = new QStackedWidget(ui.providers);
  for (auto type : {ProviderAPIType::ResponseAPI, ProviderAPIType::GeminiAPI}) {
    const bool gemini = type == ProviderAPIType::GeminiAPI;
    auto *choice =
        new QPushButton(gemini ? tr("Gemini") : tr("OpenAI"), ui.providers);
    choice->setObjectName(gemini ? "gemini" : "responses");
    choice->setIconSize({24, 24});
    choice->setIcon(providerIcon(gemini));
    choice->setCheckable(true);
    choice->setAutoExclusive(true);
    choice->setChecked(!gemini);
    choice->setCursor(Qt::PointingHandCursor);
    choice->setMinimumHeight(48);
    choice->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    choice->setStyleSheet(R"(
      QPushButton { background: palette(base); border: 2px solid transparent;
        border-radius: 12px; font-weight: 600; font-size: 14px; }
      QPushButton:hover, QPushButton:focus { border-color: #97a6f5; }
      QPushButton:checked { background: #eef1ff; color: #394fbf; border-color: #6579e6; }
    )");
    choices->addWidget(choice);
    auto *pane = new QWidget(ui.editors);
    auto *connections = new QVBoxLayout(pane);
    connections->setContentsMargins(0, 0, 0, 0);
    connections->setSpacing(12);
    if (!gemini) {
      auto *account = new ChatGPTSignIn(pane);
      connect(account, &ChatGPTSignIn::signInRequested, this,
              &SettingsPage::signInRequested);
      connections->addWidget(account);
    }
    connections->addWidget(new ProviderEditor(type, pane));
    connections->addStretch();
    int index = ui.editors->addWidget(pane);
    connect(choice, &QPushButton::clicked, this,
            [this, index] { reflected.onProvider(index); });
  }
  providers->addLayout(choices);
  providers->addWidget(ui.editors);
  ui.providers->hide();
  connect(sections, &QTabBar::currentChanged, this,
          [this](int index) { reflected.onSection(index == 1); });
  connect(ui.layouts, &QButtonGroup::idClicked, this,
          [this](int id) { reflected.onLayout(id); });
  connect(ui.startup, &QComboBox::activated, this,
          [this](int index) { reflected.onStartup(index); });
  connect(ui.previews, &QCheckBox::clicked, this,
          [this](bool enabled) { reflected.onPreviews(enabled); });
  connect(ui.shortcut, &QComboBox::activated, this,
          [this](int index) { reflected.onShortcut(index); });
  connect(&preferences(), &Preferences::changed, this,
          [this] { reflected.syncPreferences(); });
  reflected.syncPreferences();
}

void SettingsPage::selectLayout(WindowLayout mode) {
  if (auto *button =
          reflected.wrapped_object().layouts->button(static_cast<int>(mode)))
    button->setChecked(true);
}

void SettingsPage::resizeEvent(QResizeEvent *event) {
  TypedPage::resizeEvent(event);
  auto &ui = reflected.wrapped_object();
  const int columns = width() >= 600 ? 4 : width() >= 300 ? 2 : 1;
  if (columns == ui.columns)
    return;
  ui.columns = columns;
  const bool wide = columns == 4;
  ui.outer->setContentsMargins(16, wide ? 32 : 16, 16, wide ? 32 : 16);
  for (auto *icon : ui.icons)
    icon->setVisible(wide);
  int i = 0;
  for (auto *button : ui.layouts->buttons()) {
    button->setIconSize(wide ? QSize(84, 56) : QSize(66, 44));
    button->setMinimumHeight(wide ? 116 : 96);
    ui.grid->addWidget(button, i / columns, i % columns);
    ++i;
  }
}
} // namespace lyra::desktop

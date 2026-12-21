#include "gui/markdownWidget.hpp"
#include "gui/messageListWidget.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QPointer>
#include <QScrollBar>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QThread>
#include <QToolButton>
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace lyra::desktop;

namespace {
void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}
template <typename Predicate> bool waitFor(Predicate ready) {
  QElapsedTimer elapsed;
  elapsed.start();
  while (!ready() && elapsed.elapsed() < 8000) {
    QApplication::processEvents();
    QThread::msleep(10);
  }
  return ready();
}

void verifyMarkdown() {
  auto *styleHints = QGuiApplication::styleHints();
  styleHints->setColorScheme(Qt::ColorScheme::Light);
  const auto originalPalette = QApplication::palette();
  auto lightPalette = originalPalette;
  lightPalette.setColor(QPalette::Window, QColor("#ffffff"));
  lightPalette.setColor(QPalette::WindowText, QColor("#202124"));
  lightPalette.setColor(QPalette::Base, QColor("#ffffff"));
  lightPalette.setColor(QPalette::Text, QColor("#202124"));
  QApplication::setPalette(lightPalette);
  MarkdownWidget markdown(
      QStringLiteral("# Heading\n\n**Bold** and `inline code`.\n\n"
                     "<b>literal HTML</b>\n\n![remote "
                     "image](https://example.com/image.png)\n\n"
                     "```mermaid\nflowchart LR\n A[Start processing] --> "
                     "B[Complete processing]\n```\n"));
  markdown.resize(460, 300);
  markdown.show();
  const auto cursor = markdown.document()->find(QStringLiteral("Bold"));
  check(!cursor.isNull() && cursor.charFormat().fontWeight() >= QFont::Bold,
        "md4qt Markdown formatting not applied");
  check(markdown.document()->toPlainText().contains(
            QStringLiteral("<b>literal HTML</b>")),
        "Raw HTML was interpreted");
  check(!markdown.document()->toHtml().contains(
            QStringLiteral("https://example.com/image.png")),
        "External image URL was not blocked");
  const QUrl diagramUrl(QStringLiteral("lyralab-mermaid:/0"));
  check(waitFor([&] {
          return !markdown.document()
                      ->resource(QTextDocument::ImageResource, diagramUrl)
                      .value<QImage>()
                      .isNull();
        }),
        "Merman did not render a Mermaid diagram");
  check(markdown.document()->toHtml().contains(diagramUrl.toString()),
        "Rendered Mermaid image was not inserted into Markdown");

  const auto original = markdown.document()
                            ->resource(QTextDocument::ImageResource, diagramUrl)
                            .value<QImage>();
  // The card has a transparent canvas, with a visible border and diagram.
  check(original.hasAlphaChannel() && original.pixelColor(0, 0).alpha() == 0 &&
            original.pixelColor(5, original.height() / 2).alpha() == 0,
        "Mermaid card background should be transparent");
  bool borderPainted = false;
  for (int row = 0; row < 3; ++row)
    borderPainted |= original.pixelColor(original.width() / 2, row).alpha() > 0;
  check(borderPainted, "Independent Mermaid card border is missing");
  bool painted = false;
  const auto inset = static_cast<int>(14 * original.devicePixelRatio());
  for (int row = inset; row < original.height() - inset && !painted; ++row) {
    for (int column = inset; column < original.width() - inset; ++column) {
      if (original.pixelColor(column, row).alpha() > 0) {
        painted = true;
        break;
      }
    }
  }
  check(painted, "QtSvg produced an empty diagram");
  markdown.resize(140, markdown.height());
  QApplication::processEvents();
  const auto narrow = markdown.document()
                          ->resource(QTextDocument::ImageResource, diagramUrl)
                          .value<QImage>();
  check(!narrow.isNull() && narrow.deviceIndependentSize().width() <= 140 &&
            narrow.width() < original.width(),
        "SVG did not adapt to the narrower message width");
  markdown.resize(460, markdown.height());
  QApplication::processEvents();
  const auto wide = markdown.document()
                        ->resource(QTextDocument::ImageResource, diagramUrl)
                        .value<QImage>();
  check(wide.size() == original.size(),
        "SVG did not regain its original resolution");

  // Explicitly emulate a theme change even on an offscreen platform that
  // ignores QStyleHints overrides.
  auto darkPalette = lightPalette;
  darkPalette.setColor(QPalette::Window, QColor("#202124"));
  darkPalette.setColor(QPalette::WindowText, QColor("#eeeeee"));
  darkPalette.setColor(QPalette::Base, QColor("#202124"));
  darkPalette.setColor(QPalette::Text, QColor("#eeeeee"));
  styleHints->setColorScheme(Qt::ColorScheme::Dark);
  QApplication::setPalette(darkPalette);
  check(waitFor([&] {
          const auto dark =
              markdown.document()
                  ->resource(QTextDocument::ImageResource, diagramUrl)
                  .value<QImage>();
          if (dark.isNull() || dark.size() != wide.size())
            return false;
          for (int row = inset; row < dark.height() - inset; ++row) {
            for (int column = inset; column < dark.width() - inset; ++column) {
              if (dark.pixelColor(column, row) != wide.pixelColor(column, row))
                return true;
            }
          }
          return false;
        }),
        "Switching to a dark effective palette did not recolor the diagram");
  styleHints->setColorScheme(Qt::ColorScheme::Light);
  auto accentedPalette = lightPalette;
  accentedPalette.setColor(QPalette::Accent, QColor("#e11d48"));
  accentedPalette.setColor(QPalette::Highlight, QColor("#e11d48"));
  QApplication::setPalette(accentedPalette);
  check(waitFor([&] {
          const auto accented =
              markdown.document()
                  ->resource(QTextDocument::ImageResource, diagramUrl)
                  .value<QImage>();
          if (accented.isNull() || accented.size() != wide.size())
            return false;
          for (int row = inset; row < accented.height() - inset; ++row) {
            for (int column = inset; column < accented.width() - inset;
                 ++column) {
              if (accented.pixelColor(column, row) !=
                  wide.pixelColor(column, row))
                return true;
            }
          }
          return false;
        }),
        "Changing the palette accent color did not recolor the diagram");

  QApplication::setPalette(lightPalette);
  check(waitFor([&] {
          const auto light =
              markdown.document()
                  ->resource(QTextDocument::ImageResource, diagramUrl)
                  .value<QImage>();
          return light == wide;
        }),
        "Returning to a light palette did not restore the diagram");
  styleHints->unsetColorScheme();
  QApplication::setPalette(originalPalette);

  MarkdownWidget invalid(QStringLiteral("```mermaid\nnot a diagram\n```"));
  invalid.show();
  check(waitFor([&] {
          const auto text = invalid.document()->toPlainText();
          return text.contains(
                     QStringLiteral("Unable to render Mermaid diagram")) &&
                 text.contains(QStringLiteral("not a diagram"));
        }),
        "Invalid Mermaid did not retain its source");
}

int runDemo(QApplication &app) {
  DisplayMessageList messages{
      {Role::User,
       {{QStringLiteral("Can you summarize this document and check the "
                        "important details?")},
        {QUuid(QStringLiteral("550e8400-e29b-41d4-a716-446655440000"))}}},
      {Role::Assistant,
       {{DisplayReasoningContent{
            QStringLiteral("I'll identify the document's structure, extract "
                           "the key points, and verify the details."),
            std::nullopt}},
        {QStringLiteral("I'll check the document first, then summarize the "
                        "most important points.")},
        {DisplayToolCall{QStringLiteral("call_1"),
                         QStringLiteral("read_document"),
                         QStringLiteral("{\"section\": \"overview\"}")}}}},
      {Role::Tool,
       {{DisplayToolResult{
           QStringLiteral("call_1"),
           {{QStringLiteral("Document loaded successfully. 3 sections found: "
                            "Overview, Architecture, and Testing.")}},
           false,
           QStringLiteral("read_document")}}}},
      {Role::Assistant,
       {{QStringLiteral(
           "### Key points\n\n- **Overview:** defines the project's purpose "
           "and scope.\n- **Architecture:** explains the agent and provider "
           "interfaces.\n- **Testing:** outlines the build and verification "
           "process.\n\n```mermaid\nflowchart LR\n  User --> Agent --> "
           "Provider\n  Agent --> Tool\n```")}}},
  };
  MessageListWidget widget;
  widget.setWindowTitle(QStringLiteral("LyraLab — Message List"));
  widget.resize(720, 680);
  widget.setMessages(&messages);
  widget.show();
  return app.exec();
}
} // namespace

int main(int argc, char **argv) {
  const bool demo = argc > 1 && std::string_view(argv[1]) == "--demo";
  QTemporaryDir root;
  if (!demo) {
    if (!root.isValid())
      return 1;
    qputenv("XDG_CONFIG_HOME", root.filePath("config").toUtf8());
    qputenv("XDG_DATA_HOME", root.filePath("data").toUtf8());
    qputenv("XDG_CACHE_HOME", root.filePath("cache").toUtf8());
    qputenv("QT_IM_MODULE", "none");
  }
  QApplication app(argc, argv);
  if (demo)
    return runDemo(app);
  try {
    verifyMarkdown();
    const auto id = QUuid::createUuid();
    DisplayMessageList messages{
        {Role::User, {{QStringLiteral("<b>hello</b>")}, {id}}},
        {Role::Assistant,
         {{DisplayReasoningContent{QStringLiteral("summary"), std::nullopt}},
          {QStringLiteral("answer")},
          {DisplayToolCall{QStringLiteral("call"), QStringLiteral("lookup"),
                           QStringLiteral("{}")}},
          {DisplayReasoningContent{}}}},
        {Role::Tool,
         {{DisplayToolResult{QStringLiteral("call"),
                             {{QStringLiteral("result")}, {id}},
                             false,
                             QStringLiteral("lookup")}}}},
    };
    MessageListWidget widget;
    widget.resize(480, 320);
    widget.setMessages(&messages);
    widget.show();
    QApplication::processEvents();

    check(
        widget.findChildren<QFrame *>(QStringLiteral("messageCard")).size() ==
                1 &&
            widget.findChildren<QFrame *>(QStringLiteral("toolCard")).size() ==
                1 &&
            widget.findChildren<QWidget *>(QStringLiteral("assistantMessage"))
                    .size() == 1,
        "Expected one user card, one combined tool card and an unframed "
        "assistant message");
    auto toggles =
        widget.findChildren<QToolButton *>(QStringLiteral("reasoningToggle"));
    auto *details =
        widget.findChild<QWidget *>(QStringLiteral("reasoningDetails"));
    check(toggles.size() == 1 && details && details->isHidden(),
          "Reasoning should be separate and collapsed; hidden state should not "
          "render");
    toggles.front()->click();
    check(!details->isHidden(), "Reasoning did not expand");
    toggles.front()->click();
    check(details->isHidden(), "Reasoning did not collapse");

    auto *toolToggle =
        widget.findChild<QToolButton *>(QStringLiteral("toolToggle"));
    auto *toolDetails =
        widget.findChild<QWidget *>(QStringLiteral("toolDetails"));
    check(toolToggle && toolDetails && toolDetails->isHidden() &&
              toolToggle->text() == QStringLiteral("lookup · Completed"),
          "Tool call and result should share a collapsed card");
    toolToggle->click();
    check(!toolDetails->isHidden(), "Tool card did not expand");
    bool hasArguments = false;
    bool hasResult = false;
    bool hasAttachment = false;
    for (const auto *label : toolDetails->findChildren<QLabel *>()) {
      hasArguments |= label->text() == QStringLiteral("{}");
      hasResult |= label->text() == QStringLiteral("result");
      hasAttachment |=
          label->text().contains(id.toString(QUuid::WithoutBraces));
    }
    check(hasArguments && hasResult && hasAttachment,
          "Expanded tool card lost arguments, result, or attachment");
    toolToggle->click();
    check(toolDetails->isHidden(), "Tool card did not collapse");

    bool plain = false;
    for (const auto *label : widget.findChildren<QLabel *>()) {
      check(label->text() != QStringLiteral("User") &&
                label->text() != QStringLiteral("Assistant"),
            "User and assistant labels should be hidden");
      if (label->text() == QStringLiteral("<b>hello</b>"))
        plain = label->textFormat() == Qt::PlainText;
    }
    check(plain, "Message provided markup should render as literal text");

    const QPointer<QWidget> original =
        widget.findChild<QWidget *>("assistantMessage");
    const QPointer<QToolButton> retained = toolToggle;
    toolToggle->click();
    messages.append({Role::Assistant, {{QStringLiteral("new message")}}});
    widget.refresh();
    check(
        widget.findChildren<QFrame *>(QStringLiteral("messageCard")).size() ==
                1 &&
            widget.findChildren<QFrame *>(QStringLiteral("toolCard")).size() ==
                1 &&
            widget.findChildren<QWidget *>(QStringLiteral("assistantMessage"))
                    .size() == 2,
        "Refresh did not read updated list");

    check(original && retained && retained->isChecked(),
          "Append replaced original rows or lost disclosure state");
    messages.last().items[0].data = QStringLiteral("streamed");
    widget.scheduleRefresh();
    widget.scheduleRefresh();
    check(waitFor([&] {
            for (auto *browser : widget.findChildren<QTextBrowser *>())
              if (browser->toPlainText().contains("streamed"))
                return true;
            return false;
          }) &&
              original && retained,
          "Streaming update rebuilt unrelated rows");
    messages.removeAt(2);
    widget.refresh();
    auto *pending = widget.findChild<QToolButton *>("toolToggle");
    check(pending && pending->text().contains("Pending") &&
              pending->isChecked() && original,
          "Result removal lost call state");
    messages.append(
        {Role::Tool,
         {{DisplayToolResult{"call", {{QStringLiteral("updated")}}}}}});
    widget.refresh();
    check(widget.findChild<QToolButton *>("toolToggle")
                  ->text()
                  .contains("Completed") &&
              original,
          "Late result did not refresh paired call");

    DisplayMessageList toolMessages{
        {Role::Assistant,
         {{DisplayToolCall{QStringLiteral("a"), QStringLiteral("first"),
                           QStringLiteral("args-a")}},
          {DisplayToolCall{QStringLiteral("b"), QStringLiteral("second"),
                           QStringLiteral("args-b")}},
          {DisplayToolCall{QStringLiteral("c"), QStringLiteral("unfinished"),
                           QStringLiteral("args-c")}}}},
        {Role::Tool,
         {{DisplayToolResult{
              QStringLiteral("b"), {{QStringLiteral("error-b")}}, true}},
          {DisplayToolResult{
              QStringLiteral("a"), {{QStringLiteral("result-a")}}, false}},
          {DisplayToolResult{QStringLiteral("orphan"),
                             {{QStringLiteral("orphan-result")}},
                             false,
                             QStringLiteral("orphan_tool")}}}},
    };
    widget.setMessages(&toolMessages);
    const auto cards =
        widget.findChildren<QFrame *>(QStringLiteral("toolCard"));
    check(cards.size() == 4,
          "Expected matched, pending and unmatched tool cards");
    for (const auto *card : cards) {
      auto *toggle =
          card->findChild<QToolButton *>(QStringLiteral("toolToggle"));
      const auto *section =
          card->findChild<QWidget *>(QStringLiteral("toolDetails"));
      check(toggle && section && section->isHidden(),
            "Tool details should start collapsed");
      QString expectedText;
      QString expectedOutput;
      if (toggle->toolTip() == QStringLiteral("a")) {
        expectedText = QStringLiteral("first · Completed");
        expectedOutput = QStringLiteral("result-a");
      } else if (toggle->toolTip() == QStringLiteral("b")) {
        expectedText = QStringLiteral("second · Error");
        expectedOutput = QStringLiteral("error-b");
      } else if (toggle->toolTip() == QStringLiteral("c")) {
        expectedText = QStringLiteral("unfinished · Pending");
        expectedOutput = QStringLiteral("args-c");
      } else {
        expectedText = QStringLiteral("orphan_tool · Completed");
        expectedOutput = QStringLiteral("orphan-result");
      }
      bool matched = false;
      for (const auto *label : section->findChildren<QLabel *>())
        matched |= label->text() == expectedOutput;
      check(toggle->text() == expectedText && matched,
            "Tool results were paired incorrectly or status was missing");
    }

    DisplayMessageList replacement;
    for (int index = 0; index < 40; ++index)
      replacement.append({Role::Assistant, {{QString::number(index)}}});
    widget.setMessages(&replacement);
    QApplication::processEvents();
    check(
        widget.findChildren<QFrame *>(QStringLiteral("messageCard"))
                .isEmpty() &&
            widget.findChildren<QFrame *>(QStringLiteral("toolCard"))
                .isEmpty() &&
            widget.findChildren<QWidget *>(QStringLiteral("assistantMessage"))
                    .size() == 40 &&
            widget
                .findChildren<QToolButton *>(QStringLiteral("reasoningToggle"))
                .isEmpty(),
        "Replacing the pointer did not rebuild the widget");
    check(widget.verticalScrollBar()->maximum() > 0,
          "Long message list should be vertically scrollable");

    widget.setMessages(nullptr);
    check(widget.findChildren<QFrame *>(QStringLiteral("messageCard"))
                  .isEmpty() &&
              widget.findChildren<QWidget *>(QStringLiteral("assistantMessage"))
                  .isEmpty(),
          "Null message list should clear the view");
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

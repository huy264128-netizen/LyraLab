#include "markdownWidget.hpp"

#include <QAbstractTextDocumentLayout>
#include <QColor>
#include <QDesktopServices>
#include <QEvent>
#include <QFont>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPromise>
#include <QResizeEvent>
#include <QStyleHints>
#include <QSvgRenderer>
#include <QTextDocument>
#include <QTextStream>
#include <QThreadPool>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <md4qt/html.h>
#include <md4qt/parser.h>

namespace lyra::desktop {
namespace {

struct MermaidBuffer {
  std::uint8_t *data = nullptr;
  std::size_t size = 0;
};

extern "C" bool lyralab_render_mermaid(const std::uint8_t *source,
                                       std::size_t size,
                                       const std::uint8_t *themeJson,
                                       std::size_t themeSize,
                                       MermaidBuffer *output);
extern "C" void lyralab_free_mermaid_buffer(MermaidBuffer buffer);

class MermaidOutput {
public:
  ~MermaidOutput() { lyralab_free_mermaid_buffer(buffer); }
  MermaidBuffer buffer;
};

struct Diagram {
  QString marker;
  QUrl url;
  QString source;
};

struct MarkdownContent {
  QString html;
  QList<Diagram> diagrams;
};

struct RenderedMarkdown {
  QString html;
  QHash<QUrl, QByteArray> diagrams;
};

QString codeBlock(const QString &code) {
  return QStringLiteral("<pre><code>%1</code></pre>\n")
      .arg(code.toHtmlEscaped());
}

bool isDarkTheme(const QPalette &palette) {
  const auto scheme = QGuiApplication::styleHints()->colorScheme();
  const auto background = palette.color(QPalette::Window).lightnessF();
  const auto foreground = palette.color(QPalette::WindowText).lightnessF();
  // The effective palette can differ from the system hint, for example when
  // the user has selected an application-specific desktop theme.
  if (background != foreground)
    return background < foreground;
  return scheme == Qt::ColorScheme::Dark;
}

QColor blendColors(const QColor &a, const QColor &b, qreal ratio) {
  const auto t = std::clamp<qreal>(ratio, 0.0, 1.0);
  const auto inv = 1.0 - t;
  return QColor::fromRgbF(
      a.redF() * inv + b.redF() * t, a.greenF() * inv + b.greenF() * t,
      a.blueF() * inv + b.blueF() * t, a.alphaF() * inv + b.alphaF() * t);
}

QString hexColor(const QColor &color) {
  return color.toRgb().name(QColor::HexRgb);
}

QColor effectiveAccent(const QPalette &palette, bool dark) {
  QColor accent = palette.color(QPalette::Accent);
  if (!accent.isValid() || accent.hslSaturationF() < 0.15)
    accent = palette.color(QPalette::Highlight);
  if (!accent.isValid() || accent.hslSaturationF() < 0.15)
    return dark ? QColor("#60a5fa") : QColor("#3b82f6");
  return accent;
}

QString mermaidFontFamily() {
  auto family = QGuiApplication::font().family().trimmed();
  family.remove('"')
      .remove('\'')
      .remove(';')
      .remove('<')
      .remove('>')
      .remove('{')
      .remove('}');
  const auto fallback =
      QStringLiteral("Inter, Noto Sans, Segoe UI, Roboto, sans-serif");
  if (family.isEmpty())
    return fallback;
  return family + QStringLiteral(", ") + fallback;
}

QByteArray buildMermaidThemeJson(const QPalette &palette) {
  const bool dark = isDarkTheme(palette);
  const QColor window = palette.color(QPalette::Window).isValid()
                            ? palette.color(QPalette::Window)
                            : palette.color(QPalette::Base);
  const QColor base = palette.color(QPalette::Base).isValid()
                          ? palette.color(QPalette::Base)
                          : window;
  const QColor text = palette.color(QPalette::Text).isValid()
                          ? palette.color(QPalette::Text)
                          : palette.color(QPalette::WindowText);
  const QColor accent = effectiveAccent(palette, dark);

  QJsonObject theme{
      {"dark", dark},
      {"fontFamily", mermaidFontFamily()},
      {"fontSize", QStringLiteral("13.5px")},
      {"canvas", hexColor(window)},
      {"edgeLabelBackground", hexColor(window)},
      {"text", hexColor(text)},
      {"actorText", hexColor(text)},
  };

  if (dark) {
    const QColor surface = blendColors(base, QColor("#2b313c"), 0.78);
    theme["surface"] = hexColor(surface);
    theme["surfaceAlt"] = hexColor(blendColors(base, QColor("#343c4a"), 0.75));
    theme["surfaceMuted"] =
        hexColor(blendColors(base, QColor("#3e4859"), 0.72));
    theme["subtleText"] = hexColor(blendColors(text, base, 0.32));
    theme["border"] = hexColor(blendColors(QColor("#5b677b"), accent, 0.28));
    theme["line"] = hexColor(blendColors(QColor("#8b9bb4"), accent, 0.18));
    theme["clusterBackground"] =
        hexColor(blendColors(base, QColor("#252b35"), 0.65));
    theme["clusterBorder"] =
        hexColor(blendColors(QColor("#475569"), accent, 0.20));
    theme["actorBackground"] = hexColor(blendColors(surface, accent, 0.16));
    theme["actorBorder"] =
        hexColor(blendColors(QColor("#64748b"), accent, 0.48));
    theme["activationBackground"] =
        hexColor(blendColors(surface, accent, 0.24));
    theme["activationBorder"] =
        hexColor(blendColors(QColor("#64748b"), accent, 0.40));
    theme["noteBackground"] = QStringLiteral("#3a2e14");
    theme["noteBorder"] = QStringLiteral("#f59e0b");
    theme["noteText"] = QStringLiteral("#fef3c7");
    theme["error"] = QStringLiteral("#f87171");
    theme["warning"] = QStringLiteral("#fbbf24");
    theme["success"] = QStringLiteral("#34d399");
    theme["seriesPalette"] =
        QJsonArray{"#60a5fa", "#34d399", "#fbbf24", "#a78bfa",
                   "#22d3ee", "#f472b6", "#fb923c", "#818cf8"};
  } else {
    const QColor surfaceTint = blendColors(QColor("#f8fafc"), accent, 0.06);
    theme["surface"] = hexColor(blendColors(base, surfaceTint, 0.72));
    theme["surfaceAlt"] = hexColor(blendColors(base, QColor("#eef2f7"), 0.85));
    theme["surfaceMuted"] =
        hexColor(blendColors(base, QColor("#e2e8f0"), 0.80));
    theme["subtleText"] = hexColor(blendColors(text, base, 0.38));
    theme["border"] = hexColor(blendColors(QColor("#94a3b8"), accent, 0.24));
    theme["line"] = hexColor(blendColors(QColor("#64748b"), accent, 0.15));
    theme["clusterBackground"] =
        hexColor(blendColors(base, QColor("#f1f5f9"), 0.78));
    theme["clusterBorder"] =
        hexColor(blendColors(QColor("#cbd5e1"), accent, 0.18));
    theme["actorBackground"] = hexColor(blendColors(base, accent, 0.08));
    theme["actorBorder"] =
        hexColor(blendColors(QColor("#94a3b8"), accent, 0.42));
    theme["activationBackground"] = hexColor(blendColors(base, accent, 0.14));
    theme["activationBorder"] =
        hexColor(blendColors(QColor("#94a3b8"), accent, 0.35));
    theme["noteBackground"] = QStringLiteral("#fffbeb");
    theme["noteBorder"] = QStringLiteral("#f59e0b");
    theme["noteText"] = QStringLiteral("#78350f");
    theme["error"] = QStringLiteral("#dc2626");
    theme["warning"] = QStringLiteral("#d97706");
    theme["success"] = QStringLiteral("#059669");
    theme["seriesPalette"] =
        QJsonArray{"#3b82f6", "#10b981", "#f59e0b", "#8b5cf6",
                   "#06b6d4", "#ec4899", "#f97316", "#6366f1"};
  }

  return QJsonDocument(theme).toJson(QJsonDocument::Compact);
}

bool isWebLink(const QUrl &url) {
  return url.isValid() && !url.host().isEmpty() &&
         (url.scheme() == "https" || url.scheme() == "http");
}

class MessageHtmlVisitor final : public MD::details::HtmlVisitor {
public:
  QList<Diagram> diagrams;

protected:
  void onCode(MD::Code *code) override {
    if (justCollectFootnoteRefs())
      return;
    const auto language = code->syntax().simplified().section(' ', 0, 0);
    if (language.compare(QStringLiteral("mermaid"), Qt::CaseInsensitive) != 0) {
      html() += codeBlock(code->text());
      return;
    }

    const auto index = QString::number(diagrams.size());
    Diagram diagram{QStringLiteral("<!--lyralab-mermaid-%1-->").arg(index),
                    QUrl(QStringLiteral("lyralab-mermaid:/%1").arg(index)),
                    code->text()};
    html() += diagram.marker;
    diagrams.append(std::move(diagram));
  }

  void onRawHtml(MD::RawHtml *raw) override {
    if (!justCollectFootnoteRefs())
      html() += raw->text().toHtmlEscaped();
  }

  void onImage(MD::Image *image) override {
    if (!justCollectFootnoteRefs()) {
      // Attachments are managed separately. Never load model-supplied URLs.
      html() += image->text().isEmpty() ? QObject::tr("[Image]").toHtmlEscaped()
                                        : image->text().toHtmlEscaped();
    }
  }

  void onLink(MD::Link *link) override {
    auto destination = link->url();
    const auto named = doc()->labeledLinks().find(destination);
    if (named != doc()->labeledLinks().cend())
      destination = (*named)->url();
    const QUrl url(destination);
    const bool navigable = isWebLink(url);
    if (!justCollectFootnoteRefs()) {
      openStyle(link->openStyles());
      if (navigable)
        html() += QStringLiteral("<a href=\"%1\">")
                      .arg(url.toString(QUrl::FullyEncoded).toHtmlEscaped());
    }

    if (link->p() && !link->p()->isEmpty())
      onParagraph(link->p().get(), false);
    else if (link->img() && !link->img()->isEmpty())
      onImage(link->img().get());
    else if (!justCollectFootnoteRefs())
      html() +=
          (link->text().isEmpty() ? link->url() : link->text()).toHtmlEscaped();

    if (!justCollectFootnoteRefs()) {
      if (navigable)
        html() += QStringLiteral("</a>");
      closeStyle(link->closeStyles());
    }
  }
};

MarkdownContent parseMarkdown(const QString &markdown) {
  auto source = markdown;
  QTextStream stream(&source, QIODevice::ReadOnly);
  MD::Parser parser;
  const auto document =
      parser.parse(stream, QStringLiteral("/"), QStringLiteral("chat.md"));
  MessageHtmlVisitor visitor;
  auto html = visitor.toHtml(document, {}, false);
  return {std::move(html), std::move(visitor.diagrams)};
}

QString initialHtml(const MarkdownContent &content) {
  auto html = content.html;
  for (const auto &diagram : content.diagrams)
    html.replace(diagram.marker, codeBlock(diagram.source));
  return html;
}

QByteArray renderMermaid(const QString &source, const QByteArray &themeJson) {
  const auto bytes = source.toUtf8();
  MermaidOutput output;
  if (!lyralab_render_mermaid(
          reinterpret_cast<const std::uint8_t *>(bytes.constData()),
          static_cast<std::size_t>(bytes.size()),
          reinterpret_cast<const std::uint8_t *>(themeJson.constData()),
          static_cast<std::size_t>(themeJson.size()), &output.buffer))
    return {};
  // Keep the vector data intact for Qt instead of decoding a Rust-side bitmap.
  return QByteArray(reinterpret_cast<const char *>(output.buffer.data),
                    static_cast<qsizetype>(output.buffer.size));
}

RenderedMarkdown renderMarkdown(const MarkdownContent &content,
                                const QByteArray &themeJson,
                                const QPromise<RenderedMarkdown> &promise) {
  RenderedMarkdown rendered{content.html, {}};
  for (const auto &diagram : content.diagrams) {
    if (promise.isCanceled())
      break;
    auto svg = renderMermaid(diagram.source, themeJson);
    QSvgRenderer renderer(svg);
    if (!renderer.isValid()) {
      rendered.html.replace(
          diagram.marker,
          QStringLiteral("<p style=\"margin-top:8px;margin-bottom:4px;\"><i>%1"
                         "</i></p>")
                  .arg(QObject::tr("Unable to render Mermaid diagram")
                           .toHtmlEscaped()) +
              codeBlock(diagram.source));
      continue;
    }
    rendered.html.replace(
        diagram.marker,
        QStringLiteral("<p style=\"margin-top:10px;margin-bottom:10px;\"><img "
                       "src=\"%1\" alt=\"Mermaid diagram\" /></p>")
            .arg(diagram.url.toString().toHtmlEscaped()));
    rendered.diagrams.insert(diagram.url, std::move(svg));
  }
  return rendered;
}

} // namespace

MarkdownWidget::MarkdownWidget(const QString &markdown, QWidget *parent)
    : QTextBrowser(parent), markdown(markdown) {
  setObjectName(QStringLiteral("markdownMessage"));
  setFrameShape(QFrame::NoFrame);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setOpenLinks(false);
  setOpenExternalLinks(false);
  setLineWrapMode(QTextEdit::WidgetWidth);
  setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setStyleSheet(QStringLiteral(
      "QTextBrowser#markdownMessage { background: transparent; }"));
  document()->setDocumentMargin(0);
  connect(document()->documentLayout(),
          &QAbstractTextDocumentLayout::documentSizeChanged, this,
          [this] { updateHeight(); });
  connect(this, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
    if (isWebLink(url))
      QDesktopServices::openUrl(url);
  });

  themeSignature = buildMermaidThemeJson(QGuiApplication::palette());
  connect(
      QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
      [this] { syncTheme(); }, Qt::QueuedConnection);
  renderContent();
}

void MarkdownWidget::syncTheme() {
  if (themeSignature.isEmpty())
    return;
  const auto updated = buildMermaidThemeJson(QGuiApplication::palette());
  if (themeSignature != updated) {
    themeSignature = updated;
    if (hasMermaid)
      renderContent();
  } else {
    updateImages();
  }
}

void MarkdownWidget::renderContent() {
  renderTask.cancel();
  const auto revision = ++renderRevision;
  const auto themeJson = themeSignature;
  diagrams.clear();
  auto content = parseMarkdown(markdown);
  setHtml(initialHtml(content));
  updateHeight();
  hasMermaid = !content.diagrams.isEmpty();
  if (!hasMermaid)
    return;

  QPromise<RenderedMarkdown> promise;
  promise.start();
  auto future = promise.future();
  renderTask = future;
  auto *watcher = new QFutureWatcher<RenderedMarkdown>(this);
  connect(watcher, &QFutureWatcher<RenderedMarkdown>::finished, this,
          [this, watcher, revision] {
            watcher->deleteLater();
            if (revision != renderRevision || watcher->future().isCanceled())
              return;
            try {
              auto rendered = watcher->result();
              diagrams = std::move(rendered.diagrams);
              setHtml(rendered.html);
              updateImages();
              updateHeight();
            } catch (...) {
              // Keep the original Markdown with the Mermaid source visible.
            }
          });
  watcher->setFuture(future);
  QThreadPool::globalInstance()->start(
      [content = std::move(content), themeJson,
       promise = std::move(promise)]() mutable {
        try {
          if (!promise.isCanceled()) {
            auto rendered = renderMarkdown(content, themeJson, promise);
            if (!promise.isCanceled())
              promise.addResult(std::move(rendered));
          }
        } catch (...) {
          promise.setException(std::current_exception());
        }
        promise.finish();
      });
}

MarkdownWidget::~MarkdownWidget() { renderTask.cancel(); }

QImage MarkdownWidget::fittedImage(const QByteArray &svg) const {
  QSvgRenderer renderer(svg);
  if (!renderer.isValid())
    return {};

  auto naturalSize = renderer.viewBoxF().size();
  if (naturalSize.isEmpty())
    naturalSize = renderer.defaultSize();
  if (!naturalSize.isValid() || naturalSize.isEmpty() ||
      !std::isfinite(naturalSize.width()) ||
      !std::isfinite(naturalSize.height()))
    return {};

  // Draw the diagram inside a transparent, palette-aware card with balanced
  // padding and a subtle rounded hairline border.
  constexpr qreal maxPixels = 2048;
  const qreal dpr = std::max<qreal>(1.0, devicePixelRatioF());
  const qreal maxWidth =
      std::min<qreal>(std::max(1, viewport()->width()), maxPixels / dpr);
  const qreal maxHeight = maxPixels / dpr;
  const qreal padX = std::min(18.0, maxWidth / 4.0);
  const qreal padY = std::min(16.0, maxHeight / 4.0);
  const auto scale =
      std::min({1.0, std::max(1.0, maxWidth - 2 * padX) / naturalSize.width(),
                std::max(1.0, maxHeight - 2 * padY) / naturalSize.height()});
  const auto diagramSize = naturalSize * scale;
  const QSize pixels(
      std::max(1, static_cast<int>(
                      std::ceil((diagramSize.width() + 2 * padX) * dpr))),
      std::max(1, static_cast<int>(
                      std::ceil((diagramSize.height() + 2 * padY) * dpr))));
  QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
  image.setDevicePixelRatio(dpr);
  image.fill(Qt::transparent);
  QPainter painter(&image);
  painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                         QPainter::SmoothPixmapTransform);

  const auto palette = QGuiApplication::palette();
  const bool dark = isDarkTheme(palette);
  QColor borderColor =
      blendColors(palette.color(QPalette::Mid), palette.color(QPalette::Window),
                  dark ? 0.35 : 0.25);
  borderColor.setAlphaF(dark ? 0.65 : 0.72);
  const QRectF cardRect(QPointF(0.5, 0.5),
                        image.deviceIndependentSize() - QSizeF(1, 1));
  painter.setPen(QPen(borderColor, 1.0));
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(cardRect, 12.0, 12.0);

  renderer.render(&painter, QRectF(QPointF(padX, padY), diagramSize));
  return image;
}

QVariant MarkdownWidget::loadResource(int type, const QUrl &name) {
  if (type == QTextDocument::ImageResource) {
    const auto diagram = diagrams.constFind(name);
    if (diagram != diagrams.cend())
      return fittedImage(*diagram);
  }
  return {};
}

void MarkdownWidget::updateImages() {
  if (diagrams.isEmpty())
    return;
  for (auto it = diagrams.cbegin(); it != diagrams.cend(); ++it)
    document()->addResource(QTextDocument::ImageResource, it.key(),
                            fittedImage(it.value()));
  document()->markContentsDirty(0, document()->characterCount());
}

void MarkdownWidget::updateHeight() {
  const int contentHeight =
      std::max(1, static_cast<int>(std::ceil(document()->size().height())));
  if (height() != contentHeight)
    setFixedHeight(contentHeight);
}

// Scrolling belongs to the enclosing message list.
void MarkdownWidget::wheelEvent(QWheelEvent *event) { event->ignore(); }

void MarkdownWidget::changeEvent(QEvent *event) {
  QTextBrowser::changeEvent(event);
  if (event->type() == QEvent::PaletteChange ||
      event->type() == QEvent::ApplicationPaletteChange) {
    // The scheme notification can precede the updated system palette.
    if (!themeSignature.isEmpty())
      QTimer::singleShot(0, this, [this] { syncTheme(); });
  }
}

void MarkdownWidget::resizeEvent(QResizeEvent *event) {
  QTextBrowser::resizeEvent(event);
  if (event->size().width() != event->oldSize().width())
    updateImages();
  updateHeight();
}

} // namespace lyra::desktop

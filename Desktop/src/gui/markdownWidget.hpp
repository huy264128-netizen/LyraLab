#pragma once

#include <QByteArray>
#include <QFuture>
#include <QHash>
#include <QImage>
#include <QTextBrowser>
#include <QUrl>

namespace lyra::desktop {

// Read-only, height-fitting rich text for use inside a scrolling message list.
class MarkdownWidget : public QTextBrowser {
public:
  explicit MarkdownWidget(const QString &markdown, QWidget *parent = nullptr);
  ~MarkdownWidget() override;

protected:
  QVariant loadResource(int type, const QUrl &name) override;
  void resizeEvent(QResizeEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;
  void changeEvent(QEvent *event) override;

private:
  void renderContent();
  void syncTheme();
  void updateHeight();
  void updateImages();
  QImage fittedImage(const QByteArray &svg) const;

  QString markdown;
  QByteArray themeSignature;
  bool hasMermaid = false;
  quint64 renderRevision = 0;
  QHash<QUrl, QByteArray> diagrams;
  QFuture<void> renderTask;
};

} // namespace lyra::desktop

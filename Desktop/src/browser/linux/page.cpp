#include "page.hpp"
#include "linux/cdp.hpp"
#include <QAction>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QMetaEnum>
#include <QPlainTextEdit>
#include <QPrintDialog>
#include <QPrinter>
#include <QProgressDialog>
#include <QTimer>
#include <QWebEngineCookieStore>
#include <QWebEngineDownloadRequest>
#include <QWebEngineFindTextResult>
#include <QWebEngineFullScreenRequest>
#include <QWebEngineHistory>
#include <QWebEngineNewWindowRequest>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>

namespace lyra::desktop::browser {
namespace {
using Download = QWebEngineDownloadRequest;
void download(Download *request) {
  QPointer<Download> job(request);
  const auto name = QFileInfo(job->suggestedFileName()).fileName();
  const auto path = QFileDialog::getSaveFileName(
      nullptr, QObject::tr("Save download"),
      QDir(job->downloadDirectory()).filePath(name));
  if (!job || path.isEmpty())
    return;
  const QFileInfo file(path);
  job->setDownloadDirectory(file.absolutePath());
  job->setDownloadFileName(file.fileName());
  auto *progress =
      new QProgressDialog(file.fileName(), QObject::tr("Cancel"), 0, 0);
  progress->setWindowTitle(QObject::tr("Download"));
  progress->setAutoClose(false);
  progress->setAutoReset(false);
  QObject::connect(progress, &QProgressDialog::canceled, job,
                   &Download::cancel);
  QObject::connect(job, &QObject::destroyed, progress, &QObject::deleteLater);
  QObject::connect(job, &Download::receivedBytesChanged, progress,
                   [progress, job] {
                     if (job->totalBytes() > 0) {
                       progress->setMaximum(100);
                       progress->setValue(int(100.0 * job->receivedBytes() /
                                              job->totalBytes()));
                     }
                   });
  QObject::connect(
      job, &Download::stateChanged, progress,
      [progress, job, path](Download::DownloadState state) {
        if (state == Download::DownloadInProgress)
          return;
        progress->deleteLater();
        if (state == Download::DownloadCompleted) {
          if (QMessageBox::question(nullptr, QObject::tr("Download complete"),
                                    QObject::tr("Open %1?").arg(path),
                                    QMessageBox::Yes | QMessageBox::No,
                                    QMessageBox::No) == QMessageBox::Yes)
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        } else if (state == Download::DownloadInterrupted)
          QMessageBox::warning(nullptr, QObject::tr("Download failed"),
                               job->interruptReasonString());
      });
  progress->show();
  job->accept();
}

class Document final : public QWebEnginePage {
public:
  using QWebEnginePage::QWebEnginePage;
  std::function<void()> declined;
  std::function<void(QString)> notify;

private:
  bool javaScriptConfirm(const QUrl &origin, const QString &text) override {
    notify("confirm");
    bool answer = QWebEnginePage::javaScriptConfirm(origin, text);
    if (!answer && declined)
      declined();
    return answer;
  }
  void javaScriptAlert(const QUrl &origin, const QString &text) override {
    notify("alert");
    QWebEnginePage::javaScriptAlert(origin, text);
  }
  bool javaScriptPrompt(const QUrl &origin, const QString &text,
                        const QString &value, QString *result) override {
    notify("prompt");
    return QWebEnginePage::javaScriptPrompt(origin, text, value, result);
  }
  QStringList chooseFiles(FileSelectionMode mode, const QStringList &files,
                          const QStringList &types) override {
    notify("file_chooser");
    return QWebEnginePage::chooseFiles(mode, files, types);
  }
};

class WebEnginePage final : public Page {
public:
  explicit WebEnginePage(QWidget *parent,
                         std::shared_ptr<QWebEngineProfile> isolated = {})
      : Page(parent), isolated(std::move(isolated)) {
    privateMode = bool(this->isolated);
    layout()->addWidget(view);
    view->hide();
    setFocusProxy(view);
    doc->notify = [this](QString type) { record(type); };
    doc->settings()->setAttribute(QWebEngineSettings::FullScreenSupportEnabled,
                                  true);
    connect(view, &QWebEngineView::urlChanged, this,
            [this](const QUrl &value) { updatePageUri(value); });
    connect(view, &QWebEngineView::titleChanged, this,
            &QWidget::setWindowTitle);
    connect(view, &QWebEngineView::iconChanged, this, &QWidget::setWindowIcon);
    connect(view, &QWebEngineView::loadStarted, this, [this] {
      setWindowIcon({});
      hint->hide();
      view->show();
      started();
    });
    connect(doc, &QWebEnginePage::scrollPositionChanged, this,
            [this](QPointF pos) { setProperty("scroll", pos); });
    connect(view, &QWebEngineView::loadFinished, this, [this](bool ok) {
      setWindowIcon(ok ? view->icon() : QIcon{});
      if (auto pos = property("restoreScroll"); pos.isValid()) {
        setProperty("restoreScroll", {});
        if (ok)
          doc->runJavaScript(QString("window.scrollTo(%1,%2)")
                                 .arg(pos.toPointF().x())
                                 .arg(pos.toPointF().y()));
      }
      finished(ok, ok ? QString{} : tr("Load stopped or failed"));
    });
    connect(doc, &QWebEnginePage::renderProcessTerminated, this, [this] {
      cancelActions();
      cdp.reset();
      view->hide();
      hint->setText(tr("Page renderer stopped. Reload to try again."));
      hint->show();
      record("renderer_stopped");
      finished(false, hint->text());
    });
    for (auto action : {QWebEnginePage::Back, QWebEnginePage::Forward}) {
      connect(view->pageAction(action), &QAction::changed, this, [this] {
        canGoBack = view->history()->canGoBack();
        canGoForward = view->history()->canGoForward();
        emit changed();
      });
    }
    connect(doc, &QWebEnginePage::newWindowRequested, this,
            [this](QWebEngineNewWindowRequest &request) {
              const auto url = request.requestedUrl();
              if (!request.isUserInitiated() ||
                  (!url.isEmpty() && url != QUrl("about:blank") &&
                   !isWebAddress(url)))
                return;
              auto *child = dynamic_cast<WebEnginePage *>(
                  openChild(request.destination() ==
                            QWebEngineNewWindowRequest::InNewBackgroundTab));
              if (!child)
                return;
              child->hint->hide();
              child->view->show();
              request.openIn(child->doc);
            });
    connect(doc, &QWebEnginePage::windowCloseRequested, this, [this] {
      if (closingLoop) {
        approved = true;
        closingLoop->quit();
      } else {
        approved = true;
        emit closeRequested();
        approved = false;
      }
    });
    connect(doc, &QWebEnginePage::recentlyAudibleChanged, this,
            [this](bool playing) {
              audible = playing;
              emit changed();
            });
    connect(doc, &QWebEnginePage::audioMutedChanged, this, [this](bool value) {
      muted = value;
      emit changed();
    });
    connect(doc, &QWebEnginePage::fullScreenRequested, this,
            [this](QWebEngineFullScreenRequest request) {
              if (request.toggleOn() && !isVisible())
                return request.reject();
              request.accept();
              emit fullscreenRequested(request.toggleOn());
            });
    connect(doc, &QWebEnginePage::findTextFinished, this,
            [this](const QWebEngineFindTextResult &result) {
              emit findResult(QString("%1 / %2")
                                  .arg(result.activeMatch())
                                  .arg(result.numberOfMatches()));
            });
    connect(doc, &QWebEnginePage::printRequested, this,
            [this] { perform(Command::Print, {}); });
    connect(doc, &QWebEnginePage::pdfPrintingFinished, this,
            [this](const QString &, bool ok) {
              if (!ok)
                QMessageBox::warning(this, tr("Save PDF"),
                                     tr("Could not write PDF"));
            });
    connect(doc->profile(), &QWebEngineProfile::downloadRequested, this,
            [this](Download *request) {
              if (request->page() != doc || request->isSavePageDownload() ||
                  request->state() != Download::DownloadRequested)
                return;
              record("download");
              connect(request, &Download::stateChanged, this,
                      [this](Download::DownloadState state) {
                        if (state == Download::DownloadCompleted)
                          record("download_completed");
                        if (state == Download::DownloadCancelled ||
                            state == Download::DownloadInterrupted)
                          record("download_failed");
                      });
              download(request);
            });
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    connect(doc, &QWebEnginePage::permissionRequested, this,
            [this](QWebEnginePermission permission) {
              const auto type =
                  QMetaEnum::fromType<QWebEnginePermission::PermissionType>()
                      .valueToKey(int(permission.permissionType()));
              if (allow(permission.origin(), QString::fromLatin1(type)))
                permission.grant();
              else
                permission.deny();
            });
#else
    connect(doc, &QWebEnginePage::featurePermissionRequested, this,
            [this](QUrl origin, QWebEnginePage::Feature feature) {
              auto type =
                  QMetaEnum::fromType<QWebEnginePage::Feature>().valueToKey(
                      int(feature));
              doc->setFeaturePermission(
                  origin, feature,
                  allow(origin, QString::fromLatin1(type))
                      ? QWebEnginePage::PermissionGrantedByUser
                      : QWebEnginePage::PermissionDeniedByUser);
            });
#endif
  }
  ~WebEnginePage() override {
    cdp.close();
    delete view;
    delete doc;
  }
  Page *privateTab() override {
    return new WebEnginePage(nullptr, std::make_shared<QWebEngineProfile>());
  }
  Page *relatedTab() override { return new WebEnginePage(nullptr, isolated); }
  bool automationAvailable() const override {
    return WebEngineCdp::configured();
  }
  CdpChannel &cdpChannel() override { return cdp; }
  void load() override { view->load(pageUri()); }
  void back() override { view->back(); }
  void forward() override { view->forward(); }
  void reload() override { view->reload(); }
  void stop() override { view->stop(); }
  bool supports(Command) const override { return true; }
  void perform(Command op, const QString &value) override {
    switch (op) {
    case Command::Find:
    case Command::FindPrevious:
      doc->findText(value, op == Command::Find ? QWebEnginePage::FindFlags{}
                                               : QWebEnginePage::FindBackward);
      break;
    case Command::Zoom:
      view->setZoomFactor(zoom);
      break;
    case Command::Mute:
      doc->setAudioMuted(!muted);
      break;
    case Command::Print: {
      if (printing)
        break;
      auto printer = std::make_shared<QPrinter>(QPrinter::HighResolution);
      QPrintDialog dialog(printer.get(), this);
      if (dialog.exec() != QDialog::Accepted)
        break;
      printing = true;
      connect(
          view, &QWebEngineView::printFinished, this,
          [this, printer](bool ok) {
            printing = false;
            if (!ok)
              QMessageBox::warning(this, tr("Print"), tr("Printing failed"));
          },
          Qt::SingleShotConnection);
      view->print(printer.get());
      break;
    }
    case Command::Pdf: {
      const auto file = QFileDialog::getSaveFileName(this, tr("Save PDF"),
                                                     "page.pdf", "PDF (*.pdf)");
      if (!file.isEmpty())
        view->printToPdf(file);
      break;
    }
    case Command::Source:
      doc->toHtml([self = QPointer(this)](const QString &html) {
        if (!self)
          return;
        auto *source = new QPlainTextEdit(self);
        source->setWindowFlag(Qt::Window);
        source->setWindowTitle(tr("Page source"));
        source->setAttribute(Qt::WA_DeleteOnClose);
        source->setReadOnly(true);
        source->setPlainText(html);
        source->resize(920, 650);
        source->show();
      });
      break;
    case Command::Inspect: {
      if (!dev) {
        dev = new QWebEngineView(this);
        dev->setWindowFlag(Qt::Window);
        dev->resize(900, 650);
        dev->setAttribute(Qt::WA_DeleteOnClose);
        doc->setDevToolsPage(dev->page());
      }
      dev->show();
      dev->raise();
      break;
    }
    case Command::ExitFullscreen:
      doc->triggerAction(QWebEnginePage::ExitFullScreen);
      break;
    case Command::ClearData:
      doc->profile()->cookieStore()->deleteAllCookies();
      doc->profile()->clearHttpCache();
      doc->profile()->clearAllVisitedLinks();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
      for (auto permission : doc->profile()->listAllPermissions())
        permission.reset();
#endif
      break;
    }
  }

private:
  bool allow(const QUrl &origin, const QString &name) {
    record("permission");
    return isVisible() && isWebAddress(origin) &&
           QMessageBox::question(
               this, tr("Site permission"),
               tr("Allow %1 to use %2?").arg(origin.toDisplayString(), name),
               QMessageBox::Yes | QMessageBox::No,
               QMessageBox::No) == QMessageBox::Yes;
  }
  bool canClose() override {
    if (printing || closingLoop)
      return false;
    if (approved || !loaded || isAuthorization())
      return true;
    cancelActions();
    // The window contract is synchronous. Ask Chromium to run beforeunload,
    // including handlers in child frames, before the widget is detached.
    QEventLoop loop;
    closingLoop = &loop;
    doc->declined = [&loop] { loop.quit(); };
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    doc->triggerAction(QWebEnginePage::RequestClose);
    if (!approved)
      loop.exec(QEventLoop::ExcludeUserInputEvents);
    doc->declined = {};
    closingLoop = nullptr;
    return std::exchange(approved, false);
  }
  bool approved = false;
  bool printing = false;
  QEventLoop *closingLoop = nullptr;
  std::shared_ptr<QWebEngineProfile> isolated;
  Document *doc = new Document(
      isolated ? isolated.get() : QWebEngineProfile::defaultProfile(), this);
  QWebEngineView *view = new QWebEngineView(doc, this);
  QPointer<QWebEngineView> dev;
  WebEngineCdp cdp{doc};
};
} // namespace

Page *Page::create(QWidget *parent) { return new WebEnginePage(parent); }
} // namespace lyra::desktop::browser

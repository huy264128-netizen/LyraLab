#include "page.hpp"
#include "scriptPage.hpp"
#include "win/callback.hpp"
#include "win/cdp.hpp"
#include <QPlainTextEdit>
#include <QScopedValueRollback>
#include <QTimer>
#include <QUuid>

#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QPointer>
#include <QStandardPaths>
#include <WebView2.h>
#include <qt_windows.h>
#include <wrl/client.h>

namespace lyra::desktop::browser {
namespace {
QString takeString(LPWSTR value) {
  auto text = QString::fromWCharArray(value);
  CoTaskMemFree(value);
  return text;
}

// Qt and WebView2 share the UI thread. Balance even S_FALSE, which means
// another component has already initialized COM on the same apartment.
struct UiApartment {
  const HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  ~UiApartment() {
    if (SUCCEEDED(result))
      CoUninitialize();
  }
};

class EdgePage final : public Page {
public:
  using Page::Page;

  CdpChannel &cdpChannel() override { return cdp; }

  Page *privateTab() override {
    auto *child = new EdgePage(nullptr);
    child->privateMode = true;
    child->profile = QUuid::createUuid().toString(QUuid::Id128);
    return child;
  }
  Page *relatedTab() override {
    auto *child = new EdgePage(nullptr);
    child->privateMode = privateMode;
    child->profile = profile;
    return child;
  }
  bool supports(Command op) const override {
    if (op == Command::Pdf)
      return false;
    if (op == Command::Print)
      return bool(printing);
    if (op == Command::Mute || op == Command::ClearData)
      return bool(icons);
    return true;
  }
  void perform(Command op, const QString &value) override {
    if (!web)
      return;
    if (op == Command::Zoom)
      controller->put_ZoomFactor(zoom);
    if (op == Command::Mute && icons && SUCCEEDED(icons->put_IsMuted(!muted))) {
      muted = !muted;
      emit changed();
    }
    if (op == Command::Inspect)
      web->OpenDevToolsWindow();
    if (op == Command::Print && printing)
      printing->ShowPrintUI(COREWEBVIEW2_PRINT_DIALOG_KIND_BROWSER);
    if (op == Command::ExitFullscreen)
      web->ExecuteScript(
          L"if(document.fullscreenElement)document.exitFullscreen()", nullptr);
    if (op == Command::ClearData && icons) {
      ComPtr<ICoreWebView2Profile> data;
      ComPtr<ICoreWebView2Profile2> clear;
      if (SUCCEEDED(icons->get_Profile(data.GetAddressOf())) &&
          SUCCEEDED(data->QueryInterface(
              IID_ICoreWebView2Profile2,
              reinterpret_cast<void **>(clear.GetAddressOf())))) {
        auto completed =
            callback<ICoreWebView2ClearBrowsingDataCompletedHandler,
                     IID_ICoreWebView2ClearBrowsingDataCompletedHandler>(
                [self = QPointer(this)](HRESULT hr) {
                  if (self)
                    self->record(SUCCEEDED(hr) ? "cleared" : "clear_failed");
                });
        clear->ClearBrowsingDataAll(completed.Get());
      }
    }
    if (op == Command::Source) {
      evaluate("document.documentElement.outerHTML",
               [self = QPointer(this)](QVariant result) {
                 if (!self)
                   return;
                 auto *source = new QPlainTextEdit(self);
                 source->setWindowFlag(Qt::Window);
                 source->setWindowTitle(tr("Page source"));
                 source->setAttribute(Qt::WA_DeleteOnClose);
                 source->setReadOnly(true);
                 source->setPlainText(result.toString());
                 source->resize(920, 650);
                 source->show();
               });
    }
    if (op == Command::Find || op == Command::FindPrevious)
      evaluate(findScript(value, op == Command::FindPrevious),
               [self = QPointer(this)](QVariant found) {
                 if (self)
                   emit self->findResult(found.toBool() ? tr("Found")
                                                        : tr("No matches"));
               });
  }
  ~EdgePage() override {
    finishPopup(nullptr);
    cdp.close();
    if (controller)
      controller->Close();
  }

  void renderThumbnail(QSize target, ThumbnailCallback done) override {
    if (!web || hint->isVisible())
      return Page::renderThumbnail(target, std::move(done));

    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf())))
      return done({});
    auto ready = callback<ICoreWebView2CapturePreviewCompletedHandler,
                          IID_ICoreWebView2CapturePreviewCompletedHandler>(
        [stream, done](HRESULT hr) {
          HGLOBAL data = nullptr;
          if (FAILED(hr) || FAILED(GetHGlobalFromStream(stream.Get(), &data)))
            return done({});
          auto *bytes = static_cast<const uchar *>(GlobalLock(data));
          if (!bytes)
            return done({});
          auto image = QImage::fromData(bytes, GlobalSize(data), "PNG");
          GlobalUnlock(data);
          done(std::move(image));
        });
    if (FAILED(
            web->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG,
                                stream.Get(), ready.Get())))
      done({});
  }

  void load() override {
    if (web) {
      navigate();
      return;
    }
    ensureWeb();
  }

  void ensureWeb() {
    if (starting || web)
      return;
    if (FAILED(apartment.result)) {
      fail(apartment.result);
      return;
    }
    starting = true;
    const auto root =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto path = QDir(root).filePath(QStringLiteral("browser/webview2"));
    if (root.isEmpty() || !QDir().mkpath(path)) {
      fail(E_ACCESSDENIED);
      return;
    }
    auto ready = callback<
        ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
        IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
        [self = QPointer(this)](HRESULT hr, ICoreWebView2Environment *env) {
          if (!self)
            return;
          if (FAILED(hr) || !env)
            self->fail(hr);
          else
            self->createController(env);
        });
    const auto folder = QDir::toNativeSeparators(path).toStdWString();
    const auto hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, folder.c_str(), nullptr, ready.Get());
    if (FAILED(hr))
      fail(hr);
  }

  void back() override {
    if (web)
      web->GoBack();
  }
  void forward() override {
    if (web)
      web->GoForward();
  }
  void reload() override {
    if (web)
      web->Reload();
    else
      load();
  }
  void stop() override {
    if (web)
      web->Stop();
  }

private:
  void evaluate(const QString &script, std::function<void(QVariant)> done) {
    auto ready = callback<ICoreWebView2ExecuteScriptCompletedHandler,
                          IID_ICoreWebView2ExecuteScriptCompletedHandler>(
        [done](HRESULT hr, LPCWSTR value) {
          if (FAILED(hr) || !value)
            return done({});
          auto data = QJsonDocument::fromJson(
                          "[" + QString::fromWCharArray(value).toUtf8() + "]")
                          .array();
          done(data.isEmpty() ? QVariant{} : data.first().toVariant());
        });
    web->ExecuteScript(script.toStdWString().c_str(), ready.Get());
  }
  bool canClose() override {
    if (!web || scriptClosed)
      return true;
    if (checkingClose)
      return false;
    QScopedValueRollback guard(checkingClose, true);
    cancelActions();
    return confirmLeave(this, [this](const QString &script, auto done) {
      evaluate(script, done);
    });
  }
  void finishPopup(ICoreWebView2 *target) {
    if (!deferral)
      return;
    if (target)
      popupArgs->put_NewWindow(target);
    popupArgs->put_Handled(TRUE);
    deferral->Complete();
    deferral.Reset();
    popupArgs.Reset();
  }
  void fail(HRESULT hr) {
    cancelActions();
    finishPopup(nullptr);
    loaded = false;
    printing.Reset();
    environment.Reset();
    starting = false;
    loading = false;
    ++faviconRequest;
    setWindowIcon({});
    if (controller)
      controller->Close();
    icons.Reset();
    web.Reset();
    controller.Reset();
    hint->setText(tr("Cannot start WebView2 (0x%1). Check the WebView2 Runtime "
                     "and profile directory.")
                      .arg(quint32(hr), 8, 16, QChar('0')));
    hint->show();
    cdp.unavailable();
    emit changed();
  }

  void createController(ICoreWebView2Environment *env) {
    environment = env;
    starting = true;
    auto ready =
        callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
                 IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [self = QPointer(this)](HRESULT hr,
                                    ICoreWebView2Controller *value) {
              if (!self)
                return;
              if (FAILED(hr) || !value) {
                self->fail(hr);
                return;
              }
              self->controller = value;
              hr = value->get_CoreWebView2(self->web.GetAddressOf());
              if (SUCCEEDED(hr))
                hr = self->connectEvents();
              if (FAILED(hr)) {
                self->fail(hr);
                return;
              }
              self->starting = false;
              self->hint->hide();
              self->resizeView();
              value->put_IsVisible(self->isVisible());
              self->finishPopup(self->web.Get());
              if (!self->pageUri().isEmpty())
                self->navigate();
              if (self && self->web)
                self->cdp.ready(self->web.Get());
            });
    if (privateMode) {
      ComPtr<ICoreWebView2Environment10> env10;
      ComPtr<ICoreWebView2ControllerOptions> options;
      HRESULT hr =
          env->QueryInterface(IID_ICoreWebView2Environment10,
                              reinterpret_cast<void **>(env10.GetAddressOf()));
      if (SUCCEEDED(hr))
        hr = env10->CreateCoreWebView2ControllerOptions(options.GetAddressOf());
      if (SUCCEEDED(hr))
        hr = options->put_ProfileName(profile.toStdWString().c_str());
      if (SUCCEEDED(hr))
        hr = options->put_IsInPrivateModeEnabled(TRUE);
      if (SUCCEEDED(hr))
        hr = env10->CreateCoreWebView2ControllerWithOptions(
            reinterpret_cast<HWND>(winId()), options.Get(), ready.Get());
      if (FAILED(hr))
        fail(hr);
      return;
    }
    const auto hr = env->CreateCoreWebView2Controller(
        reinterpret_cast<HWND>(winId()), ready.Get());
    if (FAILED(hr))
      fail(hr);
  }

  void navigate() {
    const auto target = pageUri().toString(QUrl::FullyEncoded).toStdWString();
    auto hr = web->Navigate(target.c_str());
    if (FAILED(hr))
      fail(hr);
  }

  void updateFavicon() {
    const auto request = ++faviconRequest;
    setWindowIcon({});
    if (!icons)
      return;
    LPWSTR uri = nullptr;
    if (FAILED(icons->get_FaviconUri(&uri)) || takeString(uri).isEmpty())
      return;
    auto ready = callback<ICoreWebView2GetFaviconCompletedHandler,
                          IID_ICoreWebView2GetFaviconCompletedHandler>(
        [self = QPointer(this), request](HRESULT hr, IStream *stream) {
          if (!self || request != self->faviconRequest || FAILED(hr) || !stream)
            return;
          STATSTG stat{};
          if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) ||
              !stat.cbSize.QuadPart || stat.cbSize.QuadPart > 1024 * 1024)
            return;
          QByteArray png(stat.cbSize.LowPart, Qt::Uninitialized);
          ULONG read = 0;
          if (FAILED(stream->Read(png.data(), stat.cbSize.LowPart, &read)) ||
              read != stat.cbSize.LowPart)
            return;
          QPixmap pixmap;
          if (pixmap.loadFromData(png, "PNG"))
            self->setWindowIcon(QIcon(pixmap));
        });
    icons->GetFavicon(COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG, ready.Get());
  }

  HRESULT connectEvents() {
    EventRegistrationToken token{};
    const QPointer self(this);
    auto source = callback<ICoreWebView2SourceChangedEventHandler,
                           IID_ICoreWebView2SourceChangedEventHandler>(
        [self](ICoreWebView2 *sender, auto *) {
          LPWSTR value = nullptr;
          if (self && SUCCEEDED(sender->get_Source(&value)))
            self->updatePageUri(QUrl(takeString(value)));
        });
    auto titleChanged =
        callback<ICoreWebView2DocumentTitleChangedEventHandler,
                 IID_ICoreWebView2DocumentTitleChangedEventHandler>(
            [self](ICoreWebView2 *sender, auto *) {
              LPWSTR value = nullptr;
              if (self && SUCCEEDED(sender->get_DocumentTitle(&value)))
                self->setWindowTitle(takeString(value));
            });
    auto history = callback<ICoreWebView2HistoryChangedEventHandler,
                            IID_ICoreWebView2HistoryChangedEventHandler>(
        [self](ICoreWebView2 *sender, auto *) {
          if (!self)
            return;
          BOOL back = FALSE, forward = FALSE;
          sender->get_CanGoBack(&back);
          sender->get_CanGoForward(&forward);
          self->canGoBack = back;
          self->canGoForward = forward;
          emit self->changed();
        });
    auto started = callback<ICoreWebView2NavigationStartingEventHandler,
                            IID_ICoreWebView2NavigationStartingEventHandler>(
        [self](auto *, auto *) {
          if (self) {
            ++self->faviconRequest;
            self->setWindowIcon({});
            self->started();
          }
        });
    auto completed = callback<ICoreWebView2NavigationCompletedEventHandler,
                              IID_ICoreWebView2NavigationCompletedEventHandler>(
        [self](auto *, ICoreWebView2NavigationCompletedEventArgs *args) {
          if (self) {
            BOOL ok = FALSE;
            if (SUCCEEDED(args->get_IsSuccess(&ok)) && ok)
              self->updateFavicon();
            self->finished(ok, ok ? QString{} : tr("Load stopped or failed"));
          }
        });
    auto popup = callback<ICoreWebView2NewWindowRequestedEventHandler,
                          IID_ICoreWebView2NewWindowRequestedEventHandler>(
        [self](auto *, ICoreWebView2NewWindowRequestedEventArgs *args) {
          args->put_Handled(TRUE);
          BOOL user = FALSE;
          LPWSTR value = nullptr;
          if (!self || FAILED(args->get_IsUserInitiated(&user)) || !user ||
              FAILED(args->get_Uri(&value)))
            return;
          QUrl url(takeString(value));
          if (!url.isEmpty() && url != QUrl("about:blank") &&
              !isWebAddress(url))
            return;
          ComPtr<ICoreWebView2Deferral> wait;
          if (FAILED(args->GetDeferral(wait.GetAddressOf())))
            return;
          auto *child = dynamic_cast<EdgePage *>(self->openChild(false));
          if (!child || !self || !self->environment) {
            wait->Complete();
            return;
          }
          child->deferral = wait;
          child->popupArgs = args;
          child->createController(self->environment.Get());
        });
    auto close = callback<ICoreWebView2WindowCloseRequestedEventHandler,
                          IID_ICoreWebView2WindowCloseRequestedEventHandler>(
        [self](auto *, auto *) {
          if (self)
            QTimer::singleShot(0, self, [self] {
              self->scriptClosed = true;
              emit self->closeRequested();
            });
        });
    auto crashed = callback<ICoreWebView2ProcessFailedEventHandler,
                            IID_ICoreWebView2ProcessFailedEventHandler>(
        [self](auto *, ICoreWebView2ProcessFailedEventArgs *args) {
          COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
          if (!self || FAILED(args->get_ProcessFailedKind(&kind)))
            return;
          if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
              kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED)
            QTimer::singleShot(0, self, [self] {
              self->record("renderer_stopped");
              self->fail(E_FAIL);
            });
        });
    auto fullscreen =
        callback<ICoreWebView2ContainsFullScreenElementChangedEventHandler,
                 IID_ICoreWebView2ContainsFullScreenElementChangedEventHandler>(
            [self](ICoreWebView2 *sender, auto *) {
              BOOL active = FALSE;
              if (self &&
                  SUCCEEDED(sender->get_ContainsFullScreenElement(&active)))
                emit self->fullscreenRequested(active);
            });
    web->add_ContainsFullScreenElementChanged(fullscreen.Get(), &token);
    web->add_WindowCloseRequested(close.Get(), &token);
    web->add_ProcessFailed(crashed.Get(), &token);
    web->QueryInterface(IID_ICoreWebView2_16,
                        reinterpret_cast<void **>(printing.GetAddressOf()));
    // WebView2 receives keyboard input in a native child window. Forward
    // browser shortcuts to Qt after the synchronous COM callback returns.
    auto key = callback<ICoreWebView2AcceleratorKeyPressedEventHandler,
                        IID_ICoreWebView2AcceleratorKeyPressedEventHandler>(
        [self](auto *, ICoreWebView2AcceleratorKeyPressedEventArgs *args) {
          COREWEBVIEW2_KEY_EVENT_KIND kind{};
          UINT code = 0;
          if (!self || FAILED(args->get_KeyEventKind(&kind)) ||
              kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN ||
              FAILED(args->get_VirtualKey(&code)) ||
              (code != 'L' && code != 'T' && code != 'W' && code != 'H' &&
               code != 'D' && code != 'F' && code != 'U' && code != 'P') ||
              !(GetKeyState(VK_CONTROL) & 0x8000) ||
              (GetKeyState(VK_MENU) & 0x8000) ||
              (code != 'T' && (GetKeyState(VK_SHIFT) & 0x8000)))
            return;
          args->put_Handled(TRUE);
          QCoreApplication::postEvent(
              self, new QKeyEvent(QEvent::KeyPress, int(code),
                                  Qt::ControlModifier |
                                      ((GetKeyState(VK_SHIFT) & 0x8000)
                                           ? Qt::ShiftModifier
                                           : Qt::NoModifier)));
        });
    HRESULT hr = controller->add_AcceleratorKeyPressed(key.Get(), &token);
    if (SUCCEEDED(hr))
      hr = web->add_SourceChanged(source.Get(), &token);
    if (SUCCEEDED(hr))
      hr = web->add_DocumentTitleChanged(titleChanged.Get(), &token);
    if (SUCCEEDED(hr))
      hr = web->add_HistoryChanged(history.Get(), &token);
    if (SUCCEEDED(hr))
      hr = web->add_NavigationStarting(started.Get(), &token);
    if (SUCCEEDED(hr))
      hr = web->add_NavigationCompleted(completed.Get(), &token);
    if (SUCCEEDED(hr))
      hr = web->add_NewWindowRequested(popup.Get(), &token);
    // Older runtimes can still browse with the default page icon.
    if (SUCCEEDED(web->QueryInterface(
            IID_ICoreWebView2_15,
            reinterpret_cast<void **>(icons.GetAddressOf())))) {
      // Native WebView2 continues to own the progress/cancel UI. Defer the
      // save dialog until COM has unwound its event callback.
      auto download = callback<ICoreWebView2DownloadStartingEventHandler,
                               IID_ICoreWebView2DownloadStartingEventHandler>(
          [self](auto *, ICoreWebView2DownloadStartingEventArgs *args) {
            if (!self)
              return;
            self->record("download");
            ComPtr<ICoreWebView2DownloadOperation> job;
            if (SUCCEEDED(args->get_DownloadOperation(job.GetAddressOf()))) {
              auto state = callback<ICoreWebView2StateChangedEventHandler,
                                    IID_ICoreWebView2StateChangedEventHandler>(
                  [self](ICoreWebView2DownloadOperation *sender, auto *) {
                    COREWEBVIEW2_DOWNLOAD_STATE value{};
                    if (!self || FAILED(sender->get_State(&value)))
                      return;
                    if (value == COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED)
                      self->record("download_completed");
                    if (value == COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED)
                      self->record("download_failed");
                  });
              EventRegistrationToken observer{};
              job->add_StateChanged(state.Get(), &observer);
            }
            ComPtr<ICoreWebView2Deferral> wait;
            if (FAILED(args->GetDeferral(wait.GetAddressOf()))) {
              args->put_Cancel(TRUE);
              return;
            }
            ComPtr<ICoreWebView2DownloadStartingEventArgs> request = args;
            QTimer::singleShot(0, [self, request, wait] {
              LPWSTR value = nullptr;
              QString path;
              if (self && SUCCEEDED(request->get_ResultFilePath(&value)))
                path = QFileDialog::getSaveFileName(
                    nullptr, tr("Save download"), takeString(value));
              if (!self || path.isEmpty() ||
                  FAILED(request->put_ResultFilePath(
                      QDir::toNativeSeparators(path).toStdWString().c_str())))
                request->put_Cancel(TRUE);
              wait->Complete();
            });
          });
      icons->add_DownloadStarting(download.Get(), &token);
      auto icon = callback<ICoreWebView2FaviconChangedEventHandler,
                           IID_ICoreWebView2FaviconChangedEventHandler>(
          [self](auto *, auto *) {
            if (self && !self->loading)
              self->updateFavicon();
          });
      icons->add_FaviconChanged(icon.Get(), &token);
      auto sound =
          callback<ICoreWebView2IsDocumentPlayingAudioChangedEventHandler,
                   IID_ICoreWebView2IsDocumentPlayingAudioChangedEventHandler>(
              [self](auto *, auto *) {
                BOOL playing = FALSE;
                if (self && self->icons &&
                    SUCCEEDED(
                        self->icons->get_IsDocumentPlayingAudio(&playing))) {
                  self->audible = playing;
                  emit self->changed();
                }
              });
      icons->add_IsDocumentPlayingAudioChanged(sound.Get(), &token);
    }
    return hr;
  }

  void resizeView() {
    RECT bounds{};
    if (controller && GetClientRect(reinterpret_cast<HWND>(winId()), &bounds))
      controller->put_Bounds(bounds);
  }

  void resizeEvent(QResizeEvent *event) override {
    Page::resizeEvent(event);
    resizeView();
  }
  void showEvent(QShowEvent *event) override {
    Page::showEvent(event);
    if (controller)
      controller->put_IsVisible(TRUE);
  }
  void hideEvent(QHideEvent *event) override {
    if (controller)
      controller->put_IsVisible(FALSE);
    Page::hideEvent(event);
  }

  bool starting = false;
  quint64 faviconRequest = 0;
  UiApartment apartment;
  bool checkingClose = false;
  bool scriptClosed = false;
  QString profile;
  ComPtr<ICoreWebView2Environment> environment;
  ComPtr<ICoreWebView2_16> printing;
  ComPtr<ICoreWebView2NewWindowRequestedEventArgs> popupArgs;
  ComPtr<ICoreWebView2Deferral> deferral;
  ComPtr<ICoreWebView2Controller> controller;
  ComPtr<ICoreWebView2> web;
  ComPtr<ICoreWebView2_15> icons;
  EdgeCdp cdp{[this] { ensureWeb(); }};
};
} // namespace

Page *Page::create(QWidget *parent) { return new EdgePage(parent); }
} // namespace lyra::desktop::browser

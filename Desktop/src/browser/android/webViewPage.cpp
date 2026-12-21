#include "webViewPage.hpp"
#include "browser/documentScript.hpp"
#include "browser/scriptPage.hpp"
#include <QBuffer>
#include <QScopedValueRollback>

#include <QJsonDocument>
#include <QPointer>
#include <QWebViewSettings>
#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QFuture>
#include <QIcon>
#include <QJniEnvironment>
#include <QJniObject>
#endif

namespace lyra::desktop::browser {
namespace {
// Only fixed operations run in the main document. Serialize all arguments as
// data, including selectors and form text, even when they contain quotes.
QString scriptFor(WebViewAction action, const QJsonObject &args) {
  const char *body = nullptr;
  switch (action) {
  case WebViewAction::Screenshot:
    return {};
  case WebViewAction::Snapshot:
  case WebViewAction::Element:
  case WebViewAction::Extract:
  case WebViewAction::Wait:
    return "JSON.stringify(" + documentScript(args) + ")";
  case WebViewAction::Read:
    body = R"JS(
      const node = args.selector ? match() : document.body;
      if (!node) throw Error("No document body");
      const text = node.innerText ?? node.textContent ?? "";
      return {text: text.slice(0, 16000), truncated: text.length > 16000};
    )JS";
    break;
  case WebViewAction::Query:
    body = R"JS(
      const nodes = document.querySelectorAll(args.selector);
      const matches = [];
      for (let i = 0; i < Math.min(nodes.length, 50); ++i) {
        const node = nodes[i], box = node.getBoundingClientRect();
        matches.push({tag: node.localName, id: node.id.slice(0,128),
          text: (node.innerText ?? node.textContent ?? "").slice(0,256),
          label: (node.getAttribute("aria-label") || "").slice(0,128),
          href: (node.getAttribute("href") || "").slice(0,256),
          x: box.x, y: box.y, width: box.width, height: box.height});
      }
      return {count: nodes.length, matches};
    )JS";
    break;
  case WebViewAction::Click:
    body = R"JS(
      const node = match();
      if (node.matches(":disabled") || typeof node.click !== "function")
        throw Error("Element cannot be clicked");
      node.scrollIntoView({block:"center", behavior:"instant"});
      node.click();
      return {dispatched:true};
    )JS";
    break;
  case WebViewAction::Fill:
    body = R"JS(
      const node = match();
      if (!(node instanceof HTMLTextAreaElement ||
            (node instanceof HTMLInputElement &&
             ["text","search","url","tel","email"].includes(node.type)))
          || node.readOnly || node.matches(":disabled"))
        throw Error("Expected an editable text field");
      node.focus();
      const proto = node instanceof HTMLTextAreaElement ?
        HTMLTextAreaElement.prototype : HTMLInputElement.prototype;
      Object.getOwnPropertyDescriptor(proto,"value").set.call(node,args.text);
      node.dispatchEvent(new Event("input",{bubbles:true}));
      node.dispatchEvent(new Event("change",{bubbles:true}));
      if (node.value !== args.text) throw Error("Field value did not persist");
      return {filled:true};
    )JS";
    break;
  case WebViewAction::Scroll:
    body = R"JS(
      window.scrollBy({left:args.delta_x, top:args.delta_y, behavior:"instant"});
      return {x:window.scrollX, y:window.scrollY};
    )JS";
    break;
  default:
    throw std::logic_error("Unknown WebView action");
  }
  return QStringLiteral(R"JS(((args) => {
    try {
      if (!["http:", "https:"].includes(location.protocol))
        throw Error("Expected an HTTP(S) document");
      function match() {
        const node = document.querySelector(args.selector);
        if (!node) throw Error("No matching element");
        return node;
      }
      function run() {
  )JS") + QString::fromLatin1(body) +
         QStringLiteral(R"JS(
      }
      return JSON.stringify({result:run()});
    } catch(e) {
      return JSON.stringify({error:String(e.message).slice(0,512)});
    }
  })()JS") +
         QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)) +
         ')';
}

WebViewResult decode(const QVariant &value) {
  auto data = value.toString().toUtf8();
  // Some native backends return the JSON-quoted JS string.
  if (data.startsWith('"'))
    data = QJsonValue::fromJson(data).toString().toUtf8();
  const auto envelope = QJsonDocument::fromJson(data).object();
  if (envelope["error"].isString())
    return std::unexpected(envelope["error"].toString().toStdString());
  if (envelope["value"].isObject())
    return envelope["value"].toObject();
  if (!envelope["result"].isObject())
    return std::unexpected("Invalid WebView script response");
  return envelope["result"].toObject();
}

void reply(WebViewCallback done, WebViewResult result) {
  try {
    done(std::move(result));
  } catch (...) {
    qWarning("WebView callback failed");
  }
}
} // namespace

Page *Page::create(QWidget *parent) { return new WebViewPage(parent); }

WebViewPage::WebViewPage(QWidget *parent) : Page(parent) {
  auto &ui = reflected.wrapped_object();
  ui.page = this;
  ui.view = new QWebView();
  using Attribute = QWebViewSettings::WebAttribute;
  ui.view->settings()->setAttribute(Attribute::AllowFileAccess, false);
  ui.view->settings()->setAttribute(Attribute::LocalContentCanAccessFileUrls,
                                    false);
  ui.view->settings()->setAttribute(Attribute::JavaScriptEnabled, true);
  ui.container = QWidget::createWindowContainer(ui.view, this);
  layout()->addWidget(ui.container);
  ui.container->hide();
  setFocusProxy(ui.container);
  connect(ui.view, &QWebView::titleChanged, this, &QWidget::setWindowTitle);
  connect(ui.view, &QWebView::urlChanged, this,
          [this](const QUrl &url) { reflected.onUrl(url); });
  connect(
      ui.view, &QWebView::loadingChanged, this,
      [this](const QWebViewLoadingInfo &info) { reflected.onLoading(info); });
  timeout.setSingleShot(true);
  connect(&timeout, &QTimer::timeout, this,
          [this] { cancelPending("WebView operation timed out"); });
}

WebViewPage::~WebViewPage() { onClosing(); }

void WebViewPage::onClosing() {
  if (closed)
    return;
  closed = true;
  emit closingTab();
  cancelPending("WebView tab closed");
}

void WebViewPage::beginNavigation() {
#ifdef Q_OS_ANDROID
  ++faviconRequest;
  setWindowIcon({});
#endif
  ++navigation;
  if (!loading)
    started();
  // A fragment or pushState traversal can change the URL without emitting
  // loadingChanged. Only commit a different, already complete document URL.
  const auto previous = reflected.wrapped_object().view->url();
  const auto token = navigation;
  if (!previous.isEmpty())
    QTimer::singleShot(100, this, [this, previous, token] {
      auto *view = reflected.wrapped_object().view;
      if (closed || navigation != token || !loading || view->isLoading() ||
          view->url() == previous)
        return;
      const auto target = view->url();
      view->runJavaScript(
          "document.readyState === 'complete' ? location.href : ''",
          [self = QPointer(this), target, token](const QVariant &value) {
            if (!self || self->closed || self->navigation != token ||
                !self->loading)
              return;
            auto url = value.toString();
            if (url.startsWith('"'))
              url = QJsonValue::fromJson(url.toUtf8()).toString();
            auto *view = self->reflected.wrapped_object().view;
            if (QUrl(url) != target || view->url() != target ||
                view->isLoading())
              return;
            self->reflected.onUrl(target);
            self->finished(true);
          });
    });
  cancelPending("WebView document changed");
}

#ifdef Q_OS_ANDROID
namespace {
QFuture<QVariant> webViewImage(const char *method, QUrl address, QSize target) {
  using Android = QNativeInterface::QAndroidApplication;
  const auto url = address.toString(QUrl::FullyEncoded);
  return Android::runOnAndroidMainThread([method, url, target]() -> QVariant {
    const QJniObject context = Android::context();
    const auto pixels = QJniObject::callStaticObjectMethod(
        "org/lyralab/desktop/WebViewThumbnail", method,
        "(Landroid/content/Context;Ljava/lang/String;II)[I", context.object(),
        QJniObject::fromString(url).object(), target.width(), target.height());
    if (!pixels.isValid())
      return {};
    QJniEnvironment env;
    QImage image(target, QImage::Format_ARGB32);
    if (image.isNull())
      return {};
    env->GetIntArrayRegion(pixels.object<jintArray>(), 0,
                           target.width() * target.height(),
                           reinterpret_cast<jint *>(image.bits()));
    return image;
  });
}
} // namespace

void WebViewPage::renderThumbnail(QSize target, ThumbnailCallback done) {
  if (hint->isVisible())
    return Page::renderThumbnail(target, std::move(done));
  webViewImage("capture", pageUri(), target)
      .then(this, [done = std::move(done)](const QVariant &image) {
        done(image.value<QImage>());
      });
}

void WebViewPage::showEvent(QShowEvent *event) {
  Page::showEvent(event);
  if (loaded && !testAttribute(Qt::WA_SetWindowIcon))
    readFavicon(true);
}

void WebViewPage::readFavicon(bool retry) {
  if (!isVisible() || !loaded || closed)
    return;
  const auto request = ++faviconRequest;
  webViewImage("favicon", pageUri(), {32, 32})
      .then(this, [this, request, retry](const QVariant &result) {
        if (closed || request != faviconRequest)
          return;
        const auto image = result.value<QImage>();
        if (!image.isNull())
          setWindowIcon(QIcon(QPixmap::fromImage(image)));
        else if (retry) {
          // Android can deliver the favicon after the page finishes loading.
          QTimer::singleShot(500, this, [this, request] {
            if (request == faviconRequest)
              readFavicon(false);
          });
        }
      });
}
#endif

bool WebViewPage::canClose() {
  if (checkingClose)
    return false;
  QScopedValueRollback guard(checkingClose, true);
  cancelActions();
  return confirmLeave(this, [this](auto script, auto done) {
    reflected.wrapped_object().view->runJavaScript(script, done);
  });
}
bool WebViewPage::supports(Command op) const {
  return op == Command::Find || op == Command::FindPrevious ||
         op == Command::ClearData || op == Command::Zoom;
}
void WebViewPage::perform(Command op, const QString &value) {
  auto *view = reflected.wrapped_object().view;
  if (op == Command::ClearData)
    view->deleteAllCookies();
  else if (op == Command::Zoom)
    view->runJavaScript("document.documentElement.style.zoom=" +
                        QString::number(zoom));
  else if (op == Command::Find || op == Command::FindPrevious)
    view->runJavaScript(findScript(value, op == Command::FindPrevious),
                        [self = QPointer(this)](const QVariant &found) {
                          if (self)
                            emit self->findResult(found.toBool()
                                                      ? tr("Found")
                                                      : tr("No matches"));
                        });
}
void WebViewPage::load() {
  beginNavigation();
  auto &ui = reflected.wrapped_object();
  hint->hide();
  ui.container->show();
  ui.view->setUrl(pageUri());
}

void WebViewPage::back() {
  if (canGoBack) {
    beginNavigation();
    reflected.wrapped_object().view->goBack();
  }
}

void WebViewPage::forward() {
  if (canGoForward) {
    beginNavigation();
    reflected.wrapped_object().view->goForward();
  }
}

void WebViewPage::reload() {
  beginNavigation();
  reflected.wrapped_object().view->reload();
}

void WebViewPage::stop() { reflected.wrapped_object().view->stop(); }

void WebViewElements::onUrl(QUrl url) {
  page->updatePageUri(url);
  page->canGoBack = view->canGoBack();
  page->canGoForward = view->canGoForward();
  emit page->changed();
}

void WebViewElements::onLoading(QWebViewLoadingInfo info) {
  using Status = QWebViewLoadingInfo::LoadStatus;
  if (info.status() == Status::Started)
    page->beginNavigation();
  else {
    ++page->navigation;
    page->finished(info.status() == Status::Succeeded, info.errorString());
#ifdef Q_OS_ANDROID
    if (page->loaded)
      page->readFavicon(true);
#endif
  }
  page->canGoBack = view->canGoBack();
  page->canGoForward = view->canGoForward();
  emit page->changed();
}

void WebViewElements::execute(WebViewAction action, QJsonObject args,
                              PageLease lease, WebViewCallback done) {
  if (page->closed || page->checkingClose || lease.expired() ||
      (page->paused && action != WebViewAction::State))
    return done(std::unexpected("Page access revoked"));
  switch (action) {
  case WebViewAction::State:
    return done(page->state());
  case WebViewAction::Navigate:
    if (!page->requestPageUri(addressUrl(args["url"].toString())))
      return done(std::unexpected("Expected an HTTP(S) address"));
    break;
  case WebViewAction::Back:
    if (!page->canGoBack)
      return done(std::unexpected("No previous page"));
    page->back();
    break;
  case WebViewAction::Forward:
    if (!page->canGoForward)
      return done(std::unexpected("No next page"));
    page->forward();
    break;
  case WebViewAction::Reload:
    if (!isWebAddress(page->pageUri()))
      return done(std::unexpected("No page to reload"));
    page->reload();
    break;
  case WebViewAction::Stop:
    page->stop();
    break;
  default:
    if (!page->loaded || !isWebAddress(page->pageUri()))
      return done(std::unexpected("Wait for an HTTP(S) document to load"));
    if (action == WebViewAction::Wait)
      args["action"] = "wait";
    if (action == WebViewAction::Snapshot)
      args["action"] = "snapshot";
    auto script = scriptFor(action, args);
    page->requests.push_back({++page->sequence,
                              std::move(script),
                              lease,
                              std::move(done),
                              action,
                              QDeadlineTimer(10000),
                              {},
                              {},
                              page->visibility});
    if (page->requests.size() == 1)
      page->runNext();
    return;
  }
  done(QJsonObject{{"accepted", true}});
}

void WebViewPage::cancelPending(const char *reason) {
  timeout.stop();
  auto pending = std::exchange(requests, {});
  for (auto &request : pending)
    reply(std::move(request.done), std::unexpected(reason));
}

void WebViewPage::runNext() {
  if (requests.empty())
    return;
  const auto &request = requests.front();
  if (request.lease.expired())
    return finish(request.id, std::unexpected("Page access revoked"));
  if (request.deadline.hasExpired())
    return finish(request.id, std::unexpected("WebView operation timed out"));
  timeout.start(int(request.deadline.remainingTime()));
#ifdef Q_OS_ANDROID
  if (request.action == WebViewAction::Screenshot) {
    if (!isVisible() || request.visibility != visibility || size().isEmpty())
      return finish(request.id,
                    std::unexpected("A visible web page is required"));
    auto target = size() * devicePixelRatioF();
    if (target.width() > 2048 || target.height() > 2048)
      target.scale(2048, 2048, Qt::KeepAspectRatio);
    webViewImage("capture", pageUri(), target)
        .then(this, [this, id = request.id,
                     epoch = visibility](const QVariant &value) {
          if (requests.empty() || requests.front().id != id)
            return;
          try {
            QBuffer bytes;
            bytes.open(QIODevice::WriteOnly);
            if (epoch != visibility || !isVisible() ||
                !value.value<QImage>().save(&bytes, "PNG"))
              return finish(id, std::unexpected(
                                    "Visible WebView changed or unavailable"));
            finish(id, QJsonObject{{"data", QString::fromLatin1(
                                                bytes.data().toBase64())}});
          } catch (...) {
            finish(id, std::unexpected("WebView screenshot failed"));
          }
        });
    return;
  }
#endif
  reflected.wrapped_object().view->runJavaScript(
      request.script,
      [self = QPointer(this), id = request.id](const QVariant &value) {
        if (!self)
          return;
        try {
          self->finish(id, decode(value));
        } catch (...) {
          if (self)
            self->finish(id, std::unexpected("WebView operation failed"));
        }
      });
}

void WebViewPage::finish(quint64 id, WebViewResult result) {
  if (requests.empty() || requests.front().id != id)
    return;
  timeout.stop();
  auto &current = requests.front();
  if (result && current.action == WebViewAction::Wait &&
      !current.lease.expired()) {
    bool ok = result->value("ok").toBool();
    if (result->contains("stamp")) {
      const auto stamp = result->take("stamp");
      if (!ok || stamp != current.stamp) {
        current.stamp = stamp;
        current.settling.setRemainingTime(400);
        ok = false;
      } else
        ok = current.settling.hasExpired();
    }
    if (!ok) {
      QTimer::singleShot(100, this, [this, id] {
        if (!requests.empty() && requests.front().id == id)
          runNext();
      });
      return;
    }
  }
  auto request = std::move(requests.front());
  requests.pop_front();
  const QPointer self(this);
  const bool more = !requests.empty();
  if (request.lease.expired())
    result = std::unexpected("Page access revoked");
  reply(std::move(request.done), std::move(result));
  if (self && more)
    runNext();
}

} // namespace lyra::desktop::browser

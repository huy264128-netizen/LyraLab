#pragma once

#include "browser/page.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QDeadlineTimer>
#include <QJsonObject>
#include <QTimer>
#include <QWebView>
#include <QWebViewLoadingInfo>
#include <deque>
#include <expected>
#include <functional>
#include <memory>

namespace lyra::desktop::browser {

enum class WebViewAction {
  State,
  Navigate,
  Back,
  Forward,
  Reload,
  Stop,
  Read,
  Query,
  Click,
  Fill,
  Scroll,
  Snapshot,
  Element,
  Extract,
  Wait,
  Screenshot
};

using WebViewResult = std::expected<QJsonObject, std::string>;
using WebViewCallback = std::function<void(WebViewResult)>;
using PageLease = std::weak_ptr<const void>;

class WebViewPage;

struct WebViewElements {
  WebViewPage *page = nullptr;
  QWebView *view = nullptr;
  QWidget *container = nullptr;

  void onLoading(QWebViewLoadingInfo info);
  void onUrl(QUrl url);
  void execute(WebViewAction action, QJsonObject args, PageLease lease,
               WebViewCallback done);
};

using ReflectedWebViewElements = maotl::reflectable<WebViewElements>;

class WebViewPage final : public Page {
  Q_OBJECT
public:
  explicit WebViewPage(QWidget *parent);
  ~WebViewPage() override;
  void back() override;
  void forward() override;
  void reload() override;
  void stop() override;
  void cancelActions() override { cancelPending("Browser action cancelled"); }
  void pauseAutomation(bool pause) override {
    Page::pauseAutomation(pause);
    if (pause)
      cancelActions();
  }
  bool supports(Command command) const override;
  void perform(Command command, const QString &value) override;
  bool canClose() override;
  void execute(WebViewAction action, QJsonObject args, PageLease lease,
               WebViewCallback done) {
    reflected.execute(action, std::move(args), std::move(lease),
                      std::move(done));
  }

private:
  friend struct WebViewElements;
  struct Request {
    quint64 id;
    QString script;
    PageLease lease;
    WebViewCallback done;
    WebViewAction action;
    QDeadlineTimer deadline;
    QJsonValue stamp;
    QDeadlineTimer settling;
    quint64 visibility;
  };
#ifdef Q_OS_ANDROID
  void renderThumbnail(QSize target, ThumbnailCallback done) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override {
    ++visibility;
    Page::hideEvent(event);
  }
  void readFavicon(bool retry);
  quint64 faviconRequest = 0;
#endif
  void load() override;
  void onClosing() override;
  void beginNavigation();
  void cancelPending(const char *reason);
  void runNext();
  void finish(quint64 id, WebViewResult result);

  std::deque<Request> requests;
  quint64 sequence = 0;
  quint64 navigation = 0;
  quint64 visibility = 0;
  bool checkingClose = false;
  bool closed = false;
  QTimer timeout;
  ReflectedWebViewElements reflected{};
};

} // namespace lyra::desktop::browser

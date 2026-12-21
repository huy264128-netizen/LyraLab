#pragma once

#include "address.hpp"
#ifndef LYRALAB_USE_WEBVIEW
#include "cdp/controller.hpp"
#endif
#include "page/page.hpp"
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPointer>
#include <QUrl>
#include <QVBoxLayout>
#include <functional>

namespace lyra::desktop::browser {

// Native view adapter. Each tab owns its renderer and its navigation state.
class Page : public TypedPage<PageType::Web> {
  Q_OBJECT
public:
  explicit Page(QWidget *parent) : TypedPage(parent, PageUriMode::Editable) {
    connect(this, &Page::pageUriChanged, this, [this] {
      record("url");
      emit changed();
    });
    connect(this, &QWidget::windowTitleChanged, this, &Page::changed);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    hint->setAlignment(Qt::AlignCenter);
    hint->setWordWrap(true);
    hint->setText(tr("<h1>Lyra<span style='color:#677ce6'>Lab</span></h1>"
                     "<p>Enter a web address to get started</p>"));
    layout->addWidget(hint);
  }
  static Page *create(QWidget *parent);

#ifndef LYRALAB_USE_WEBVIEW
  WebController controllerQueue{};
  void updateSnapshot(QJsonObject &result, std::weak_ptr<const void> lease,
                      bool changes, const QString &scope) {
    const auto items = result["items"].toArray();
    if (changes && !previousLease.expired() &&
        !lease.owner_before(previousLease) &&
        !previousLease.owner_before(lease) && previousDoc == document &&
        scope == previousScope) {
      QJsonArray delta, removed;
      for (int i = 0; i < items.size(); ++i)
        if (i >= previousItems.size() || items[i] != previousItems[i])
          delta.append(items[i]);
      for (int i = items.size(); i < previousItems.size(); ++i)
        removed.append(i + 1);
      result["items"] = delta;
      result["removed"] = removed;
      result["incremental"] = true;
    }
    previousLease = lease;
    previousItems = items;
    previousDoc = document;
    previousScope = scope;
  }

private:
  std::weak_ptr<const void> previousLease;
  QJsonArray previousItems;
  quint64 previousDoc = 0;
  QString previousScope;

public:
  virtual CdpChannel &cdpChannel() = 0;
  virtual bool automationAvailable() const { return true; }
  virtual void pauseAutomation(bool pause) { controllerQueue.setPaused(pause); }
  bool automationPaused() const { return controllerQueue.paused(); }
#else
  virtual void pauseAutomation(bool pause) { paused = pause; }
  bool automationPaused() const { return paused; }
  bool paused = false;
#endif
  virtual void back() = 0;
  virtual void forward() = 0;
  virtual void reload() = 0;
  virtual void stop() = 0;

  QMetaObject::Connection closeObserver;
  bool canGoBack = false;
  bool canGoForward = false;
  bool loading = false;
  bool loaded = false;
  bool pinned = false;
  bool privateMode = false;
  bool muted = false;
  bool audible = false;
  double zoom = 1;
  quint64 document = 0;
  QString lastError;
  enum class Command {
    Find,
    FindPrevious,
    Zoom,
    Mute,
    Print,
    Pdf,
    Source,
    Inspect,
    ClearData,
    ExitFullscreen
  };
  virtual bool supports(Command) const { return false; }
  virtual void perform(Command, const QString &) {}
  virtual Page *privateTab() { return nullptr; }
  virtual Page *relatedTab() { return create(nullptr); }
  virtual void cancelActions() {
#ifndef LYRALAB_USE_WEBVIEW
    controllerQueue.cancel("Browser action cancelled");
#endif
  }
  void record(QString event, QJsonObject data = {}) {
    data["event"] = event;
    data["sequence"] = qint64(++sequence);
    data["document"] = qint64(document);
    if (events.size() == 64)
      events.removeFirst();
    events.append(data);
  }
  QJsonObject state(qint64 after = 0) const {
    QJsonArray recent;
    for (const auto &e : events)
      if (e.toObject()["sequence"].toInteger() > after)
        recent.append(e);
    return {{"url", displayUri().toString()},
            {"title", pageTitle()},
            {"ready", loaded && !loading},
            {"loading", loading},
            {"error", lastError},
            {"document", qint64(document)},
            {"can_go_back", canGoBack},
            {"can_go_forward", canGoForward},
            {"paused", automationPaused()},
            {"events", recent},
            {"sequence", qint64(sequence)}};
  }
  void started() {
    loading = true;
    loaded = false;
    lastError.clear();
    ++document;
    record("navigation");
    emit changed();
  }
  void finished(bool success, QString error = {}) {
    loading = false;
    loaded = success;
    lastError = std::move(error);
    record(success ? "loaded" : "failed", {{"error", lastError}});
    emit changed();
  }
  Page *openChild(bool background) {
    Page *child = nullptr;
    emit childRequested(background, child);
    if (child)
      record("popup", {{"page_id", qint64(child->pageId())}});
    return child;
  }

private:
  QJsonArray events;
  quint64 sequence = 0;
  bool applyPageUri(const QUrl &value) final {
    if (!isWebAddress(value))
      return false;
    loaded = false;
    updatePageUri(value);
    load();
    return true;
  }
  virtual void load() = 0;
#ifndef LYRALAB_USE_WEBVIEW
  void onClosing() override {
    controllerQueue.cancel("Browser tab closed");
    cdpChannel().close();
    emit closingTab();
  }
#endif

protected:
  QLabel *hint = new QLabel(this);

signals:
  void changed();
  void closingTab();
  void childRequested(bool background, Page *&child);
  void closeRequested();
  void findResult(QString text);
  void fullscreenRequested(bool enabled);
  void newTabRequested(QUrl url);
};

} // namespace lyra::desktop::browser

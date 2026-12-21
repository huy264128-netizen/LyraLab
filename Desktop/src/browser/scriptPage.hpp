#pragma once
#include "page.hpp"
#include <QEventLoop>
#include <QJsonDocument>
#include <QMessageBox>
#include <QTimer>

namespace lyra::desktop::browser {
// WebView adapters without a synchronous native close veto. A probe must
// never outlive its loop, even when a renderer returns after the timeout.
inline bool confirmLeave(Page *page, auto evaluate) {
  if (!page->loaded || page->isAuthorization())
    return true;
  QEventLoop loop;
  bool dirty = true;
  QPointer<Page> owner(page);
  QTimer::singleShot(2500, &loop, &QEventLoop::quit);
  evaluate(QStringLiteral(R"JS((()=>{
    const event = new Event("beforeunload",{cancelable:true});
    return !window.dispatchEvent(event) || !event.returnValue;
  })())JS"),
           [guard = QPointer(&loop), &dirty](const QVariant &result) {
             if (!guard)
               return;
             dirty = result.toString() != "false";
             guard->quit();
           });
  loop.exec(QEventLoop::ExcludeUserInputEvents);
  return owner &&
         (!dirty || QMessageBox::question(
                        owner, Page::tr("Leave page?"),
                        Page::tr("Changes may not be saved. Close this tab?"),
                        QMessageBox::Yes | QMessageBox::No,
                        QMessageBox::No) == QMessageBox::Yes);
}
inline QString findScript(const QString &text, bool backward) {
  QJsonArray args{text, false, backward, true};
  return "window.find(..." +
         QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)) +
         ")";
}
} // namespace lyra::desktop::browser

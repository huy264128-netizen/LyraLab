#include "address.hpp"
#include "cdp/tools.hpp"

namespace lyra::desktop::browser {

void CdpToolsImpl::call(std::string method, QJsonObject params,
                        CdpCallback done) {
  if (!channel) {
    done(std::unexpected("Browser tab closed"));
    return;
  }
  channel->request(std::move(method), std::move(params), std::move(done),
                   guard);
}

void CdpToolsImpl::navigate(std::string url, CdpCallback done) {
  const auto target = addressUrl(QString::fromStdString(url));
  if (target.isEmpty()) {
    done(std::unexpected("Expected an HTTP or HTTPS address"));
    return;
  }
  call("Page.navigate", {{"url", target.toString(QUrl::FullyEncoded)}},
       [done = std::move(done)](CdpResult result) {
         if (result && result->contains("errorText"))
           done(std::unexpected(
               result->value("errorText").toString().toStdString()));
         else
           done(std::move(result));
       });
}

void CdpToolsImpl::reload(bool ignoreCache, CdpCallback done) {
  call("Page.reload", {{"ignoreCache", ignoreCache}}, std::move(done));
}

void CdpToolsImpl::stopLoading(CdpCallback done) {
  call("Page.stopLoading", {}, std::move(done));
}

void CdpToolsImpl::getNavigationHistory(CdpCallback done) {
  call("Page.getNavigationHistory", {}, std::move(done));
}

void CdpToolsImpl::navigateToHistoryEntry(int entryId, CdpCallback done) {
  call("Page.navigateToHistoryEntry", {{"entryId", entryId}}, std::move(done));
}

void CdpToolsImpl::getLayoutMetrics(CdpCallback done) {
  call("Page.getLayoutMetrics", {}, std::move(done));
}

void CdpToolsImpl::captureScreenshot(CdpCallback done) {
  call("Page.captureScreenshot", {{"format", "png"}}, std::move(done));
}

} // namespace lyra::desktop::browser

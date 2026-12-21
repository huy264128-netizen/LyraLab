#include "cdp/tools.hpp"

namespace lyra::desktop::browser {

void CdpToolsImpl::node(std::string method, int nodeId, QJsonObject params,
                        CdpCallback done) {
  if (nodeId <= 0) {
    done(std::unexpected("Expected a positive DOM node ID"));
    return;
  }
  params.insert("nodeId", nodeId);
  call(std::move(method), std::move(params), std::move(done));
}

void CdpToolsImpl::getDocument(CdpCallback done) {
  call("DOM.getDocument", {{"depth", 1}}, std::move(done));
}

void CdpToolsImpl::querySelector(int nodeId, std::string selector,
                                 CdpCallback done) {
  node("DOM.querySelector", nodeId,
       {{"selector", QString::fromStdString(selector)}}, std::move(done));
}

void CdpToolsImpl::querySelectorAll(int nodeId, std::string selector,
                                    CdpCallback done) {
  node("DOM.querySelectorAll", nodeId,
       {{"selector", QString::fromStdString(selector)}}, std::move(done));
}

void CdpToolsImpl::getOuterHTML(int nodeId, CdpCallback done) {
  node("DOM.getOuterHTML", nodeId, {}, std::move(done));
}

void CdpToolsImpl::getBoxModel(int nodeId, CdpCallback done) {
  node("DOM.getBoxModel", nodeId, {}, std::move(done));
}

void CdpToolsImpl::focus(int nodeId, CdpCallback done) {
  node("DOM.focus", nodeId, {}, std::move(done));
}

void CdpToolsImpl::scrollIntoView(int nodeId, CdpCallback done) {
  node("DOM.scrollIntoViewIfNeeded", nodeId, {}, std::move(done));
}

void CdpToolsImpl::getAccessibilityTree(CdpCallback done) {
  call("Accessibility.getFullAXTree", {}, std::move(done));
}

} // namespace lyra::desktop::browser

#pragma once

#include "channel.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QPointer>

namespace lyra::desktop::browser {

// Copyable handle to one tab. All calls and callbacks run on the GUI thread.
// The callback receives the CDP result object, without the transport envelope.
class CdpToolsImpl {
public:
  explicit CdpToolsImpl(CdpChannel *channel, CdpGuard guard = {})
      : channel(channel), guard(std::move(guard)) {}

  void navigate(std::string url, CdpCallback done);
  void reload(bool ignoreCache, CdpCallback done);
  void stopLoading(CdpCallback done);
  void getNavigationHistory(CdpCallback done);
  void navigateToHistoryEntry(int entryId, CdpCallback done);
  void getLayoutMetrics(CdpCallback done);
  void captureScreenshot(CdpCallback done);

  void getDocument(CdpCallback done);
  void querySelector(int nodeId, std::string selector, CdpCallback done);
  void querySelectorAll(int nodeId, std::string selector, CdpCallback done);
  void getOuterHTML(int nodeId, CdpCallback done);
  void getBoxModel(int nodeId, CdpCallback done);
  void focus(int nodeId, CdpCallback done);
  void scrollIntoView(int nodeId, CdpCallback done);
  void getAccessibilityTree(CdpCallback done);

  // Coordinates and wheel deltas use CSS pixels relative to the viewport.
  void moveMouse(double x, double y, CdpCallback done);
  void click(double x, double y, CdpCallback done);
  void scroll(double x, double y, double deltaX, double deltaY,
              CdpCallback done);
  void insertText(std::string text, CdpCallback done);
  void pressKey(std::string key, CdpCallback done);

  void gesture(QJsonObject options, CdpCallback done);
  void keyboard(QJsonObject options, CdpCallback done);
  void inspectPage(QJsonObject options, CdpCallback done);
  void capture(QJsonObject options, CdpCallback done);
  void setFiles(int nodeId, QString path, CdpCallback done);

private:
  QPointer<CdpChannel> channel;
  CdpGuard guard;
  void call(std::string method, QJsonObject params, CdpCallback done);
  void node(std::string method, int nodeId, QJsonObject params,
            CdpCallback done);
  void pair(std::string method, QJsonObject params, QString release,
            CdpCallback done);
};

using CdpTools = maotl::reflectable<CdpToolsImpl, "CdpTools">;

} // namespace lyra::desktop::browser

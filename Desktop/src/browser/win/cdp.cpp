#include "win/cdp.hpp"
#include "win/callback.hpp"
#include <QJsonDocument>
#include <QPointer>
#include <WebView2.h>

namespace lyra::desktop::browser {

void EdgeCdp::ready(ICoreWebView2 *view) {
  web = view;
  flush();
}

void EdgeCdp::unavailable() {
  web = nullptr;
  failPending("WebView2 is unavailable");
}

void EdgeCdp::send(int id, const std::string &method,
                   const QJsonObject &params) {
  auto handler =
      callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler,
               IID_ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
          [self = QPointer(this), id](HRESULT hr, LPCWSTR json) {
            if (!self || !self->pending(id))
              return;
            if (FAILED(hr) || !json) {
              self->complete(id, std::unexpected("WebView2 CDP call failed: " +
                                                 std::to_string(hr)));
              return;
            }
            const auto response =
                QJsonDocument::fromJson(QString::fromWCharArray(json).toUtf8());
            if (response.isObject())
              self->complete(id, response.object());
            else
              self->complete(id,
                             std::unexpected("Invalid WebView2 CDP response"));
          });
  const auto name = QString::fromStdString(method).toStdWString();
  const auto arguments =
      QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact))
          .toStdWString();
  const auto hr = web->CallDevToolsProtocolMethod(
      name.c_str(), arguments.c_str(), handler.Get());
  if (FAILED(hr))
    complete(id, std::unexpected("Cannot dispatch " + method + ": " +
                                 std::to_string(hr)));
}

} // namespace lyra::desktop::browser

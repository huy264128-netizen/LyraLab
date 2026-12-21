#pragma once

#include "cdp/channel.hpp"

struct ICoreWebView2;

namespace lyra::desktop::browser {

class EdgeCdp final : public CdpChannel {
public:
  explicit EdgeCdp(std::function<void()> start) : start(std::move(start)) {}
  void ready(ICoreWebView2 *view);
  void unavailable();

private:
  bool isReady() const override { return web != nullptr; }
  void open() override { start(); }
  void send(int id, const std::string &method,
            const QJsonObject &params) override;
  std::function<void()> start;
  ICoreWebView2 *web = nullptr;
};

} // namespace lyra::desktop::browser

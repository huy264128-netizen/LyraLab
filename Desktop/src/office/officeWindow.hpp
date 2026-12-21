#pragma once
#include "window/window.hpp"

namespace lyra::desktop {
std::unique_ptr<Page> makeOfficePage(PageType type);

class OfficeWindow final : public Window {
public:
  explicit OfficeWindow(PageType initial);
  static bool supports(PageType type);

private:
  std::unique_ptr<Page> makePage(PageType type) override {
    return makeOfficePage(type);
  }
  bool acceptsPage(const Page &page) const override;
};
} // namespace lyra::desktop

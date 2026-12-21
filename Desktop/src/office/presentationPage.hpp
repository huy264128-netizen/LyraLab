#pragma once
#include "office/filePanel.hpp"
#include "page/page.hpp"

namespace lyra::desktop {
class PresentationPage final : public TypedPage<PageType::Presentation> {
  Q_OBJECT
public:
  explicit PresentationPage(QWidget *parent = nullptr);

  bool selectFile(const QString &path) { return reflected.selectFile(path); }

private:
  bool canClose() override { return reflected.canClose(); }
  ReflectedFilePanelElements reflected{};
};
} // namespace lyra::desktop

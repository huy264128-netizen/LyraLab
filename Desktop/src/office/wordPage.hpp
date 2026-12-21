#pragma once
#include "office/filePanel.hpp"
#include "page/page.hpp"

namespace lyra::desktop {
class WordPage final : public TypedPage<PageType::Word> {
  Q_OBJECT
public:
  explicit WordPage(QWidget *parent = nullptr);

  bool selectFile(const QString &path) { return reflected.selectFile(path); }

private:
  bool canClose() override { return reflected.canClose(); }
  ReflectedFilePanelElements reflected{};
};
} // namespace lyra::desktop

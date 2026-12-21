#pragma once
#include "office/filePanel.hpp"
#include "page/page.hpp"

namespace lyra::desktop {
class PdfPage final : public TypedPage<PageType::Pdf> {
  Q_OBJECT
public:
  explicit PdfPage(QWidget *parent = nullptr);

  static bool createBlank(const QString &path);
  bool selectFile(const QString &path) { return reflected.selectFile(path); }

private:
  bool canClose() override { return reflected.canClose(); }
  ReflectedFilePanelElements reflected{};
};
} // namespace lyra::desktop

#pragma once
#include "offlineEditor.hpp"
#include "page/page.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QPointer>
class QLabel;
namespace lyra::desktop {
struct FilePanelElements {
  Page *page = nullptr;
  QWidget *picker = nullptr;
  QLabel *status = nullptr;
  OfficeFormat format;
  QString filter;
  QPointer<OfflineEditor> editor;
  std::function<void(const QString &)> failure;
  bool createFile(const QString &path);
  bool selectFile(const QString &path);
  bool canClose();
  void onFailure(const QString &reason);
};
using ReflectedFilePanelElements = maotl::reflectable<FilePanelElements>;

void setupFilePanel(Page &page, ReflectedFilePanelElements &panel,
                    OfficeFormat format, const QString &filter);
} // namespace lyra::desktop

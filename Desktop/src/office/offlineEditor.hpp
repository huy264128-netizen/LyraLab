#pragma once
#include <QWidget>
#include <memory>

namespace lyra::desktop {
struct OfficeFormat {
  QString extension;
  QString documentType;
  QString frame;
  int outputFormat;
  bool (*createBlank)(const QString &path) = nullptr;
};

QString officeRoot();
QString officeFonts();
QString officeUnavailable();

class OfflineEditor final : public QWidget {
  Q_OBJECT
public:
  OfflineEditor(OfficeFormat format, QString file, QWidget *parent);
  ~OfflineEditor() override;
  void start();
  bool canClose();
signals:
  void openFailed(const QString &reason);
  void ready();
  void saved(bool success);

private:
  struct Session;
  std::unique_ptr<Session> session;
};
} // namespace lyra::desktop

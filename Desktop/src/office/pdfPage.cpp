#include "pdfPage.hpp"
#include "window/layout.hpp"
#include <QFile>
#include <QPainter>
#include <QPdfWriter>

namespace lyra::desktop {
// The distribution's new.pdf is an OFORM package, not a plain PDF.
bool PdfPage::createBlank(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
    return false;
  bool ok = false;
  {
    QPdfWriter writer(&file);
    writer.setPageSize(QPageSize(QPageSize::A4));
    QPainter painter(&writer);
    ok = painter.isActive() && painter.end();
  }
  if (ok && file.flush() && file.size() > 0 && file.error() == QFile::NoError)
    return true;
  file.remove();
  return false;
}

PdfPage::PdfPage(QWidget *parent) : TypedPage(parent) {
  setWindowTitle(officePageName(type));
  setupFilePanel(
      *this, reflected,
      OfficeFormat{"pdf", "pdf", "pdfeditor", 513, &PdfPage::createBlank},
      tr("PDF (*.pdf)"));
}
} // namespace lyra::desktop

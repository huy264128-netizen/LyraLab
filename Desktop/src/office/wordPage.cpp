#include "wordPage.hpp"
#include "window/layout.hpp"

namespace lyra::desktop {
WordPage::WordPage(QWidget *parent) : TypedPage(parent) {
  setWindowTitle(officePageName(type));
  setupFilePanel(*this, reflected,
                 OfficeFormat{"docx", "word", "documenteditor", 65},
                 tr("Word document (*.docx)"));
}
} // namespace lyra::desktop

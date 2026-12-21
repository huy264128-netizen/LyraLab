#include "spreadsheetPage.hpp"
#include "window/layout.hpp"

namespace lyra::desktop {
SpreadsheetPage::SpreadsheetPage(QWidget *parent) : TypedPage(parent) {
  setWindowTitle(officePageName(type));
  setupFilePanel(*this, reflected,
                 OfficeFormat{"xlsx", "cell", "spreadsheeteditor", 257},
                 tr("Spreadsheet (*.xlsx)"));
}
} // namespace lyra::desktop

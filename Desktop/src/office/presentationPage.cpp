#include "presentationPage.hpp"
#include "window/layout.hpp"

namespace lyra::desktop {
PresentationPage::PresentationPage(QWidget *parent) : TypedPage(parent) {
  setWindowTitle(officePageName(type));
  setupFilePanel(*this, reflected,
                 OfficeFormat{"pptx", "slide", "presentationeditor", 129},
                 tr("Presentation (*.pptx)"));
}
} // namespace lyra::desktop

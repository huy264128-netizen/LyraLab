#include "officeWindow.hpp"
#include "pdfPage.hpp"
#include "presentationPage.hpp"
#include "spreadsheetPage.hpp"
#include "wordPage.hpp"
#include <QMenu>
#include <QShortcut>
#include <algorithm>

namespace lyra::desktop {
OfficeWindow::OfficeWindow(PageType initial) {
  setWindowTitle(tr("LyraLab Office"));
  resize(1120, 800);
  auto *menu = new QMenu(this);
  for (auto type : officePageTypes)
    menu->addAction(pageIcon(type), officePageName(type), this,
                    [this, type] { createPage(type); });
  auto *add = newPageAction();
  add->setText(tr("New Office tab"));
  add->setVisible(true);
  add->setShortcut(QKeySequence::AddTab);
  connect(add, &QAction::triggered, this,
          [menu] { menu->popup(QCursor::pos()); });
  connect(new QShortcut(QKeySequence::Close, this), &QShortcut::activated, this,
          [this] {
            if (auto *page = currentPage())
              closePage(page->pageId());
          });
  createPage(initial);
}
bool OfficeWindow::supports(PageType type) {
  return std::ranges::find(officePageTypes, type) != officePageTypes.end();
}
bool OfficeWindow::acceptsPage(const Page &page) const {
  return supports(page.pageType());
}
std::unique_ptr<Page> makeOfficePage(PageType type) {
  switch (type) {
  case PageType::Word:
    return std::make_unique<WordPage>();
  case PageType::Spreadsheet:
    return std::make_unique<SpreadsheetPage>();
  case PageType::Presentation:
    return std::make_unique<PresentationPage>();
  case PageType::Pdf:
    return std::make_unique<PdfPage>();

  default:
    return {};
  }
}
} // namespace lyra::desktop

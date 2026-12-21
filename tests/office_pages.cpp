#include "office/officeWindow.hpp"
#include "office/pdfPage.hpp"
#include "office/presentationPage.hpp"
#include "office/spreadsheetPage.hpp"
#include "office/wordPage.hpp"
#include <QApplication>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QPointer>
#include <QPushButton>
#include <QTemporaryDir>
#include <iostream>

using namespace lyra::desktop;

template <class T>
bool verifyFile(Page *base, const QString &path, const QString &wrong) {
  auto *page = qobject_cast<T *>(base);
  return page && page->pageType() == T::type &&
         page->pageUriMode() == PageUriMode::Hidden && page->selectFile(path) &&
         !page->selectFile(wrong) &&
         page->pageTitle() == QFileInfo(path).fileName() &&
         !page->requestPageUri(QUrl::fromLocalFile(wrong)) &&
         page->pageUri().isEmpty();
}

int main(int argc, char **argv) {
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  QTemporaryDir dir;
  const auto doc = dir.filePath("文档.DOCX");
  const auto sheet = dir.filePath("budget.xlsx");
  const auto slides = dir.filePath("slides.pptx");
  const auto pdf = dir.filePath("notes.pdf");
  for (const auto &path : {doc, sheet, slides, pdf})
    if (!QFile(path).open(QIODevice::WriteOnly))
      return 1;

  OfficeWindow window(WordPage::type);
  auto *word = window.currentPage();
  auto *second = window.findPage(window.createPage(WordPage::type));
  const auto x = window.createPage(SpreadsheetPage::type);
  const auto p = window.createPage(PresentationPage::type);
  const auto f = window.createPage(PdfPage::type);
  if (window.pageIds().size() != 5 || window.createPage(PageType::Web) ||
      window.createPage(PageType::Chat) ||
      !verifyFile<WordPage>(word, doc, sheet) ||
      !verifyFile<SpreadsheetPage>(window.findPage(x), sheet, slides) ||
      !verifyFile<PresentationPage>(window.findPage(p), slides, pdf) ||
      !verifyFile<PdfPage>(window.findPage(f), pdf, doc) || !second ||
      second->pageTitle() == word->pageTitle() || !window.activatePage(x) ||
      !window.closePage(p) || window.currentPage() != window.findPage(x) ||
      window.findPage(p)) {
    std::cerr << "Office page type, file isolation or tab lifecycle failed\n";
    return 1;
  }

  auto *choose = second->findChild<QPushButton *>();
  if (!choose)
    return 1;
  if (!officeUnavailable().isEmpty())
    return 0;
  choose->click();
  QPointer<QFileDialog> dialog = second->findChild<QFileDialog *>();
  if (!dialog || !window.closePage(second->pageId()))
    return 1;
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  if (dialog)
    return 1;
}

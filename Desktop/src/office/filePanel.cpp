#include "filePanel.hpp"
#include "window/layout.hpp"
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace lyra::desktop {
namespace {
QString blank(const QString &extension) {
  const auto root = officeRoot();
  for (const auto &locale :
       {QLocale::system().name().replace('_', '-'), QStringLiteral("default"),
        QStringLiteral("en-US")}) {
    auto path = root + "/converter/empty/" + locale + "/new." + extension;
    if (QFileInfo(path).isFile())
      return path;
  }
  return {};
}
} // namespace
bool FilePanelElements::selectFile(const QString &path) {
  if (editor)
    return false;
  QFileInfo info(path);
  if (!info.isFile() || !info.isReadable() ||
      info.suffix().compare(format.extension, Qt::CaseInsensitive) != 0) {
    status->setText(
        QObject::tr("Choose a readable .%1 file.").arg(format.extension));
    return false;
  }
  editor = new OfflineEditor(format, info.absoluteFilePath(), page);
  QObject::connect(editor, &OfflineEditor::openFailed, page, failure);
  page->layout()->addWidget(editor);
  picker->hide();
  page->setWindowTitle(info.fileName());
  editor->show();
  QTimer::singleShot(0, editor, &OfflineEditor::start);
  return true;
}
bool FilePanelElements::canClose() { return !editor || editor->canClose(); }
void FilePanelElements::onFailure(const QString &reason) {
  if (!editor)
    return;
  editor->hide();
  editor->deleteLater();
  editor = nullptr;
  picker->show();
  page->setWindowTitle(officePageName(page->pageType()));
  status->setText(reason);
}
bool FilePanelElements::createFile(const QString &path) {
  if (QFileInfo(path).suffix().compare(format.extension, Qt::CaseInsensitive) !=
          0 ||
      !(format.createBlank ? format.createBlank(path)
                           : QFile::copy(blank(format.extension), path))) {
    status->setText(
        QObject::tr("Could not create the file. Choose an unused .%1 filename.")
            .arg(format.extension));
    return false;
  }
  return true;
}

void setupFilePanel(Page &page, ReflectedFilePanelElements &panel,
                    OfficeFormat format, const QString &filter) {
  auto &ui = panel.wrapped_object();
  ui.page = &page;
  ui.failure = [&panel](const QString &reason) { panel.onFailure(reason); };
  ui.format = format;
  ui.filter = filter;
  auto *outer = new QVBoxLayout(&page);
  outer->setContentsMargins(0, 0, 0, 0);
  ui.picker = new QWidget(&page);
  outer->addWidget(ui.picker);
  auto *layout = new QVBoxLayout(ui.picker);
  layout->setSpacing(14);
  layout->addStretch();
  auto *icon = new QLabel(&page);
  icon->setPixmap(pageIcon(page.pageType()).pixmap(56, 56));
  layout->addWidget(icon, 0, Qt::AlignHCenter);
  auto *heading = new QLabel(page.windowTitle(), &page);
  auto font = heading->font();
  font.setBold(true);
  font.setPointSize(16);
  heading->setFont(font);
  layout->addWidget(heading, 0, Qt::AlignHCenter);
  ui.status = new QLabel(filter, &page);
  ui.status->setTextFormat(Qt::PlainText);
  ui.status->setWordWrap(true);
  layout->addWidget(ui.status, 0, Qt::AlignHCenter);
  auto add = [&](QString text) {
    auto *button = new QPushButton(text, &page);
    button->setMinimumWidth(240);
    layout->addWidget(button, 0, Qt::AlignHCenter);
    return button;
  };
  // The tab can be closed by the Agent while a file dialog is open.
  auto choose = [&page, &panel](bool create) {
    auto &state = panel.wrapped_object();
    auto *dialog = new QFileDialog(&page,
                                   create ? QObject::tr("Create a new file")
                                          : QObject::tr("Choose file"),
                                   {}, state.filter);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(create ? QFileDialog::AnyFile
                               : QFileDialog::ExistingFile);
    if (create) {
      dialog->setAcceptMode(QFileDialog::AcceptSave);
      dialog->setDefaultSuffix(state.format.extension);
      dialog->setOption(QFileDialog::DontConfirmOverwrite);
    }
    QObject::connect(dialog, &QFileDialog::fileSelected, &page,
                     [&panel, create](const QString &path) {
                       if (!path.isEmpty() &&
                           (!create || panel.createFile(path)))
                         panel.selectFile(path);
                     });
    dialog->open();
  };
  QObject::connect(add(QObject::tr("Choose file…")), &QPushButton::clicked,
                   &page, [choose] { choose(false); });
  if (format.createBlank || !blank(format.extension).isEmpty())
    QObject::connect(add(QObject::tr("Create new file…")),
                     &QPushButton::clicked, &page, [choose] { choose(true); });
  const auto reason = officeUnavailable();
  if (!reason.isEmpty()) {
    ui.status->setText(reason);
    for (auto *button : ui.picker->findChildren<QPushButton *>())
      button->setEnabled(false);
  }
  layout->addStretch();
}
} // namespace lyra::desktop

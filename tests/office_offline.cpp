#include "office/officeWindow.hpp"
#include "office/pdfPage.hpp"
#include "office/presentationPage.hpp"
#include "office/spreadsheetPage.hpp"
#include "office/wordPage.hpp"
#include <QApplication>
#include <QFile>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>
#include <QWebEngineFrame>
#include <QWebEngineView>
#include <QWindow>

using namespace lyra::desktop;
int main(int argc, char **argv) {
  qputenv("QT_WIDGETS_RHI", "1");
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  const auto ext = app.arguments().value(1);
  auto src = officeRoot() + "/converter/empty/default/new." + ext;

  if (!officeUnavailable().isEmpty() || (ext != "pdf" && !QFile::exists(src))) {
    qWarning() << officeUnavailable() << src;
    return 77;
  }
  QTemporaryDir dir;
  auto path = dir.filePath("编辑." + ext);
  if (!dir.isValid() ||
      !(ext == "pdf" ? PdfPage::createBlank(path) : QFile::copy(src, path)))
    return 1;
  std::unique_ptr<OfficeWindow> window;
  int initial = 0, saves = 0;
  const QByteArray external("changed by another writer");
  bool checkConflict = false;
  std::function<void(bool)> open = [&](bool reopen) {
    auto create = [&]<class T>() {
      window = std::make_unique<OfficeWindow>(T::type);
      window->resize(1200, 800);
      window->show();
      auto *page = qobject_cast<T *>(window->currentPage());
      if (!page || !page->selectFile(path))
        window.reset();
    };
    if (ext == "docx")
      create.operator()<WordPage>();
    if (ext == "xlsx")
      create.operator()<SpreadsheetPage>();
    if (ext == "pptx")
      create.operator()<PresentationPage>();
    if (ext == "pdf")
      create.operator()<PdfPage>();
    if (!window) {
      app.exit(2);
      return;
    }
    const QPointer<QWindow> handle = window->windowHandle();
    const auto id = window->winId();
    auto *editor = window->findChild<OfflineEditor *>();
    QObject::connect(editor, &OfflineEditor::openFailed, &app,
                     [&](QString reason) {
                       qWarning() << reason;
                       app.exit(3);
                     });
    QObject::connect(editor, &OfflineEditor::saved, &app, [&, reopen](bool ok) {
      qInfo() << ext << "saved" << ok;
      if (checkConflict) {
        QFile target(path);
        app.exit(!ok && target.open(QIODevice::ReadOnly) &&
                         target.readAll() == external
                     ? 0
                     : 9);
        return;
      }
      if (!ok || reopen) {
        app.exit(4);
        return;
      }
      if (++saves == 1) {
        QTimer::singleShot(400, &app, [&] {
          for (auto frame : window->findChild<QWebEngineView *>()
                                ->page()
                                ->mainFrame()
                                .children()) {
            if (!frame.url().path().endsWith("/main/index.html"))
              continue;
            QString change = "ed.asc_AddPage(1)";
            if (ext == "docx")
              change = "ed.asc_EditSelectAll();ed.asc_AddText('第二次保存')";
            if (ext == "xlsx")
              change = "ed.asc_addWorksheet('Again')";
            if (ext == "pptx")
              change = "ed.AddSlide()";
            frame.runJavaScript("(()=>{const ed=Asc.editor||window.editor;" +
                                change +
                                ";setTimeout(()=>ed.asc_Save(false),600)})()");
          }
        });
        return;
      }
      QTimer::singleShot(200, &app, [&] {
        window.reset();
        open(true);
      });
    });
    QObject::connect(
        editor, &OfflineEditor::ready, &app, [&, reopen, editor, handle, id] {
          if (!handle || window->windowHandle() != handle ||
              window->winId() != id) {
            qWarning() << "Opening the editor recreated the native window";
            app.exit(12);
            return;
          }
          qInfo() << ext << "ready" << reopen;
          QTimer::singleShot(400, editor, [&, reopen, editor] {
            auto *view = editor->findChild<QWebEngineView *>();
            if (!view || view->geometry() != editor->contentsRect()) {
              app.exit(11);
              return;
            }
            const auto frames = view->page()->mainFrame().children();
            for (auto frame : frames) {
              if (!frame.url().path().endsWith("/main/index.html"))
                continue;
              QString read = "return ed.getCountPages()";
              QString change = "ed.asc_AddPage(1)";
              if (ext == "docx") {
                read = "ed.asc_EditSelectAll();return "
                       "ed.asc_GetSelectedText().trim()";
                change = "ed.asc_AddText('LyraLab 离线')";
              }
              if (ext == "xlsx") {
                read = "return ed.asc_getWorksheetsCount()";
                change = "ed.asc_addWorksheet('LyraLab')";
              }
              if (ext == "pptx")
                change = "ed.AddSlide()";
              auto script =
                  "(()=>{const ed=Asc.editor||window.editor;" + read + "})()";
              frame.runJavaScript(script, [&, reopen, frame, change](
                                              const QVariant &result) mutable {
                qInfo() << ext << "read" << result;
                if (!result.isValid()) {
                  app.exit(5);
                  return;
                }
                if (reopen) {
                  const bool ok =
                      ext == "docx"
                          ? result.toString() == QStringLiteral("第二次保存")
                          : result.toInt() == initial + 2;
                  if (ok && ext == "docx") {
                    QFile target(path);
                    if (!target.open(QIODevice::WriteOnly |
                                     QIODevice::Truncate) ||
                        target.write(external) != external.size()) {
                      app.exit(10);
                      return;
                    }
                    target.close();
                    checkConflict = true;
                    frame.runJavaScript(
                        "(()=>{const "
                        "ed=Asc.editor||window.editor;ed.asc_AddText('不可覆盖'"
                        ");"
                        "setTimeout(()=>ed.asc_Save(false),600)})()");
                    return;
                  }
                  app.exit(ok ? 0 : 6);
                  return;
                }
                initial = result.toInt();
                frame.runJavaScript(
                    "(()=>{const ed=Asc.editor||window.editor;" + change +
                    ";setTimeout(()=>ed.asc_Save(false),600)})()");
              });
              return;
            }
            app.exit(7);
          });
        });
  };
  QTimer::singleShot(0, &app, [&] { open(false); });
  QTimer::singleShot(30000, &app, [&] { app.exit(8); });
  return app.exec();
}

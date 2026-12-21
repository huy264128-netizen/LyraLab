#include "offlineEditor.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QStandardPaths>
#ifdef LYRALAB_OFFICE_WEBENGINE
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QWebEngineFrame>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInterceptor>
#include <QWebEngineView>
#include <QXmlStreamWriter>
#endif

namespace lyra::desktop {
QString officeRoot() {
  return QCoreApplication::applicationDirPath() + "/onlyoffice";
}
QString officeFonts() {
  // AllFonts.js and font_selection.bin both contain machine-specific paths.
  static const auto directory = [] {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(officeRoot().toUtf8());
    QFile manifest(officeRoot() + "/sources.lock");
    if (manifest.open(QIODevice::ReadOnly))
      hash.addData(&manifest);
    hash.addData(QFontDatabase::families().join('\n').toUtf8());
    const auto cache =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cache.isEmpty())
      return QString{};
    return cache + "/office/fonts/" +
           QString::fromLatin1(hash.result().toHex());
  }();
  return directory;
}
namespace {
QString executable(const QString &name) {
  auto path = officeRoot() + "/converter/" + name;
#ifdef Q_OS_WIN
  path += ".exe";
#endif
  return path;
}
QString converter() { return executable("x2t"); }
bool fontsReady(const QString &path) {
  return QFileInfo(path + "/AllFonts.js").size() > 0 &&
         QFileInfo(path + "/font_selection.bin").size() > 0;
}
QString entry() {
  return officeRoot() + "/editors/web-apps/apps/api/documents/index.html";
}
} // namespace
QString officeUnavailable() {
#ifndef LYRALAB_OFFICE_WEBENGINE
  return QObject::tr(
      "Embedded editing requires a build with Qt WebEngine 6.8 or later.");
#else
  if (!QFileInfo::exists(entry()) || !QFileInfo(converter()).isExecutable() ||
      !QFileInfo(executable("allfontsgen")).isExecutable() ||
      !QFileInfo::exists(officeRoot() + "/converter/DoctRenderer.config") ||
      !QFileInfo::exists(officeRoot() + "/sources.lock"))
    return QObject::tr("Embedded ONLYOFFICE resources are missing from the "
                       "application directory.");
  if (officeFonts().isEmpty())
    return QObject::tr("No writable font cache directory.");
  return {};
#endif
}
#ifdef LYRALAB_OFFICE_WEBENGINE
namespace {
QString url(const QString &file) {
  return QUrl::fromLocalFile(file).toString(QUrl::FullyEncoded);
}
QByteArray digest(const QString &path) {
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
    return {};
  return hash.result();
}
class LocalFiles final : public QWebEngineUrlRequestInterceptor {
public:
  QString frame, binary, media;
  QStringList roots;
  void interceptRequest(QWebEngineUrlRequestInfo &request) override {
    const auto target = request.requestUrl();
    const auto file = target.toLocalFile();
    using Info = QWebEngineUrlRequestInfo;
    if (request.resourceType() == Info::ResourceTypeMainFrame ||
        request.resourceType() == Info::ResourceTypeSubFrame) {
      const auto expected =
          request.resourceType() == Info::ResourceTypeMainFrame ? entry()
                                                                : frame;
      request.block(file != expected && target.toString() != "about:blank");
      return;
    }
    if (target.scheme() == "data" || target.scheme() == "blob" ||
        target.scheme() == "about")
      return;
    if (!target.isLocalFile() || !target.host().isEmpty()) {
      request.block(true);
      return;
    }
    if (file.startsWith(officeRoot() + "/editors/") &&
        file.endsWith("/AllFonts.js")) {
      request.redirect(QUrl::fromLocalFile(officeFonts() + "/AllFonts.js"));
      return;
    }
    auto path = QFileInfo(file).canonicalFilePath();
    if (!path.isEmpty()) {
      for (const auto &root : roots)
        if (path.startsWith(root))
          return;
      if (path == binary && request.resourceType() == Info::ResourceTypeXhr)
        return;
      if (path.startsWith(media) &&
          (request.resourceType() == Info::ResourceTypeImage ||
           request.resourceType() == Info::ResourceTypeXhr ||
           request.resourceType() == Info::ResourceTypeMedia))
        return;
    }
    request.block(true);
  }
};
class EditorPage final : public QWebEnginePage {
public:
  using QWebEnginePage::QWebEnginePage;
  QStringList chooseFiles(FileSelectionMode, const QStringList &,
                          const QStringList &) override {
    return {};
  }
  bool acceptNavigationRequest(const QUrl &target, NavigationType type,
                               bool) override {
    return type != NavigationTypeLinkClicked && type != NavigationTypeReload &&
           (target.isLocalFile() || target.toString() == "about:blank");
  }
};
} // namespace
struct OfflineEditor::Session : QObject {
  OfflineEditor *owner;
  OfficeFormat format;
  QString file, source, binary, output;
  QByteArray fingerprint;
  QTemporaryDir dir;
  LocalFiles filter;
  QWebEngineProfile profile;
  QWebEngineView *view = nullptr;
  EditorPage *page = nullptr;
  QLabel *loading;
  int startupRetries = 0;
  QTimer poll, timeout;
  QProcess process;
  std::unique_ptr<QTemporaryDir> generatingFonts;
  bool loaded = false, busy = false, reading = false, dirty = false,
       failed = false, asking = false;
  Session(OfflineEditor *editor, OfficeFormat spec, QString path)
      : owner(editor), format(std::move(spec)), file(std::move(path)) {
    auto *layout = new QVBoxLayout(owner);
    layout->setContentsMargins(0, 0, 0, 0);
    loading = new QLabel(tr("Opening…"), owner);
    loading->setAlignment(Qt::AlignCenter);
    layout->addWidget(loading);
    connect(&poll, &QTimer::timeout, this, [this] { read(); });
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this, [this] {
      if (process.state() != QProcess::NotRunning)
        process.kill();
      else
        fail(tr("ONLYOFFICE timed out."));
    });
    auto env = QProcessEnvironment::systemEnvironment();
#ifdef Q_OS_LINUX
    env.insert("LD_LIBRARY_PATH", officeRoot() + "/converter");
#endif
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(dir.path());
    connect(&process, &QProcess::errorOccurred, this, [this](auto error) {
      if (error == QProcess::FailedToStart)
        fail(tr("Unable to start %1.")
                 .arg(QFileInfo(process.program()).fileName()));
    });
    connect(&process, &QProcess::finished, this,
            [this](int code, QProcess::ExitStatus exit) {
              if (generatingFonts) {
                timeout.stop();
                auto temp = std::move(generatingFonts);
                // Concurrent sessions generate privately. Only publish a
                // complete pair.
                if (!code && exit == QProcess::NormalExit &&
                    fontsReady(temp->path()) &&
                    QDir().rename(temp->path(), officeFonts()))
                  temp->setAutoRemove(false);
                if (!fontsReady(officeFonts())) {
                  fail(tr("Could not generate the local font cache."));
                  return;
                }
                openSource();
                return;
              }
              if (code || exit != QProcess::NormalExit ||
                  QFileInfo(output).size() <= 0) {
                fail(tr("Conversion failed (%1).").arg(code));
                return;
              }
              if (!loaded)
                load();
              else
                commit();
            });
  }
  ~Session() override {
    failed = true;
    process.disconnect(this);
    if (process.state() != QProcess::NotRunning) {
      process.kill();
      process.waitForFinished();
    }
    delete view;
  }
  void start() {
    auto reason = officeUnavailable();
    if (!reason.isEmpty()) {
      fail(reason);
      return;
    }
    if (!dir.isValid()) {
      fail(tr("Cannot create document workspace."));
      return;
    }
    if (fontsReady(officeFonts())) {
      openSource();
      return;
    }
    auto parent = QFileInfo(officeFonts()).absolutePath();
    if (!QDir().mkpath(parent)) {
      fail(tr("Cannot create font cache."));
      return;
    }
    generatingFonts = std::make_unique<QTemporaryDir>(parent + "/build-XXXXXX");
    if (!generatingFonts->isValid()) {
      fail(tr("Cannot prepare fonts."));
      return;
    }
    const auto target = generatingFonts->path();
    loading->setText(tr("Preparing fonts…"));
    timeout.start(120000);
    process.start(executable("allfontsgen"),
                  {"--use-system=1", "--input=" + officeRoot() + "/fonts",
                   "--allfonts=" + target + "/AllFonts.js",
                   "--selection=" + target + "/font_selection.bin",
                   "--images=" + target});
  }
  void openSource() {
    loading->setText(tr("Opening…"));
    source = dir.filePath("input." + format.extension);
    if (QFileInfo(file).isSymLink() || !QFile::copy(file, source) ||
        (fingerprint = digest(source)).isEmpty()) {
      fail(tr("Could not copy the local file into a private workspace."));
      return;
    }
    binary = format.documentType == "pdf" ? source : dir.filePath("Editor.bin");
    QDir(dir.path()).mkpath("changes");
    QDir(dir.path()).mkpath("scratch");
    if (binary == source) {
      QFile pdf(source);
      if (!pdf.open(QIODevice::ReadOnly) ||
          pdf.peek(65536).contains("/ONLYOFFICEFORM")) {
        fail(tr("ONLYOFFICE PDF forms require a different editor. Open a "
                "regular PDF."));
        return;
      }
      load();
    } else
      convert(source, binary, 8192, false);
  }
  void convert(const QString &from, const QString &to, int type, bool changes) {
    output = to;
    QFile job(dir.filePath("convert.xml"));
    if (!job.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      fail(tr("Cannot write conversion task."));
      return;
    }
    QXmlStreamWriter xml(&job);
    xml.writeStartDocument();
    xml.writeStartElement("TaskQueueDataConvert");
    xml.writeTextElement("m_sFileFrom", from);
    xml.writeTextElement("m_sFileTo", to);
    if (format.documentType == "pdf")
      xml.writeTextElement("m_nFormatFrom", "513");
    xml.writeTextElement("m_nFormatTo", QString::number(type));
    xml.writeTextElement("m_sThemeDir",
                         officeRoot() + "/editors/sdkjs/slide/themes");
    xml.writeTextElement("m_sCmapDir",
                         officeRoot() + "/editors/sdkjs/pdf/src/engine");
    xml.writeTextElement("m_sFontDir", officeFonts());
    xml.writeTextElement("m_sAllFontsPath", officeFonts() + "/AllFonts.js");
    xml.writeTextElement("m_bFromChanges", changes ? "true" : "false");
    xml.writeTextElement("m_bDontSaveAdditional", "true");
    xml.writeTextElement("m_sTempDir", dir.filePath("scratch"));
    xml.writeEndElement();
    xml.writeEndDocument();
    if (xml.hasError() || !job.flush()) {
      fail(tr("Conversion task write failed."));
      return;
    }
    job.close();
    timeout.start(90000);
    process.start(converter(), {job.fileName()});
  }
  void load() {
    filter.frame = officeRoot() + "/editors/web-apps/apps/" + format.frame +
                   "/main/index.html";
    filter.binary = QFileInfo(binary).canonicalFilePath();
    filter.media = QFileInfo(dir.path()).canonicalFilePath() + "/media/";
    QStringList paths = {officeRoot() + "/editors", officeRoot() + "/fonts",
                         officeFonts()};
    paths.append(
        QStandardPaths::standardLocations(QStandardPaths::FontsLocation));
    for (const auto &path : paths) {
      auto canonical = QFileInfo(path).canonicalFilePath();
      if (!canonical.isEmpty())
        filter.roots.append(canonical + "/");
    }
    profile.setUrlRequestInterceptor(&filter);
    view = new QWebEngineView(owner);
    view->setContextMenuPolicy(Qt::NoContextMenu);
    view->setAcceptDrops(false);
    page = new EditorPage(&profile, view);
    view->setPage(page);
    loading->hide();
    owner->layout()->addWidget(view);
    page->settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows,
                                   false);
    page->settings()->setAttribute(
        QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
    QFile script(":/src/office/offline.js");
    if (!script.open(QIODevice::ReadOnly)) {
      fail(tr("Missing offline bridge."));
      return;
    }
    QJsonObject config{
        {"entry", url(entry())},     {"frame", url(filter.frame)},
        {"folder", url(dir.path())}, {"binary", url(binary)},
        {"source", source},          {"format", format.outputFormat}};
    QWebEngineScript bridge;
    bridge.setInjectionPoint(QWebEngineScript::DocumentCreation);
    bridge.setWorldId(QWebEngineScript::MainWorld);
    bridge.setRunsOnSubFrames(true);
    bridge.setSourceCode(
        QString::fromUtf8(script.readAll())
            .replace("__LYRA_CONFIG__",
                     QString::fromUtf8(QJsonDocument(config).toJson(
                         QJsonDocument::Compact))));
    page->scripts().insert(bridge);
    connect(page, &QWebEnginePage::renderProcessTerminated, this,
            [this] { fail(tr("Editor process stopped.")); });
    navigate();
    timeout.start(60000);
    poll.start(150);
  }
  void navigate() {
    QUrl target = QUrl::fromLocalFile(entry());
    QUrlQuery query;
    query.addQueryItem("desktop", "true");
    if (format.documentType == "pdf")
      query.addQueryItem("isForm", "false");
    query.addQueryItem("doctype", format.documentType);
    query.addQueryItem("filetype", format.extension);
    query.addQueryItem("title", QFileInfo(source).fileName());
    query.addQueryItem("lang", QLocale::system().language() == QLocale::Chinese
                                   ? "zh-CN"
                                   : "en");
    if (startupRetries)
      query.addQueryItem("lyraRetry", QString::number(startupRetries));
    target.setQuery(query);
    page->load(target);
  }
  void run(const QString &script) {
    for (auto frame : page->mainFrame().children())
      if (frame.url().toLocalFile() == filter.frame)
        frame.runJavaScript(script);
  }
  void read() {
    if (reading || busy || failed)
      return;
    for (auto frame : page->mainFrame().children()) {
      if (frame.url().toLocalFile() != filter.frame)
        continue;
      reading = true;
      frame.runJavaScript(
          "window.lyraOffice?.read()",
          [self = QPointer<Session>(this)](const QVariant &data) {
            if (!self || self->failed)
              return;
            self->reading = false;
            if (data.isValid() && !data.isNull())
              self->receive(
                  QJsonDocument::fromJson(data.toByteArray()).object());
          });
      break;
    }
  }
  void receive(const QJsonObject &event) {
    if (!loaded && event["state"] == "startupError") {
      if (++startupRetries > 2) {
        fail(tr("ONLYOFFICE could not initialize its scripts."));
        return;
      }
      QTimer::singleShot(0, this, [this] {
        if (!failed && !loaded)
          navigate();
      });
      return;
    }
    if (event["state"] == "failed") {
      fail(tr("The editor could not open the document."));
      return;
    }
    if (!loaded && (event["state"] == "ready" || event["state"] == "saving")) {
      timeout.stop();
      loaded = true;
      emit owner->ready();
    }
    if (!loaded)
      return;
    dirty = event["dirty"].toBool();
    if (!event["save"].isObject())
      return;
    busy = true;
    auto request = event["save"].toObject();
    if (!request["valid"].toBool() || !request["changes"].isArray()) {
      fail(tr("Use Save in the original format without encryption."));
      return;
    }
    const auto changes = request["changes"].toArray();
    QSaveFile journal(dir.filePath("changes/changes0.json"));
    if (!journal.open(QIODevice::WriteOnly)) {
      fail(tr("Cannot open change journal."));
      return;
    }
    for (auto change : changes) {
      auto bytes = change.toString().toLatin1();
      if (bytes.isEmpty() || bytes.contains('"') || bytes.contains('\n') ||
          journal.write("\"" + bytes + "\",") != bytes.size() + 3) {
        fail(tr("Invalid change journal."));
        return;
      }
    }
    if (!journal.commit()) {
      fail(tr("Cannot commit change journal."));
      return;
    }
    if (changes.isEmpty()) {
      output = source;
      commit();
      return;
    }
    const auto dest = dir.filePath("result." + format.extension);
    if (QFile::exists(dest) && !QFile::remove(dest)) {
      fail(tr("Cannot prepare output."));
      return;
    }
    convert(binary, dest, format.outputFormat, true);
  }
  void commit() {
    QFile input(output);
    QSaveFile target(file);

    if (QFileInfo(file).isSymLink() || !input.open(QIODevice::ReadOnly) ||
        !target.open(QIODevice::WriteOnly)) {
      fail(tr("Cannot write document."));
      return;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!input.atEnd()) {
      auto block = input.read(1024 * 1024);
      if (block.isEmpty() || target.write(block) != block.size()) {
        fail(tr("Document write failed."));
        return;
      }
      hash.addData(block);
    }
    if (QFileInfo(file).isSymLink() || digest(file) != fingerprint) {
      fail(tr("File changed outside this tab. Original left intact."));
      return;
    }
    if (input.error() != QFile::NoError || !target.commit()) {
      fail(tr("Document commit failed."));
      return;
    }
    fingerprint = hash.result();
    dirty = false;
    finish(true);
  }
  void showError(const QString &reason) {
    auto *dialog = new QMessageBox(QMessageBox::Warning, tr("Document error"),
                                   reason, QMessageBox::Ok, owner);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
  }
  void finish(bool ok) {
    timeout.stop();
    busy = false;
    run(ok ? "window.lyraOffice.finish(0)" : "window.lyraOffice.finish(2)");
    emit owner->saved(ok);
  }
  void fail(const QString &reason) {
    if (failed)
      return;
    // TODO: Invalidate the active conversion on renderer failure so its
    // finished callback cannot commit after saved(false).
    if (loaded && busy) {
      dirty = true;
      showError(reason);
      finish(false);
      return;
    }
    failed = true;
    timeout.stop();
    poll.stop();
    if (loaded)
      showError(reason);
    else
      emit owner->openFailed(reason);
  }
  bool canClose() {
    if (busy || asking)
      return false;
    if (!loaded)
      return true;
    // JS notifications are asynchronous. A close can precede the dirty event.
    asking = true;
    const auto answer = QMessageBox::question(
        owner, tr("Close document"),
        dirty ? tr("Discard unsaved changes?")
              : tr("Close this editor? Any unsaved changes will be lost."),
        QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
    asking = false;
    return !busy && answer == QMessageBox::Discard;
  }
};
#else
struct OfflineEditor::Session {};
#endif
OfflineEditor::OfflineEditor(OfficeFormat format, QString file, QWidget *parent)
    : QWidget(parent) {
#ifdef LYRALAB_OFFICE_WEBENGINE
  session = std::make_unique<Session>(this, std::move(format), std::move(file));
#endif
}
OfflineEditor::~OfflineEditor() = default;
void OfflineEditor::start() {
#ifdef LYRALAB_OFFICE_WEBENGINE
  session->start();
#else
  emit openFailed(officeUnavailable());
#endif
}
bool OfflineEditor::canClose() {
#ifdef LYRALAB_OFFICE_WEBENGINE
  return session->canClose();
#else
  return true;
#endif
}
} // namespace lyra::desktop

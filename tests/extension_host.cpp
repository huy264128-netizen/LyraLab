#include <LyraLab/extension.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok, const char *reason) {
  if (!ok)
    throw std::runtime_error(reason);
}

QJsonObject exchange(const QTemporaryDir &working, const QString &host,
                     const QString &library, const QList<int> &indices,
                     bool fail, const QJsonObject &call = {}) {
  check(working.isValid(), "Cannot create the test directory.");
  const bool inspect = indices.isEmpty() && call.isEmpty();
  QStringList args{inspect ? "--inspect" : "--run", library};
  if (!inspect) {
    QFile input(library);
    check(input.open(QIODevice::ReadOnly), "Cannot open the test library.");
    args << QString::fromLatin1(
        QCryptographicHash::hash(input.readAll(), QCryptographicHash::Sha256)
            .toHex());
  }
  QProcess child;
  child.setWorkingDirectory(working.path());
  child.start(host, args);
  check(child.waitForStarted(3000), "Cannot run the extension host.");
  int sequence = 0;
  const auto send = [&](QJsonObject request) {
    request["seq"] = ++sequence;
    child.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
  };
  for (int index : indices)
    send({{"init", index}});
  if (!call.isEmpty())
    send(call);
  child.closeWriteChannel();
  check(child.waitForFinished(5000) &&
            child.exitStatus() == QProcess::NormalExit &&
            child.exitCode() == (fail ? 1 : 0),
        "Unexpected host exit status.");
  const auto lines = child.readAllStandardOutput().trimmed().split('\n');
  check(lines.size() == sequence + 1, "Unexpected host response count.");
  QJsonObject reply;
  for (qsizetype i = 0; i < lines.size(); ++i) {
    reply = QJsonDocument::fromJson(lines[i]).object();
    if (fail && i == lines.size() - 1)
      check(!reply["ok"].toBool(true) && !reply["error"].toString().isEmpty(),
            "Missing host error.");
    else
      check(reply["ok"].toBool() && reply["seq"].toInt(-1) == i,
            "Unexpected host reply.");
  }
  return reply;
}

void run(const QString &host, const QString &library, const QList<int> &indices,
         const QByteArray &expected, bool fail) {
  QTemporaryDir working;
  exchange(working, host, library, indices, fail);
  QFile trace(working.filePath("lifecycle.txt"));
  if (indices.isEmpty())
    check(!trace.exists(), "An inspection ran init or shutdown.");
  else
    check(trace.open(QIODevice::ReadOnly) && trace.readAll() == expected,
          "Unexpected init or shutdown order and state.");
}

void example(const QString &host, const QString &library, const QString &id,
             const QList<int> &indices, int kind, const QString &name,
             const QString &expected) {
  const auto info = exchange(QTemporaryDir{}, host, library, {}, false);
  check(info["manifest"].toObject()["id"].toString() == id &&
            info["callable"].toBool(),
        "Unexpected SDK example descriptor.");
  const QJsonObject call{
      {"kind", kind},
      {"name", name},
      {"arguments", QJsonObject{{"text", QStringLiteral("世界\nA")}}}};
  const auto reply =
      exchange(QTemporaryDir{}, host, library, indices, false, call);
  check(reply["text"].toString() == expected, "Incorrect SDK example output.");
}
} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  try {
    check(argc == 6, "Expected a host, two fixtures and two SDK examples.");
    const auto args = app.arguments();
    run(args[1], args[2], {}, {}, false);
    run(args[1], args[2], {4, 2, 0, 3, 1}, "iiiii/shutdown/42031", false);
    run(args[1], args[2], {4, 4}, "i/shutdown/4", true);
    run(args[1], args[2], {-1}, "/shutdown/null", true);
    run(args[1], args[3], {0}, "i/shutdown/0", true);
    example(args[1], args[4], "textstats", {}, LYRA_CALL_TOOL, "count",
            "Characters: 4\nUTF-8 bytes: 8\nLines: 2");
    example(args[1], args[5], "quote", {1, 0}, LYRA_CALL_SELECTION, "quote",
            QStringLiteral("> 世界\n> A"));
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
  return 0;
}

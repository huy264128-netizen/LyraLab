#include <LyraLab/extension.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <array>
#include <cstdio>
#include <map>
#include <stdexcept>

namespace {
constexpr qint64 maxLibraryBytes = 32 * 1024 * 1024;

void require(bool valid, const char *message) {
  if (!valid)
    throw std::runtime_error(message);
}

void send(QJsonObject response) {
  auto bytes = QJsonDocument(response).toJson(QJsonDocument::Compact);
  bytes += '\n';
  require(std::fwrite(bytes.constData(), 1, bytes.size(), stdout) ==
                  size_t(bytes.size()) &&
              std::fflush(stdout) == 0,
          "Cannot send extension response.");
}

LyraStringView borrowed(const QByteArray &text) {
  return {text.constData(), uint32_t(text.size())};
}

QByteArray copy(LyraStringView view, uint32_t limit) {
  require(view.size <= limit && (view.data || !view.size),
          "Invalid or oversized extension string.");
  QByteArray bytes(view.data, view.size);
  require(bytes.isValidUtf8(), "Extension returned invalid UTF-8.");
  return bytes;
}

// Keep the memory behind readString stable across subsequent calls.
struct Invocation {
  std::map<QByteArray, QByteArray> strings;
  QByteArray result;
  bool written = false;
  bool invalid = false;
};

int32_t LYRA_CALL readString(void *context, LyraStringView key,
                             LyraStringView *out) noexcept {
  auto &call = *static_cast<Invocation *>(context);
  try {
    auto it = call.strings.find(copy(key, LYRA_MAX_ARGUMENT_BYTES));
    if (it == call.strings.end() || !out)
      return 0;
    *out = borrowed(it->second);
    return 1;
  } catch (...) {
    call.invalid = true;
    return 0;
  }
}

int32_t LYRA_CALL writeResult(void *context, LyraStringView value) noexcept {
  auto &call = *static_cast<Invocation *>(context);
  try {
    require(!call.written, "Duplicate result.");
    call.result = copy(value, LYRA_MAX_RESULT_BYTES);
    call.written = true;
    return 1;
  } catch (...) {
    call.invalid = true;
    return 0;
  }
}

struct Instance {
  const LyraExtensionV1 &api;
  void *state = nullptr;
  std::array<bool, LYRA_MAX_INIT_COUNT> initialized{};
  uint32_t completed = 0;

  ~Instance() {
    if (api.shutdown) {
      try {
        api.shutdown(state);
      } catch (...) {
        std::fputs("Extension shutdown failed.\n", stderr);
      }
    }
  }

  void init(uint32_t index) {
    require(index < api.initCount && !initialized[index],
            "Invalid initialization index.");
    const auto &entry = api.inits[index];
    LyraInitContextV1 context{sizeof(LyraInitContextV1), LYRA_EXTENSION_ABI_V1,
                              entry.id, index, state};
    const auto status = entry.init(&context);
    state = context.state;
    require(status == LYRA_OK, "Extension initialization failed.");
    initialized[index] = true;
    ++completed;
  }

  QJsonObject invoke(const QJsonObject &request) {
    const auto kind = request["kind"].toInt();
    const auto name = request["name"].toString().toUtf8();
    require(completed == api.initCount && api.invoke && !name.isEmpty() &&
                (kind == LYRA_CALL_TOOL || kind == LYRA_CALL_SELECTION) &&
                request["arguments"].isObject(),
            "Invalid extension invocation.");
    const auto args = request["arguments"].toObject();
    const auto bytes = QJsonDocument(args).toJson(QJsonDocument::Compact);
    require(bytes.size() <= LYRA_MAX_ARGUMENT_BYTES,
            "Arguments are too large.");
    Invocation invocation;
    for (auto it = args.begin(); it != args.end(); ++it)
      if (it.value().isString())
        invocation.strings.emplace(it.key().toUtf8(),
                                   it.value().toString().toUtf8());
    const LyraHostV1 host{sizeof(LyraHostV1),
                          LYRA_EXTENSION_ABI_V1,
                          state,
                          &invocation,
                          readString,
                          writeResult};
    const LyraCallV1 call{sizeof(LyraCallV1), uint32_t(kind), borrowed(name),
                          borrowed(bytes)};
    const auto status = api.invoke(&host, &call);
    require((status == LYRA_OK || status == LYRA_ERROR) && invocation.written &&
                !invocation.invalid,
            "Expected one valid UTF-8 extension result.");
    return {{"ok", status == LYRA_OK},
            {"text", QString::fromUtf8(invocation.result)}};
  }
};

// The parent gives each child a private working directory. Hash the exact
// bytes copied here, never re-open the user's path to execute or install it.
QByteArray stage(const QString &source, const QString &target,
                 const QByteArray &expected) {
  QFileInfo info(source);
  QFile file(source);
  require(info.isAbsolute() && info.isFile() && !info.isSymLink() &&
              info.size() > 0 && info.size() <= maxLibraryBytes &&
              file.open(QIODevice::ReadOnly),
          "Choose a regular, readable library of at most 32 MiB.");
  const auto bytes = file.read(maxLibraryBytes + 1);
  require(file.error() == QFile::NoError && bytes.size() == info.size(),
          "Could not read the complete library.");
  const auto digest =
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
  require(expected.isEmpty() || expected == digest,
          "The installed library has changed. Remove and add it again.");
  QFile output(target);
  require(output.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
              output.write(bytes) == bytes.size() && output.flush(),
          "Cannot stage the extension library.");
  return digest;
}

void run(const QStringList &args) {
  const bool probe = args.size() == 3 && args[1] == "--inspect";
  require(probe ||
              (args.size() == 4 && args[1] == "--run" && args[3].size() == 64),
          "Expected a LyraLab extension host request.");
#ifdef Q_OS_WIN
  const auto path = QDir::current().filePath("module.dll");
#else
  const auto path = QDir::current().filePath("module.so");
#endif
  const auto digest =
      stage(args[2], path, probe ? QByteArray{} : args[3].toUtf8());
  QLibrary library(path);
  library.setLoadHints(QLibrary::ResolveAllSymbolsHint);
  require(library.load(), "Cannot load this library. Check its platform, "
                          "architecture and dependencies.");
  const auto query = reinterpret_cast<LyraExtensionQuery>(
      library.resolve(LYRA_EXTENSION_ENTRY));
  require(query, "Missing lyra_extension_query entry point.");
  const auto *api = query(LYRA_EXTENSION_ABI_V1);
  require(api && api->structSize >= sizeof(LyraExtensionV1) &&
              api->abiVersion == LYRA_EXTENSION_ABI_V1,
          "Incompatible extension ABI. LyraLab requires v1.");
  require(api->initCount <= LYRA_MAX_INIT_COUNT &&
              (!api->initCount || api->inits),
          "Invalid extension init array.");
  QJsonArray ids;
  for (uint32_t i = 0; i < api->initCount; ++i) {
    require(api->inits[i].init, "Missing extension init function.");
    ids.append(api->inits[i].id);
  }
  const auto manifest =
      QJsonDocument::fromJson(copy(api->manifestJson, LYRA_MAX_MANIFEST_BYTES));
  require(manifest.isObject(), "Invalid extension manifest JSON.");
  send({{"ok", true},
        {"seq", 0},
        {"manifest", manifest.object()},
        {"sha256", QString::fromLatin1(digest)},
        {"initIds", ids},
        {"callable", api->invoke != nullptr}});
  if (probe)
    return;

  Instance extension{*api};
  std::array<char, LYRA_MAX_ARGUMENT_BYTES + 1024> line{};
  while (std::fgets(line.data(), int(line.size()), stdin)) {
    const auto request =
        QJsonDocument::fromJson(QByteArray(line.data())).object();
    const auto sequence = request["seq"].toInteger(-1);
    require(sequence > 0, "Invalid extension host request.");
    QJsonObject result;
    if (request.contains("init")) {
      extension.init(uint32_t(request["init"].toInt(-1)));
      result["ok"] = true;
    } else {
      result = extension.invoke(request);
    }
    result["seq"] = sequence;
    send(std::move(result));
  }
}
} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  try {
    run(app.arguments());
    return 0;
  } catch (const std::exception &error) {
    send({{"ok", false}, {"error", QString::fromUtf8(error.what())}});
  } catch (...) {
    send({{"ok", false}, {"error", "Extension raised an exception."}});
  }
  return 1;
}

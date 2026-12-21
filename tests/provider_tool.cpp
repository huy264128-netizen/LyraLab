#include "chat/modelPicker.hpp"
#include "session/session.hpp"
#include "testCredentials.hpp"
#include "windowSettings.hpp"
#include <QApplication>
#include <QComboBox>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <iostream>

using namespace lyra;
using namespace lyra::desktop;

namespace {
constexpr auto answer = "MINT-70429";
int executions = 0;
std::string executedId;

void readFixture(ToolCall call, ToolOutputCallback output, ToolContext &) {
  ++executions;
  const auto args =
      QJsonDocument::fromJson(QByteArray::fromStdString(call.arguments));
  if (call.id.empty() || call.name != "read_fixture" ||
      args.object() != QJsonObject{{"slot", 17}}) {
    output({.content = {{std::string("Invalid fixture request")}},
            .isError = true});
    return;
  }
  executedId = call.id;
  output({.content = {{std::string(answer)}}});
}

// Offline mode also checks the wire representation of the second request.
struct Mock {
  QTcpServer server;
  QList<QJsonObject> requests;
  bool valid = true;

  bool start() {
    if (!server.listen(QHostAddress::LocalHost))
      return false;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
      auto *client = server.nextPendingConnection();
      QObject::connect(
          client, &QTcpSocket::readyRead, client,
          [this, client, buffer = QByteArray{}]() mutable {
            buffer += client->readAll();
            const auto split = buffer.indexOf("\r\n\r\n");
            if (split < 0)
              return;
            const auto headers = buffer.left(split).toLower();
            qsizetype length = 0;
            for (const auto &line : headers.split('\n'))
              if (line.startsWith("content-length:"))
                length = line.mid(15).trimmed().toLongLong();
            if (buffer.size() < split + 4 + length)
              return;
            valid &= headers.startsWith("post /v1/responses ") &&
                     headers.contains("authorization: bearer fixture-key");
            requests.append(
                QJsonDocument::fromJson(buffer.mid(split + 4, length))
                    .object());
            const QByteArray body =
                requests.size() == 1
                    ? R"({"status":"completed","output":[{"type":"function_call","call_id":"call-17","name":"read_fixture","arguments":"{\"slot\":17}"}]})"
                    : R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"MINT-70429"}]}]})";
            client->write(
                "HTTP/1.1 200 OK\r\nContent-Type: "
                "application/json\r\nConnection: close\r\nContent-Length: " +
                QByteArray::number(body.size()) + "\r\n\r\n" + body);
            client->disconnectFromHost();
          });
    });
    qputenv("LYRALAB_PROVIDER", "responses");
    qputenv("LYRALAB_API_KEY", "fixture-key");
    qputenv("LYRALAB_MODEL", "fixture-model");
    qputenv("LYRALAB_BASE_URL",
            "http://127.0.0.1:" + QByteArray::number(server.serverPort()) +
                "/v1");
    return true;
  }

  bool replayed() const {
    if (!valid || requests.size() != 2)
      return false;
    const auto tools = requests.first().value("tools").toArray();
    const auto input = requests.last().value("input").toArray();
    return tools.size() == 1 && tools.at(0)["name"] == "read_fixture" &&
           requests.first().value("model") == "fixture-model" &&
           requests.first().value("input").toArray().size() == 1 &&
           input.size() == 3 && input.at(1)["type"] == "function_call" &&
           input.at(1)["call_id"] == "call-17" &&
           input.at(2)["type"] == "function_call_output" &&
           input.at(2)["call_id"] == "call-17" &&
           input.at(2)["output"] == answer;
  }
};

bool checkHistory(const Agent &agent) {
  const auto &messages = agent.historyView().storedInput().messages;
  if (executions != 1 || executedId.empty() || messages.size() != 4 ||
      messages[0].role != Role::User || messages[1].role != Role::Assistant ||
      messages[2].role != Role::Tool || messages[2].items.size() != 1 ||
      messages[3].role != Role::Assistant)
    return false;
  int calls = 0;
  for (const auto &item : messages[1].items)
    if (auto *call = std::get_if<ToolCall>(&item.data)) {
      if (call->id != executedId || call->name != "read_fixture")
        return false;
      ++calls;
    }
  const auto *result =
      std::get_if<RestoredToolResult>(&messages[2].items[0].data);
  return calls == 1 && result && !result->isError &&
         result->callId == executedId && result->name == "read_fixture" &&
         result->content.size() == 1 &&
         std::get_if<std::string>(&result->content[0].data) &&
         std::get<std::string>(result->content[0].data) == answer;
}

int fail(const char *reason) {
  std::cerr << reason << '\n';
  return 1;
}
} // namespace

int main(int argc, char **argv) {
  const bool live = argc == 2 && QByteArray(argv[1]) == "--live-deepseek";
  if (argc != 1 && !live)
    return fail("Usage: provider_tool_test [--live-deepseek]");
  if (live && qEnvironmentVariableIsEmpty("DEEPSEEK_API_KEY"))
    return fail("Set DEEPSEEK_API_KEY in the process environment.");
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  QTemporaryDir root;
  if (!root.isValid())
    return fail("Could not isolate test storage.");
  isolateWindowSettings(root);
  app.setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
  Mock mock;
  if (live) {
    qputenv("LYRALAB_PROVIDER", "deepseek");
    qunsetenv("LYRALAB_MODEL");
  } else if (!mock.start()) {
    return fail("Could not start local fixture.");
  }

  GlobalContext global{ResourceManager{root.path()}, root.filePath("memory")};
  ModelPicker picker(global, nullptr, nullptr);
  picker.findChild<QPushButton *>("applyModel")->click();
  const auto &choice = picker.selection();
  if (!choice || choice->provider->protocol != "responses" ||
      choice->spec.providerId != (live ? "env-deepseek" : "env-responses") ||
      choice->spec.id != (live ? "deepseek-flash" : "fixture-model") ||
      (live && (choice->provider->data.at(0) != "https://api.deepseek.com" ||
                !choice->spec.capabilities.streaming)))
    return fail("Environment model selection failed.");

  std::vector<tool> tools;
  tools.emplace_back(tool_define{
      .tool = "read_fixture",
      .description = "Read the exact code stored in a synthetic slot.",
      .tool_schema =
          R"({"type":"object","properties":{"slot":{"type":"integer"}},"required":["slot"],"additionalProperties":false})",
      .tool_function = &readFixture});
  const auto id = global.sessions.addSession(std::make_unique<session>(
      global, std::move(tools), QUuid::createUuid(),
      SessionContext{.injectMemory = false, .recordRuns = false}));
  if (!global.sessions.selectModel(id, choice))
    return fail("Model binding failed.");
  auto &agent = global.sessions.runtime(id).mainAgent();
  bool done = false;
  bool correct = false;
  QObject guard;
  QObject::connect(&agent.notifications(), &AgentNotifications::failed, &guard,
                   [&](const LLMError &error) {
                     // Provider messages can contain echoed credentials. Only
                     // report codes.
                     std::cerr << "Provider failure category="
                               << static_cast<int>(error.code)
                               << " HTTP=" << error.httpStatus.value_or(0)
                               << '\n';
                     done = true;
                   });
  QObject::connect(&agent.notifications(), &AgentNotifications::finished,
                   &guard, [&](const LLMOutput &output) {
                     correct =
                         output.finishReason == FinishReason::Completed &&
                         QString::fromUtf8(output.text).trimmed() == answer;
                     done = true;
                   });
  const std::string prompt =
      "Call read_fixture exactly once for slot 17. "
      "Then reply only with the exact code returned, without formatting.";
  if (!agent.submit(AgentInput{{Role::User, {{prompt}}},
                               {.maxOutputTokens = 512,
                                .timeout = std::chrono::seconds(30),
                                .maxToolRounds = 1}}) ||
      !QTest::qWaitFor([&] { return done; }, live ? 65000 : 5000)) {
    agent.cancel();
    return fail("Agent submission failed or timed out.");
  }
  if (!correct || !checkHistory(agent))
    return fail(
        "Expected one valid tool call, matching result and exact final code.");
  if (!live && (!mock.replayed() || QJsonDocument(agent.snapshot().toJson())
                                        .toJson()
                                        .contains("fixture-key")))
    return fail("Invalid tool replay or credential leak in snapshot.");
  if (!testCredentials::entries.empty() || !QSettings().allKeys().isEmpty())
    return fail("Unexpected credential or settings write.");
  std::cout << (live ? "DeepSeek /responses deepseek-flash"
                     : "Local /v1/responses")
            << " OK: read_fixture(slot=17) once, matching call ID, final "
               "MINT-70429\n";
}

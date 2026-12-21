#include "agent/providers/responsesAPIProvider.hpp"
#include "context/globalContext.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPromise>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTimer>
#include <iostream>
#include <stdexcept>

using namespace lyra::desktop;

namespace {
void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

class Server {
public:
  Server() {
    check(server.listen(QHostAddress::LocalHost), "listen failed");
    QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
      ++connections;
      auto *socket = server.nextPendingConnection();
      QObject::connect(
          socket, &QTcpSocket::readyRead, socket,
          [this, socket, buffer = QByteArray{}] mutable {
            buffer += socket->readAll();
            const auto split = buffer.indexOf("\r\n\r\n");
            if (split < 0)
              return;
            const auto headers = buffer.left(split);
            qsizetype length = 0;
            for (const auto &line : headers.split('\n')) {
              if (line.toLower().startsWith("content-length:"))
                length = line.mid(15).trimmed().toLongLong();
            }
            if (buffer.size() < split + 4 + length)
              return;
            lastHeaders = headers;
            lastBody = buffer.mid(split + 4, length);
            buffer.remove(0, split + 4 + length);
            auto response =
                "HTTP/1.1 " + status + "\r\nContent-Type: " + type +
                "\r\nConnection: " + (keepAlive ? "keep-alive" : "close") +
                "\r\nContent-Length: " + QByteArray::number(body.size()) +
                "\r\n\r\n";
            // Deliberately split the response in the middle of an
            // SSE line.
            auto first = body.left(body.size() / 2);
            auto rest = body.mid(first.size());
            socket->write(response + first);
            QTimer::singleShot(10, socket, [socket, rest, close = !keepAlive] {
              socket->write(rest);
              if (close)
                socket->disconnectFromHost();
            });
          });
      QObject::connect(socket, &QTcpSocket::disconnected, socket,
                       &QObject::deleteLater);
    });
  }

  std::string url() const {
    return "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1";
  }

  int connections = 0;
  bool keepAlive = false;
  QTcpServer server;
  QByteArray status = "200 OK";
  QByteArray type = "application/json";
  QByteArray body;
  QByteArray lastHeaders;
  QByteArray lastBody;
};

template <typename T> T await(const QFuture<T> &future) {
  QEventLoop loop;
  QFutureWatcher<T> watcher;
  QObject::connect(&watcher, &QFutureWatcher<T>::finished, &loop,
                   &QEventLoop::quit);
  watcher.setFuture(future);
  if (!future.isFinished())
    loop.exec();
  return future.result();
}

class MockOAuth final : public OAuthTokenSource {
public:
  explicit MockOAuth(std::string url) : url(std::move(url)) {}
  std::string resource() const override { return url; }

  QFuture<std::string> accessToken() override {
    auto promise = std::make_shared<QPromise<std::string>>();
    promise->start();
    QTimer::singleShot(1,
                       [promise, token = "oauth-" + std::to_string(++calls)] {
                         promise->addResult(token);
                         promise->finish();
                       });
    return promise->future();
  }

  std::string url;
  int calls = 0;
};

void verifyOAuth(lyra::GlobalContext &ctx) {
  Server server;
  auto tokenSource = std::make_shared<MockOAuth>(server.url());
  auto provider =
      makeResponsesProvider(ctx, {
                                     .name = "ChatGPT",
                                     .baseUrl = server.url(),
                                     .authentication = OAuthAuth{tokenSource},
                                     .providerId = "account",
                                 });
  server.body =
      R"({"models":[{"slug":"hidden","visibility":"hide"},{"slug":"visible","display_name":"Visible Model","visibility":"list"}]})";
  auto models = await(provider.get_models(provider, ctx));
  const auto inlineInput =
      await(provider.upload(provider, lyra::types::resource("local.png"), ctx));
  check(inlineInput.resource && !inlineInput.uploaded &&
            tokenSource->calls == 1,
        "OAuth upload must remain local");
  check(models.size() == 1 && models.front().id == "visible" &&
            models.front().name == "Visible Model" &&
            models.front().capabilities.streaming &&
            models.front().providerId == "account" &&
            server.lastHeaders.contains("Authorization: Bearer oauth-1"),
        "OAuth model discovery");
  LLMRequest request;
  request.input.messages.push_back(
      {Role::System, {{std::string("instruction")}}});
  request.input.messages.push_back({Role::User, {{std::string("hello")}}});
  server.type = "text/event-stream";
  server.body = R"(data: {"type":"response.output_text.delta","delta":"done"}

data: {"type":"response.completed","response":{"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"done"}]}]}}

)";
  auto result =
      await(provider.generate(provider, models.front(), request, ctx));
  auto sent = QJsonDocument::fromJson(server.lastBody).object();
  check(result.text == "done" && sent.value("stream").toBool() &&
            !sent.value("store").toBool(true) &&
            sent.value("input").toArray().first().toObject().value("role") ==
                "developer" &&
            server.lastHeaders.contains("Authorization: Bearer oauth-2"),
        "OAuth generate uses SSE and fresh bearer credential");

  server.body =
      R"(data: {"type":"response.failed","response":{"error":{"code":"subscription_sharing_usage_limit_exceeded","message":"Limit"}}}

)";
  bool rejected = false;
  try {
    await(provider.generate(provider, models.front(), request, ctx));
  } catch (const LLMException &error) {
    rejected = error.error().code == LLMErrorCode::RateLimit;
  }
  check(rejected, "OAuth usage limit SSE mapping");

  auto oldBody = server.lastBody;
  request.options.maxOutputTokens = 10;
  rejected = false;
  try {
    await(provider.generate(provider, models.front(), request, ctx));
  } catch (const LLMException &error) {
    rejected = error.error().code == LLMErrorCode::UnsupportedCapability;
  }
  check(rejected && server.lastBody == oldBody, "OAuth unsupported option");
  tokenSource->url += "/wrong";
  rejected = false;
  try {
    await(provider.get_models(provider, ctx));
  } catch (const LLMException &error) {
    rejected = error.error().code == LLMErrorCode::Authentication;
  }
  check(rejected, "OAuth resource must match API base URL");
}
} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir root;
  lyra::GlobalContext ctx{ResourceManager{root.path()}};
  try {
    verifyOAuth(ctx);
    Server server;
    auto provider =
        makeResponsesProvider(ctx, {.name = "mock",
                                    .baseUrl = server.url(),
                                    .authentication = ApiKeyAuth{"mock-key"},
                                    .providerId = "mock-responses"});
    check(std::ranges::find(provider.data, std::string("mock-key")) ==
              provider.data.end(),
          "API key stored in provider data");
    auto wrongEndpoint = provider;
    wrongEndpoint.data.front() += "/../other";
    bool rejectedEndpoint = false;
    try {
      await(wrongEndpoint.get_models(wrongEndpoint, ctx));
    } catch (const LLMException &error) {
      rejectedEndpoint = error.error().code == LLMErrorCode::Authentication;
    }
    check(rejectedEndpoint && server.lastHeaders.isEmpty(),
          "Credentials escaped original endpoint");
    server.body = R"({"data":[{"id":"test-model"}]})";
    auto models = await(provider.get_models(provider, ctx));
    check(models.size() == 1 && models.front().id == "test-model" &&
              models.front().providerId == "mock-responses",
          "model list");
    check(server.lastHeaders.startsWith("GET /v1/models"), "models path");
    check(&models.front().Provider == &provider, "model provider identity");
    static_assert(!std::is_polymorphic_v<Provider>);
    auto original = provider.get_models;
    provider.get_models = fallback::getModels;
    const auto &bound = models.front().Provider;
    check(await(bound.get_models(bound, ctx)).empty(),
          "model did not use updated function pointer");
    provider.get_models = original;

    LLMRequest request;
    request.input.messages.push_back({Role::User, {{std::string("hello")}}});
    request.options.reasoningEffort = ReasoningEffort::Low;
    request.options.reasoningSummary = ReasoningSummary::Auto;
    request.options.maxOutputTokens = 200;
    request.options.parallelToolCalls = false;
    request.options.promptCacheKey = "session-1";
    request.options.responseFormat =
        ResponseFormat{.type = ResponseFormat::Type::JsonSchema,
                       .schema = R"({"type":"object"})",
                       .name = "lookup_result",
                       .description = "Structured output",
                       .strict = true};
    request.tools.push_back(
        {"lookup", "Look up", R"({"type":"object"})", true});
    request.options.requiredTool = "lookup";

    const QByteArray response =
        R"({"status":"completed","output":[{"type":"reasoning","id":"rs_1","summary":[{"type":"summary_text","text":"summary"}],"encrypted_content":"opaque-1"},{"type":"message","content":[{"type":"output_text","text":"hello"}]},{"type":"reasoning","id":"rs_2","summary":[],"encrypted_content":"opaque-2"},{"type":"function_call","id":"fc_1","call_id":"call_1","name":"lookup","arguments":"{}"}],"usage":{"input_tokens":5,"output_tokens":2}})";
    server.body = response;
    auto output =
        await(provider.generate(provider, models.front(), request, ctx));
    for (const auto &message : request.input.messages)
      check(!server.lastBody.contains(
                message.messageId.toByteArray(QUuid::WithoutBraces)),
            "Local message ID leaked into the provider request");
    check(output.text == "hello" && output.toolCalls.size() == 1 &&
              output.toolCalls[0].context &&
              output.finishReason == FinishReason::ToolCall && output.usage &&
              output.usage->inputTokens == 5,
          "response parse");
    check(output.reasoning.size() == 2 &&
              output.reasoning[0].summary == "summary" &&
              !output.reasoning[0].text && output.reasoning[0].context &&
              !output.reasoning[1].summary && !output.reasoning[1].text &&
              output.reasoning[1].context && output.items.size() == 4 &&
              std::holds_alternative<ReasoningContent>(output.items[2]),
          "Reasoning summary, opaque state and output ordering");
    auto submitted = QJsonDocument::fromJson(server.lastBody).object();
    const auto submittedFormat =
        submitted.value("text").toObject().value("format").toObject();
    check(submitted.value("reasoning").toObject().value("effort") == "low" &&
              submitted.value("reasoning").toObject().value("summary") ==
                  "auto" &&
              submitted.value("include").toArray().contains(
                  "reasoning.encrypted_content") &&
              submitted.value("tool_choice").toObject().value("name") ==
                  "lookup" &&
              submitted.value("tools").toArray()[0].toObject().value(
                  "strict") == true &&
              submitted.value("parallel_tool_calls") == false &&
              submitted.value("prompt_cache_key") == "session-1" &&
              submittedFormat.value("name") == "lookup_result" &&
              submittedFormat.value("description") == "Structured output" &&
              submittedFormat.value("strict") == true &&
              submitted.value("max_output_tokens").toInt() == 200,
          "request options");
    check(server.lastHeaders.contains("Authorization: Bearer mock-key"),
          "auth header");

    LLMRequest continuation = request;
    continuation.options.reasoningSummary.reset();
    LLMMessage assistant{Role::Assistant, {}};
    for (const auto &item : output.items)
      assistant.items.push_back(std::visit(
          [](const auto &value) -> LLMInputItem { return {value}; }, item));
    continuation.input.messages.push_back(assistant);
    continuation.input.messages.push_back(
        {Role::Tool,
         {{ToolResult{"call_1", {{std::string("done")}}, false, "lookup"}}}});
    await(provider.generate(provider, models.front(), continuation, ctx));
    auto replay = QJsonDocument::fromJson(server.lastBody).object();
    auto replayItems = replay.value("input").toArray();
    check(!replay.value("reasoning").toObject().contains("summary") &&
              replayItems.size() == 6 &&
              replayItems[1].toObject().value("encrypted_content") ==
                  "opaque-1" &&
              replayItems[3].toObject().value("encrypted_content") ==
                  "opaque-2" &&
              replayItems[4].toObject().value("type") == "function_call" &&
              replayItems[4].toObject().value("id") == "fc_1" &&
              replayItems[5].toObject().value("output") == "done",
          "Reasoning and tool call replay");

    for (auto &item : continuation.input.messages[1].items) {
      if (auto *reasoning = std::get_if<ReasoningContent>(&item.data))
        reasoning->context->provider = "https://another-provider.example/v1";
      else if (auto *call = std::get_if<ToolCall>(&item.data))
        call->context->provider = "https://another-provider.example/v1";
    }
    await(provider.generate(provider, models.front(), continuation, ctx));
    auto foreignReplay = QJsonDocument::fromJson(server.lastBody).object();
    check(!server.lastBody.contains("opaque-1") &&
              !server.lastBody.contains("opaque-2") &&
              !server.lastBody.contains("fc_1") &&
              foreignReplay.value("input").toArray()[2].toObject().value(
                  "call_id") == "call_1",
          "Foreign opaque contexts must not be forwarded");

    server.keepAlive = true;
    server.type = "text/event-stream";
    server.body =
        "data: "
        "{\"type\":\"response.reasoning_summary_text.delta\",\"delta\":"
        "\"summary\"}\n\n"
        "data: "
        "{\"type\":\"response.reasoning_text.delta\",\"delta\":\"visible\"}\n\n"
        "data: "
        "{\"type\":\"response.output_text.delta\",\"delta\":\"hello\"}\r\n\r\n"
        "data: "
        "{\"type\":\"response.output_item.added\",\"item\":{\"type\":"
        "\"function_call\",\"id\":\"fc_1\",\"call_id\":\"call_1\",\"name\":"
        "\"lookup\",\"arguments\":\"\"}}\n\n"
        "data: "
        "{\"type\":\"response.function_call_arguments.delta\",\"item_id\":\"fc_"
        "1\",\"delta\":\"{}\"}\n\n"
        "data: "
        "{\"type\":\"response.output_item.done\",\"item\":{\"type\":\"function_"
        "call\",\"id\":\"fc_1\",\"call_id\":\"call_1\",\"name\":\"lookup\","
        "\"arguments\":\"{}\"}}\n\n"
        "data: {\"type\":\"response.completed\",\"response\":" +
        response + "}\n\n";
    std::unique_ptr<LLMStream> stream(provider.generate_stream(
        provider, models.front(), request, nullptr, ctx));
    QEventLoop loop;
    std::string delta;
    std::string arguments;
    std::string summaryDelta;
    std::string reasoningDelta;
    bool completed = false;
    bool failed = false;
    int calls = 0;
    QObject::connect(stream.get(), &LLMStream::textDelta, &loop,
                     [&](const std::string &value) { delta += value; });
    QObject::connect(stream.get(), &LLMStream::reasoningDelta, &loop,
                     [&](ReasoningTextKind kind, const std::string &value) {
                       if (kind == ReasoningTextKind::Summary)
                         summaryDelta += value;
                       else
                         reasoningDelta += value;
                     });
    QObject::connect(stream.get(), &LLMStream::toolCallDelta, &loop,
                     [&](const std::string &id, const std::string &value) {
                       if (id == "call_1")
                         arguments += value;
                     });
    QObject::connect(stream.get(), &LLMStream::toolCallFinished, &loop,
                     [&](const ToolCall &) { ++calls; });
    QObject::connect(stream.get(), &LLMStream::finished, &loop,
                     [&](const LLMOutput &result) {
                       completed = result.text == "hello";
                       loop.quit();
                     });
    QObject::connect(stream.get(), &LLMStream::failed, &loop,
                     [&](const LLMError &) {
                       failed = true;
                       loop.quit();
                     });
    stream->start();
    loop.exec();
    check(completed && !failed && delta == "hello" && arguments == "{}" &&
              calls == 1 && summaryDelta == "summary" &&
              reasoningDelta == "visible",
          "stream parse");
    const auto connections = server.connections;
    stream.reset(provider.generate_duplex(provider, models.front(), request,
                                          nullptr, ctx));
    completed = false;
    QObject::connect(stream.get(), &LLMStream::finished, &loop,
                     [&](const LLMOutput &result) {
                       completed = result.text == "hello";
                       loop.quit();
                     });
    QObject::connect(stream.get(), &LLMStream::failed, &loop,
                     [&](const LLMError &) { loop.quit(); });
    stream->start();
    stream->appendInput({std::string("buffered text")});
    stream->finishInput();
    loop.exec();
    check(completed && server.connections == connections &&
              server.lastBody.contains("buffered text"),
          "Duplex did not submit input or reuse the stream connection");
    server.keepAlive = false;

    server.type = "application/json";
    server.status = "429 Too Many Requests";
    server.body =
        R"({"error":{"message":"retry","code":"rate_limit_exceeded"}})";
    try {
      await(provider.generate(provider, models.front(), request, ctx));
      check(false, "expected HTTP error");
    } catch (const LLMException &error) {
      check(error.error().code == LLMErrorCode::RateLimit &&
                error.error().httpStatus == 429,
            "error mapping");
    }

    server.status = "200 OK";
    server.body = R"({"id":"file-test"})";
    QTemporaryFile file;
    check(file.open() && file.write("sample") == 6 && file.flush(),
          "temporary file");
    auto resource = std::make_shared<const lyra::types::resource>(
        file.fileName().toStdString(),
        lyra::types::resource::Metadata{"sample.png", "image/png"});
    const auto prepared = await(provider.upload(provider, *resource, ctx));
    check(prepared.resource && prepared.uploaded, "missing upload cache");
    const auto &uploaded = *prepared.uploaded;
    check(uploaded.fileId == "file-test" && uploaded.protocol == "responses" &&
              uploaded.provider == server.url() &&
              uploaded.mimeType == "image/png" &&
              uploaded.filename == "sample.png" &&
              server.lastBody.contains("sample") &&
              server.lastBody.contains("user_data"),
          "multipart upload");

    // Verify uploaded file reference, remote resource, refusal replay, and
    // multimodal tool output.
    server.body =
        R"({"status":"completed","output":[{"type":"message","content":[{"type":"refusal","refusal":"cannot comply"}]}]})";
    LLMRequest multimodal;
    multimodal.input.messages.push_back(
        {Role::User,
         {{ResourceInput{resource, ImageDetail::High, uploaded}},
          {RemoteResource{"https://example.com/pic.png", "image/png", "pic.png",
                          ImageDetail::Low}}}});
    multimodal.input.messages.push_back(
        {Role::Assistant, {{RefusalContent{"prior refusal"}}}});
    multimodal.input.messages.push_back(
        {Role::Tool,
         {{ToolResult{"call_2",
                      {{std::string("screen failed")}, {uploaded}},
                      true,
                      "screenshot"}}}});
    const auto refusalOutput =
        await(provider.generate(provider, models.front(), multimodal, ctx));
    check(refusalOutput.finishReason == FinishReason::ContentFiltered &&
              refusalOutput.items.size() == 1 &&
              std::holds_alternative<RefusalContent>(refusalOutput.items[0]) &&
              std::get<RefusalContent>(refusalOutput.items[0]).text ==
                  "cannot comply",
          "refusal output parse");
    const auto multiBody = QJsonDocument::fromJson(server.lastBody).object();
    const auto multiInput = multiBody.value("input").toArray();
    const auto userParts = multiInput[0].toObject().value("content").toArray();
    const auto assistantParts =
        multiInput[1].toObject().value("content").toArray();
    const auto toolParts = multiInput[2].toObject().value("output").toArray();
    check(userParts[0].toObject().value("file_id") == "file-test" &&
              userParts[0].toObject().value("detail") == "high" &&
              userParts[1].toObject().value("image_url") ==
                  "https://example.com/pic.png" &&
              userParts[1].toObject().value("detail") == "low" &&
              assistantParts[0].toObject().value("type") == "refusal" &&
              assistantParts[0].toObject().value("refusal") ==
                  "prior refusal" &&
              toolParts.size() == 2 &&
              toolParts[0].toObject().value("text") ==
                  "Tool execution failed: screen failed" &&
              toolParts[1].toObject().value("file_id") == "file-test",
          "multimodal resource, refusal, and tool result serialization");

    // Unsupported provider-specific options should fail fast.
    for (auto makeUnsupported :
         {+[](LLMRequest &r) { r.options.reasoningBudgetTokens = 1024; },
          +[](LLMRequest &r) { r.options.stopSequences = {"END"}; }}) {
      LLMRequest bad;
      bad.input.messages.push_back({Role::User, {{std::string("hi")}}});
      makeUnsupported(bad);
      bool rejected = false;
      try {
        await(provider.generate(provider, models.front(), bad, ctx));
      } catch (const LLMException &error) {
        rejected = error.error().code == LLMErrorCode::UnsupportedCapability;
      }
      check(rejected, "Unsupported request option was not rejected");
    }

    std::unique_ptr<LLMStream> duplex(
        provider.generate_duplex(provider, models.front(), {}, nullptr, ctx));
    int canceled = 0;
    QObject::connect(duplex.get(), &LLMStream::canceled, &app,
                     [&] { ++canceled; });
    duplex->start();
    duplex->appendInput({std::string("pending")});
    duplex->cancel();
    duplex->finishInput();
    check(canceled == 1, "duplex cancellation");
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

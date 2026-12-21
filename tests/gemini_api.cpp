#include "agent/providers/geminiAPIProvider.hpp"
#include "context/globalContext.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
    return "http://127.0.0.1:" + std::to_string(server.serverPort()) +
           "/v1beta";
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
} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir root;
  lyra::GlobalContext ctx{ResourceManager{root.path()}};
  try {
    Server server;
    auto provider =
        makeGeminiProvider(ctx, {.name = "Google",
                                 .baseUrl = server.url(),
                                 .authentication = ApiKeyAuth{"gem-key"},
                                 .providerId = "mock-gemini"});
    check(provider.protocol == "gemini" && provider.name == "Google",
          "provider identity");

    server.body =
        R"({"models":[{"name":"models/gemini-2.5-pro","displayName":"Gemini 2.5 Pro","inputTokenLimit":1048576,"outputTokenLimit":65536,"supportedGenerationMethods":["generateContent","countTokens"],"thinking":true},{"name":"models/text-embedding-004","supportedGenerationMethods":["embedContent"]}]})";
    auto models = await(provider.get_models(provider, ctx));
    check(models.size() == 1 && models.front().id == "gemini-2.5-pro" &&
              models.front().providerId == "mock-gemini" &&
              models.front().name == QStringLiteral("Gemini 2.5 Pro") &&
              models.front().context_window == 1048576 &&
              models.front().max_output_tokens == 65536 &&
              models.front().capabilities.reasoning &&
              models.front().capabilities.reasoning_budget &&
              models.front().capabilities.audio,
          "model discovery");
    check(server.lastHeaders.startsWith("GET /v1beta/models") &&
              server.lastHeaders.toLower().contains("x-goog-api-key: gem-key"),
          "models path and auth header");
    check(&models.front().Provider == &provider, "model provider identity");
    static_assert(!std::is_polymorphic_v<Provider>);
    auto original = provider.get_models;
    provider.get_models = fallback::getModels;
    const auto &bound = models.front().Provider;
    check(await(bound.get_models(bound, ctx)).empty(),
          "model did not use updated function pointer");
    provider.get_models = original;

    LLMRequest request;
    request.input.messages.push_back(
        {Role::System, {{std::string("system rule")}}});
    request.input.messages.push_back(
        {Role::Developer, {{std::string("dev rule")}}});
    request.input.messages.push_back({Role::User, {{std::string("hello")}}});
    request.options.reasoningEffort = ReasoningEffort::Medium;
    request.options.reasoningSummary = ReasoningSummary::Auto;
    request.options.maxOutputTokens = 512;
    request.options.stopSequences = {"STOP_HERE"};
    request.options.promptCacheKey = "cachedContents/cache-1";
    request.options.responseFormat = ResponseFormat{
        .type = ResponseFormat::Type::JsonSchema,
        .schema =
            R"({"type":"object","properties":{"ok":{"type":"boolean"}}})"};
    request.tools.push_back({"lookup", "Look up", R"({"type":"object"})"});
    request.options.requiredTool = "lookup";

    server.body =
        R"({"candidates":[{"content":{"role":"model","parts":[{"thought":true,"text":"plan step","thoughtSignature":"sig-thought"},{"text":"hello"},{"functionCall":{"id":"call_1","name":"lookup","args":{"q":"abc"}},"thoughtSignature":"sig-call"}]},"finishReason":"STOP"}],"usageMetadata":{"promptTokenCount":12,"candidatesTokenCount":6,"thoughtsTokenCount":4,"cachedContentTokenCount":8}})";
    auto output =
        await(provider.generate(provider, models.front(), request, ctx));
    for (const auto &message : request.input.messages)
      check(!server.lastBody.contains(
                message.messageId.toByteArray(QUuid::WithoutBraces)),
            "Local message ID leaked into the provider request");
    check(server.lastHeaders.startsWith(
              "POST /v1beta/models/gemini-2.5-pro:generateContent"),
          "generateContent endpoint");
    check(output.text == "hello" && output.reasoning.size() == 1 &&
              output.reasoning[0].summary == "plan step" &&
              output.reasoning[0].context && output.toolCalls.size() == 1 &&
              output.toolCalls[0].id == "call_1" &&
              output.toolCalls[0].name == "lookup" &&
              output.toolCalls[0].arguments == R"({"q":"abc"})" &&
              output.toolCalls[0].context && output.items.size() == 3 &&
              output.finishReason == FinishReason::ToolCall && output.usage &&
              output.usage->inputTokens == 12 &&
              output.usage->outputTokens == 6 &&
              output.usage->reasoningTokens == 4 &&
              output.usage->cachedInputTokens == 8,
          "generate response parse");

    const auto submitted = QJsonDocument::fromJson(server.lastBody).object();
    const auto genConfig = submitted.value("generationConfig").toObject();
    const auto thinking = genConfig.value("thinkingConfig").toObject();
    const auto fnConfig = submitted.value("toolConfig")
                              .toObject()
                              .value("functionCallingConfig")
                              .toObject();
    check(submitted.value("systemInstruction")
                      .toObject()
                      .value("parts")
                      .toArray()
                      .size() == 2 &&
              submitted.value("cachedContent") == "cachedContents/cache-1" &&
              genConfig.value("maxOutputTokens").toInt() == 512 &&
              genConfig.value("stopSequences").toArray()[0] == "STOP_HERE" &&
              genConfig.value("responseMimeType") == "application/json" &&
              genConfig.value("responseJsonSchema").isObject() &&
              thinking.value("thinkingLevel") == "MEDIUM" &&
              thinking.value("includeThoughts") == true &&
              fnConfig.value("mode") == "ANY" &&
              fnConfig.value("allowedFunctionNames").toArray()[0] == "lookup",
          "generate request serialization");

    // Continuation: replay thoughtSignature on both thought and functionCall,
    // resolve ToolResult name from prior ToolCall, and verify foreign
    // stripping.
    LLMRequest continuation = request;
    continuation.options.reasoningEffort.reset();
    continuation.options.reasoningBudgetTokens = 2048;
    continuation.options.reasoningSummary.reset();
    LLMMessage assistant{Role::Assistant, {}};
    for (const auto &item : output.items)
      assistant.items.push_back(std::visit(
          [](const auto &value) -> LLMInputItem { return {value}; }, item));
    continuation.input.messages.push_back(assistant);
    continuation.input.messages.push_back(
        {Role::Tool, {{ToolResult{"call_1", {{std::string("done")}}, false}}}});
    await(provider.generate(provider, models.front(), continuation, ctx));
    const auto replay = QJsonDocument::fromJson(server.lastBody).object();
    const auto replayContents = replay.value("contents").toArray();
    const auto modelParts =
        replayContents[1].toObject().value("parts").toArray();
    const auto toolParts =
        replayContents[2].toObject().value("parts").toArray();
    const auto fnResp =
        toolParts[0].toObject().value("functionResponse").toObject();
    check(replay.value("generationConfig")
                      .toObject()
                      .value("thinkingConfig")
                      .toObject()
                      .value("thinkingBudget")
                      .toInt() == 2048 &&
              !replay.value("generationConfig")
                   .toObject()
                   .value("thinkingConfig")
                   .toObject()
                   .contains("includeThoughts") &&
              modelParts.size() == 3 &&
              modelParts[0].toObject().value("thoughtSignature") ==
                  "sig-thought" &&
              modelParts[2].toObject().value("thoughtSignature") ==
                  "sig-call" &&
              fnResp.value("name") == "lookup" &&
              fnResp.value("id") == "call_1" &&
              fnResp.value("response").toObject().value("result") == "done",
          "thoughtSignature replay, budget config, and tool name resolution");

    for (auto &item : continuation.input.messages[3].items) {
      if (auto *reasoning = std::get_if<ReasoningContent>(&item.data))
        reasoning->context->provider =
            "https://another-provider.example/v1beta";
      else if (auto *call = std::get_if<ToolCall>(&item.data))
        call->context->provider = "https://another-provider.example/v1beta";
    }
    await(provider.generate(provider, models.front(), continuation, ctx));
    check(!server.lastBody.contains("sig-thought") &&
              !server.lastBody.contains("sig-call") &&
              server.lastBody.contains("functionCall"),
          "foreign opaque contexts stripped while preserving portable call");

    // Upload file via multipart/related and feed into user + multimodal tool
    // result.
    server.body =
        R"({"file":{"name":"files/abc","uri":"https://generativelanguage.googleapis.com/v1beta/files/abc","mimeType":"audio/wav"}})";
    QTemporaryFile audioFile;
    check(audioFile.open() && audioFile.write("RIFF") == 4 && audioFile.flush(),
          "temporary audio file");
    auto audioResource = std::make_shared<const lyra::types::resource>(
        audioFile.fileName().toStdString(),
        lyra::types::resource::Metadata{"clip.wav", "audio/wav"});
    const auto prepared = await(provider.upload(provider, *audioResource, ctx));
    check(prepared.resource && prepared.uploaded, "missing upload cache");
    const auto &uploaded = *prepared.uploaded;
    check(
        server.lastHeaders.startsWith(
            "POST /upload/v1beta/files?uploadType=multipart") &&
            server.lastHeaders.toLower().contains("multipart/related") &&
            server.lastBody.contains("clip.wav") &&
            server.lastBody.contains("RIFF") && uploaded.protocol == "gemini" &&
            uploaded.provider == server.url() &&
            uploaded.fileId ==
                "https://generativelanguage.googleapis.com/v1beta/files/abc" &&
            uploaded.mimeType == "audio/wav",
        "Gemini multipart/related upload");

    server.body =
        R"({"candidates":[{"content":{"role":"model","parts":[{"text":"ok"}]},"finishReason":"STOP"}]})";
    LLMRequest multimodal;
    multimodal.input.messages.push_back(
        {Role::User,
         {{ResourceInput{audioResource, std::nullopt, uploaded}},
          {ResourceInput{audioResource}},
          {RemoteResource{"https://example.com/doc.pdf", "application/pdf"}}}});
    multimodal.input.messages.push_back(
        {Role::Tool,
         {{ToolResult{"call_2",
                      {{std::string("captured")}, {uploaded}},
                      true,
                      "capture"}}}});
    await(provider.generate(provider, models.front(), multimodal, ctx));
    const auto multiContents = QJsonDocument::fromJson(server.lastBody)
                                   .object()
                                   .value("contents")
                                   .toArray();
    // Consecutive User + Tool messages merge into a single "user" turn.
    check(multiContents.size() == 1 &&
              multiContents[0].toObject().value("role") == "user",
          "consecutive user/tool turn merging");
    const auto mergedParts =
        multiContents[0].toObject().value("parts").toArray();
    const auto multiToolResp =
        mergedParts[3].toObject().value("functionResponse").toObject();
    check(
        mergedParts.size() == 4 &&
            mergedParts[0]
                    .toObject()
                    .value("fileData")
                    .toObject()
                    .value("fileUri") ==
                "https://generativelanguage.googleapis.com/v1beta/files/abc" &&
            mergedParts[1]
                    .toObject()
                    .value("inlineData")
                    .toObject()
                    .value("mimeType") == "audio/wav" &&
            mergedParts[2]
                    .toObject()
                    .value("fileData")
                    .toObject()
                    .value("fileUri") == "https://example.com/doc.pdf" &&
            multiToolResp.value("response").toObject().value("error") ==
                "captured" &&
            multiToolResp.value("parts")
                    .toArray()[0]
                    .toObject()
                    .value("fileData")
                    .toObject()
                    .value("fileUri") ==
                "https://generativelanguage.googleapis.com/v1beta/files/abc",
        "multimodal uploaded, inline audio, remote, and tool result parts");

    for (auto reason : {"", "OTHER", "MALFORMED_FUNCTION_CALL"}) {
      auto candidate =
          QJsonDocument::fromJson(
              R"({"content":{"parts":[{"functionCall":{"name":"lookup","args":{}}}]}})")
              .object();
      if (*reason)
        candidate["finishReason"] = reason;
      server.body =
          QJsonDocument(QJsonObject{{"candidates", QJsonArray{candidate}}})
              .toJson();
      check(await(provider.generate(provider, models.front(), request, ctx))
                    .finishReason == FinishReason::Unknown,
            "Missing or abnormal finish reason authorized tool execution");
    }
    // Streaming SSE parsing and thought chunk merging.
    server.keepAlive = true;
    server.type = "text/event-stream";
    server.body =
        "data: "
        "{\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{"
        "\"thought\":true,\"text\":\"step 1 \"}]}}]}\n\n"
        "data: "
        "{\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{"
        "\"thought\":true,\"text\":\"step "
        "2\",\"thoughtSignature\":\"sig-s\"}]}}]}\r\n\r\n"
        "data: "
        "{\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{"
        "\"text\":\"hel\"}]}}]}\n\n"
        "data: "
        "{\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{"
        "\"text\":\"lo\"},{\"functionCall\":{\"id\":\"fc_s\",\"name\":"
        "\"lookup\","
        "\"args\":{\"k\":1}},\"thoughtSignature\":\"sig-fc\"}]},"
        "\"finishReason\":"
        "\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":7,"
        "\"candidatesTokenCount\":3,\"thoughtsTokenCount\":2}}\n\n";
    std::unique_ptr<LLMStream> stream(provider.generate_stream(
        provider, models.front(), request, nullptr, ctx));
    QEventLoop loop;
    std::string textAccum;
    std::string thoughtAccum;
    std::string argAccum;
    int finishedCalls = 0;
    bool usageSeen = false;
    bool failed = false;
    LLMOutput finalOutput;
    QObject::connect(stream.get(), &LLMStream::textDelta, &loop,
                     [&](const std::string &delta) { textAccum += delta; });
    QObject::connect(stream.get(), &LLMStream::reasoningDelta, &loop,
                     [&](ReasoningTextKind kind, const std::string &delta) {
                       if (kind == ReasoningTextKind::Summary)
                         thoughtAccum += delta;
                     });
    QObject::connect(stream.get(), &LLMStream::toolCallDelta, &loop,
                     [&](const std::string &id, const std::string &delta) {
                       if (id == "fc_s")
                         argAccum += delta;
                     });
    QObject::connect(stream.get(), &LLMStream::toolCallFinished, &loop,
                     [&](const ToolCall &) { ++finishedCalls; });
    QObject::connect(stream.get(), &LLMStream::usageUpdated, &loop,
                     [&](const TokenUsage &u) {
                       usageSeen = u.inputTokens == 7 && u.reasoningTokens == 2;
                     });
    QObject::connect(stream.get(), &LLMStream::finished, &loop,
                     [&](const LLMOutput &result) {
                       finalOutput = result;
                       loop.quit();
                     });
    QObject::connect(stream.get(), &LLMStream::failed, &loop,
                     [&](const LLMError &) {
                       failed = true;
                       loop.quit();
                     });
    stream->start();
    loop.exec();
    check(
        server.lastHeaders.startsWith(
            "POST /v1beta/models/gemini-2.5-pro:streamGenerateContent?alt=sse"),
        "streamGenerateContent SSE endpoint");
    check(
        !failed && textAccum == "hello" && thoughtAccum == "step 1 step 2" &&
            argAccum == R"({"k":1})" && finishedCalls == 1 && usageSeen &&
            finalOutput.text == "hello" && finalOutput.reasoning.size() == 1 &&
            finalOutput.reasoning[0].summary == "step 1 step 2" &&
            finalOutput.reasoning[0].context &&
            finalOutput.reasoning[0].context->payload.contains("sig-s") &&
            finalOutput.toolCalls.size() == 1 &&
            finalOutput.toolCalls[0].context && finalOutput.items.size() == 3 &&
            finalOutput.finishReason == FinishReason::ToolCall,
        "Gemini SSE stream accumulation");

    const auto connections = server.connections;
    server.body = QByteArray("data: "
                             "{\"candidates\":[{\"content\":{\"parts\":[{"
                             "\"thought\":true,\"text\":\"xyz\"}]}}]}\n\n")
                      .repeated(4000);
    server.body += "data: "
                   "{\"candidates\":[{\"content\":{\"parts\":[{\"thought\":"
                   "true,\"thoughtSignature\":\"end\"},{\"thought\":true,"
                   "\"text\":\"last\"}]},\"finishReason\":\"STOP\"}]}\n\n";
    stream.reset(provider.generate_stream(provider, models.front(), request,
                                          nullptr, ctx));
    QObject::connect(stream.get(), &LLMStream::finished, &loop,
                     [&](const LLMOutput &value) {
                       finalOutput = value;
                       loop.quit();
                     });
    QObject::connect(stream.get(), &LLMStream::failed, &loop,
                     [&](const LLMError &) {
                       failed = true;
                       loop.quit();
                     });
    stream->start();
    loop.exec();
    check(!failed && finalOutput.reasoning.size() == 2 &&
              finalOutput.items.size() == 2 &&
              finalOutput.reasoning[0].summary->size() == 12000 &&
              finalOutput.reasoning[0].context->payload.contains("end") &&
              std::get<ReasoningContent>(finalOutput.items[1]).summary ==
                  "last" &&
              finalOutput.reasoning[1].context->payload.contains("last"),
          "Lost signed or final pending thought");
    check(server.connections == connections,
          "Gemini streams opened another connection");
    server.keepAlive = false;
    // Error mapping: 429 RESOURCE_EXHAUSTED and 400 token limit.
    server.type = "application/json";
    server.status = "429 Too Many Requests";
    server.body =
        R"({"error":{"code":429,"message":"quota exceeded","status":"RESOURCE_EXHAUSTED"}})";
    try {
      await(provider.generate(provider, models.front(), request, ctx));
      check(false, "expected 429 error");
    } catch (const LLMException &error) {
      check(error.error().code == LLMErrorCode::RateLimit &&
                error.error().httpStatus == 429 &&
                error.error().providerCode == "RESOURCE_EXHAUSTED",
            "rate limit error mapping");
    }

    server.status = "400 Bad Request";
    server.body =
        R"({"error":{"code":400,"message":"The input token count exceeds the maximum number of tokens allowed","status":"INVALID_ARGUMENT"}})";
    try {
      await(provider.generate(provider, models.front(), request, ctx));
      check(false, "expected context length error");
    } catch (const LLMException &error) {
      check(error.error().code == LLMErrorCode::ContextLengthExceeded,
            "context length error mapping");
    }

    // Request option validation & duplex unsupported capability.
    {
      LLMRequest invalidReq;
      invalidReq.input.messages.push_back({Role::User, {{std::string("hi")}}});
      invalidReq.options.reasoningEffort = ReasoningEffort::Low;
      invalidReq.options.reasoningBudgetTokens = 1024;
      bool rejected = false;
      try {
        await(provider.generate(provider, models.front(), invalidReq, ctx));
      } catch (const LLMException &error) {
        rejected = error.error().code == LLMErrorCode::InvalidRequest;
      }
      check(rejected, "conflicting reasoning effort and budget not rejected");
    }
    {
      LLMRequest noParallel;
      noParallel.input.messages.push_back({Role::User, {{std::string("hi")}}});
      noParallel.options.parallelToolCalls = false;
      bool rejected = false;
      try {
        await(provider.generate(provider, models.front(), noParallel, ctx));
      } catch (const LLMException &error) {
        rejected = error.error().code == LLMErrorCode::UnsupportedCapability;
      }
      check(rejected, "unsupported parallelToolCalls=false not rejected");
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

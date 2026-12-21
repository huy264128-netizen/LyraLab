#include "agent/agentTypes.hpp"
#include "resource/resourceManager.hpp"
#include "session/session.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

using namespace lyra::desktop;

namespace {
void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}
} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  try {
    QTemporaryDir root;
    check(root.isValid(), "Unable to create test directory");
    const auto sourcePath = root.filePath("原始文件.txt");
    QFile source(sourcePath);
    check(source.open(QIODevice::WriteOnly) && source.write("example") == 7,
          "Unable to write test file");
    source.close();

    const auto store = root.filePath("Resources");
    ResourceManager resources(store);
    const auto id =
        resources
            .importResource(lyra::types::resource(sourcePath.toStdString()))
            .result();

    ReasoningContent summary{
        .summary = "reasoning summary",
        .context = ReasoningContext{
            "responses", "test-provider", "test-model",
            R"({"type":"reasoning","id":"rs_1","encrypted_content":"opaque"})"}};
    ReasoningContent hidden{
        .context = ReasoningContext{
            "responses", "test-provider", "test-model",
            R"({"type":"reasoning","id":"rs_2","encrypted_content":"hidden"})"}};
    ToolCall toolCall{
        "call_1", "lookup", "{}",
        ProviderContext{
            "responses", "test-provider", "test-model",
            R"({"type":"function_call","id":"fc_1","call_id":"call_1","name":"lookup","arguments":"{}"})"}};
    LLMOutput generated;
    generated.items = {summary, std::string("answer"),
                       RefusalContent{"policy refusal"}, hidden, toolCall};
    const auto assistant = RestoredMessage::fromLLMOutput(generated);
    UploadedFile uploaded{"responses",  "test-provider", "file-1",
                          "text/plain", "原始文件.txt",  ImageDetail::Low};
    RemoteResource remote{"https://example.com/pic.png", "image/png", "pic.png",
                          ImageDetail::High};
    RestoredInput history{{
        {Role::System, {{std::string("instructions")}}},
        {Role::Developer, {{std::string("developer")}}},
        {Role::User,
         {{std::string("你好")},
          {RestoredResource{id, ImageDetail::High, uploaded}},
          {RestoredResource{id}},
          {uploaded},
          {remote}}},
        assistant,
        {Role::Tool,
         {{RestoredToolResult{"call_1",
                              {{std::string("failed")},
                               {RestoredResource{id, ImageDetail::Low}},
                               {remote}},
                              true,
                              "lookup"}}}},
    }};

    const auto encoded = QJsonDocument(history.toJson()).toJson();
    check(!encoded.contains(sourcePath.toUtf8()), "Source path was persisted");
    const auto parsed =
        RestoredInput::fromJson(QJsonDocument::fromJson(encoded).array());
    const auto displayed = toDisplayMessageList(parsed);
    for (std::size_t i = 0; i < history.messages.size(); ++i) {
      const auto messageId = history.messages[i].messageId;
      check(!messageId.isNull() && messageId == parsed.messages[i].messageId &&
                messageId == displayed.at(i).messageId,
            "Message ID changed during persistence or display");
    }
    check(DisplayMessage::fromLLMOutput(generated).messageId ==
              assistant.messageId,
          "Display and stored assistant output have different identities");
    History repeated;
    repeated.append(assistant);
    repeated.append(assistant);
    const auto &copies = repeated.storedInput().messages;
    check(copies.front().messageId == assistant.messageId &&
              copies.back().messageId != assistant.messageId,
          "Repeated message did not receive its own identity");
    const auto ids = parsed.resourceIds();
    check(ids.size() == 3 && ids[0] == id && ids[1] == id && ids[2] == id,
          "Resource reference multiplicity lost");

    const auto runtime = parsed.toLLMInput(resources);
    const auto &resourceInput =
        std::get<ResourceInput>(runtime.messages[2].items[1].data);
    check(resourceInput.resource->name() == "原始文件.txt" &&
              resourceInput.resource->mimeType() == "text/plain" &&
              resourceInput.resource->open()->readAll() == "example" &&
              resourceInput.detail == ImageDetail::High &&
              resourceInput.uploaded &&
              resourceInput.uploaded->fileId == "file-1",
          "Resource restoration failed");
    const auto &restoredUploaded =
        std::get<UploadedFile>(runtime.messages[2].items[3].data);
    const auto &restoredRemote =
        std::get<RemoteResource>(runtime.messages[2].items[4].data);
    check(restoredUploaded.fileId == "file-1" &&
              restoredRemote.url == "https://example.com/pic.png" &&
              restoredRemote.detail == ImageDetail::High,
          "Uploaded or remote resource restoration failed");
    const auto &reasoning =
        std::get<ReasoningContent>(runtime.messages[3].items[0].data);
    const auto &refusal =
        std::get<RefusalContent>(runtime.messages[3].items[2].data);
    const auto &opaque =
        std::get<ReasoningContent>(runtime.messages[3].items[3].data);
    check(reasoning.summary == summary.summary && !reasoning.text &&
              reasoning.context->payload == summary.context->payload &&
              refusal.text == "policy refusal" && !opaque.summary &&
              !opaque.text &&
              opaque.context->payload == hidden.context->payload,
          "Reasoning or refusal content was not preserved");
    const auto &call = std::get<ToolCall>(runtime.messages[3].items[4].data);
    const auto &result =
        std::get<ToolResult>(runtime.messages[4].items[0].data);
    check(
        call.id == result.callId && call.arguments == "{}" && call.context &&
            call.context->payload == toolCall.context->payload &&
            result.isError && result.name == "lookup" &&
            result.content.size() == 3 &&
            std::get<std::string>(result.content[0].data) == "failed" &&
            std::get<ResourceInput>(result.content[1].data).resource->name() ==
                "原始文件.txt" &&
            std::get<RemoteResource>(result.content[2].data).url ==
                "https://example.com/pic.png",
        "Tool call/result restoration failed");
    check(RestoredInput::fromLLMInput(runtime, resources).toJson() ==
              history.toJson(),
          "Runtime round trip changed stored history");

    lyra::GlobalContext global{resources};
    lyra::session defaultSession(global);
    check(&defaultSession.global() == &global &&
              &defaultSession.mainAgent().owningSession() == &defaultSession &&
              defaultSession.agents().size() == 1 &&
              defaultSession.agents().front().get() ==
                  &defaultSession.mainAgent() &&
              defaultSession.mainAgent().tools().empty(),
          "Default session did not create its main agent");

    std::vector<lyra::tool> agentTools;
    agentTools.emplace_back(lyra::tool_define{.tool = "lookup"});
    lyra::session session(global, std::move(agentTools), QUuid::createUuid(),
                          lyra::SessionContext{.workingDirectory = "/proj"});
    auto &firstAgent = session.mainAgent();

    using CreateAgent = Agent &(lyra::SessionImpl &, std::vector<lyra::tool>);
    static bool createHookCalled = false;
    check(lyra::ReflectedSession::reflection_info.replace_method<CreateAgent>(
              "createAgent",
              +[](lyra::SessionImpl &impl,
                  std::vector<lyra::tool> tools) -> Agent & {
                createHookCalled = true;
                return impl.createAgent(std::move(tools));
              }),
          "Unable to install session hook");
    auto &secondAgent = session.createAgent(std::vector<lyra::tool>{});
    check(lyra::ReflectedSession::reflection_info.restore_method<CreateAgent>(
              "createAgent") &&
              createHookCalled,
          "Session did not dispatch through its reflected alias");
    check(&session.global() == &global &&
              session.context().workingDirectory == "/proj" &&
              &firstAgent.owningSession() == &session &&
              &secondAgent.owningSession() == &session &&
              session.agents().size() == 2 &&
              session.agents().front().get() == &firstAgent &&
              session.agents().back().get() == &secondAgent &&
              &session.mainAgent() == &firstAgent &&
              firstAgent.tools().size() == 1 && secondAgent.tools().empty(),
          "Session agent ownership or tools were not preserved");

    using GetHistory = History &(AgentImpl &);
    static bool agentHookCalled = false;
    check(Agent::reflection_info.replace_method<GetHistory>(
              "history",
              +[](AgentImpl &impl) -> History & {
                agentHookCalled = true;
                return impl.history();
              }),
          "Unable to install agent hook");
    auto &firstHistory = firstAgent.history();
    check(Agent::reflection_info.restore_method<GetHistory>("history") &&
              agentHookCalled,
          "Agent did not dispatch through its reflected alias");

    using AppendOutput = void(HistoryImpl &, const LLMOutput &);
    static bool historyHookCalled = false;
    check(History::reflection_info.replace_method<AppendOutput>(
              "appendOutput",
              +[](HistoryImpl &impl, const LLMOutput &output) {
                historyHookCalled = true;
                impl.appendOutput(output);
              }),
          "Unable to install history hook");
    firstHistory.appendMessage(runtime.messages[2], resources);
    firstHistory.appendOutput(generated);
    check(
        History::reflection_info.restore_method<AppendOutput>("appendOutput") &&
            historyHookCalled,
        "History did not dispatch through its reflected alias");
    firstAgent.history().append(history.messages[4]);
    secondAgent.history().append(history.messages[0]);
    RestoredInput expected{
        {history.messages[2], assistant, history.messages[4]}};
    check(firstAgent.history().storedInput().toJson() == expected.toJson() &&
              secondAgent.history().storedInput().messages.size() == 1 &&
              secondAgent.history().storedInput().messages.front().role ==
                  Role::System,
          "Agent histories were not independent or messages lost their order");

    const History reloaded(firstAgent.history().storedInput());
    check(RestoredInput::fromLLMInput(reloaded.toLLMInput(resources), resources)
                  .toJson() == expected.toJson(),
          "Agent history reconstruction lost message content");

    auto original = reloaded.toLLMInput(resources);
    auto reused = reloaded.toLLMInput(resources);
    check(original.messages[1].items.constData() ==
              reused.messages[1].items.constData(),
          "Repeated history conversion rebuilt immutable payloads");
    reused.messages[1].items.clear();
    check(!original.messages[1].items.empty() &&
              reloaded.toLLMInput(resources).messages[1].items.size() ==
                  original.messages[1].items.size(),
          "Editing one request corrupted cached history");
    bool wrongStore = false;
    try {
      reloaded.toLLMInput(ResourceManager{root.filePath("other-store")});
    } catch (const std::exception &) {
      wrongStore = true;
    }
    check(wrongStore, "History used cached attachments across resource stores");

    // Legacy text-only tool_result JSON remains deserializable.
    const auto legacyItem =
        RestoredMessageItem::fromJson({{"type", "tool_result"},
                                       {"call_id", "legacy_call"},
                                       {"output", "legacy text"},
                                       {"is_error", false}});
    const auto &legacyResult = std::get<RestoredToolResult>(legacyItem.data);
    check(legacyResult.callId == "legacy_call" &&
              legacyResult.content.size() == 1 &&
              std::get<std::string>(legacyResult.content[0].data) ==
                  "legacy text",
          "Legacy tool_result format failed to parse");

    const auto display = toDisplayMessageList(parsed);
    check(
        display.size() == 5 && display[2].role == Role::User &&
            std::get<QString>(display[2].items[0].data) ==
                QStringLiteral("你好") &&
            std::get<QUuid>(display[2].items[1].data) == id &&
            std::get<DisplayRemoteResource>(display[2].items[3].data).source ==
                QStringLiteral("file-1") &&
            std::get<DisplayRemoteResource>(display[2].items[4].data).label ==
                QStringLiteral("pic.png"),
        "Display message text or resource conversion failed");
    const auto &displayReasoning =
        std::get<DisplayReasoningContent>(display[3].items[0].data);
    const auto &displayRefusal =
        std::get<DisplayRefusalContent>(display[3].items[2].data);
    const auto &displayHidden =
        std::get<DisplayReasoningContent>(display[3].items[3].data);
    const auto &displayCall =
        std::get<DisplayToolCall>(display[3].items[4].data);
    const auto &displayResult =
        std::get<DisplayToolResult>(display[4].items[0].data);
    check(displayReasoning.summary == QStringLiteral("reasoning summary") &&
              !displayReasoning.text &&
              displayRefusal.text == QStringLiteral("policy refusal") &&
              !displayHidden.summary && !displayHidden.text &&
              displayCall.id == displayResult.callId &&
              displayCall.name == QStringLiteral("lookup") &&
              displayCall.arguments == QStringLiteral("{}") &&
              displayResult.name == QStringLiteral("lookup") &&
              displayResult.content.size() == 3 &&
              std::get<QString>(displayResult.content[0].data) ==
                  QStringLiteral("failed") &&
              std::get<QUuid>(displayResult.content[1].data) == id &&
              std::get<DisplayRemoteResource>(displayResult.content[2].data)
                      .label == QStringLiteral("pic.png") &&
              displayResult.isError,
          "Display reasoning, refusal, or tool conversion failed");
    const auto displayOutput = DisplayMessage::fromLLMOutput(generated);
    check(
        displayOutput.role == Role::Assistant &&
            displayOutput.items.size() == 5 &&
            std::get<QString>(displayOutput.items[1].data) ==
                QStringLiteral("answer") &&
            std::get<DisplayRefusalContent>(displayOutput.items[2].data).text ==
                QStringLiteral("policy refusal"),
        "Direct model output conversion failed");

    bool badInput = false;
    try {
      RestoredMessage::fromLLMMessage(
          {Role::User,
           {{ResourceInput{std::make_shared<const lyra::types::resource>(
               sourcePath.toStdString())}}}},
          resources);
    } catch (const std::invalid_argument &) {
      badInput = true;
    }
    check(badInput, "Unmanaged resource should be rejected");

    bool malformed = false;
    try {
      RestoredMessageItem::fromJson({{"type", "resource"}, {"id", "invalid"}});
    } catch (const std::invalid_argument &) {
      malformed = true;
    }
    check(malformed, "Malformed resource UUID accepted");

    // Conversions and JSON serialization must not create persistent references.
    resources.release(id);
    bool missing = false;
    try {
      parsed.toLLMInput(resources);
    } catch (const std::exception &) {
      missing = true;
    }
    check(missing, "Missing resource was silently ignored");
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

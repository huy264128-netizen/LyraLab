#include "geminiAPIProvider.hpp"

#include "context/globalContext.hpp"
#include <QFutureWatcher>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QPointer>
#include <QPromise>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <limits>
#include <unordered_map>

namespace lyra::desktop {
namespace {
enum Field : std::size_t { BaseUrl, AuthId, Timeout, IncludeThoughts };

struct Config {
  explicit Config(const Provider &provider)
      : baseUrl(provider.data.at(BaseUrl)), authId(provider.data.at(AuthId)),
        timeout(std::stoll(provider.data.at(Timeout))),
        includeThoughts(provider.data.at(IncludeThoughts) == "1") {}

  std::string baseUrl;
  std::string authId;
  std::chrono::milliseconds timeout;
  bool includeThoughts;
};

QString utf8(const std::string &value) { return QString::fromUtf8(value); }

std::string text(const QJsonObject &object, const char *key) {
  return object.value(QLatin1String(key)).toString().toStdString();
}

[[noreturn]] void invalid(std::string message) {
  throw LLMException({LLMErrorCode::InvalidRequest, std::move(message)});
}

QJsonObject parseObject(const QByteArray &data,
                        LLMErrorCode code = LLMErrorCode::Unknown) {
  QJsonParseError error;
  auto document = QJsonDocument::fromJson(data, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    throw LLMException({code, "Invalid JSON object"});
  return document.object();
}

QJsonObject parseArguments(const std::string &arguments) {
  if (arguments.empty())
    return {};
  return parseObject(QByteArray::fromStdString(arguments),
                     LLMErrorCode::InvalidRequest);
}

bool containsIgnoreCase(const std::string &haystack, const char *needle) {
  return QString::fromUtf8(haystack).contains(QLatin1String(needle),
                                              Qt::CaseInsensitive);
}

LLMError apiError(const QJsonObject &object, std::optional<int> status = {}) {
  auto error = object.value("error").toObject();
  if (error.isEmpty())
    error = object;
  LLMError result;
  result.httpStatus = status;
  if (!result.httpStatus && error.value("code").isDouble())
    result.httpStatus = error.value("code").toInt();
  result.message = text(error, "message");
  if (result.message.empty())
    result.message = "Gemini API request failed";
  auto code = text(error, "status");
  if (!code.empty())
    result.providerCode = code;

  if (result.httpStatus == 401 || code == "UNAUTHENTICATED")
    result.code = LLMErrorCode::Authentication;
  else if (result.httpStatus == 403 || code == "PERMISSION_DENIED")
    result.code = LLMErrorCode::PermissionDenied;
  else if (result.httpStatus == 429 || code == "RESOURCE_EXHAUSTED")
    result.code = LLMErrorCode::RateLimit;
  else if (result.httpStatus == 408 || result.httpStatus == 504 ||
           code == "DEADLINE_EXCEEDED")
    result.code = LLMErrorCode::Timeout;
  else if ((code == "INVALID_ARGUMENT" || result.httpStatus == 400) &&
           (containsIgnoreCase(result.message, "token count exceeds") ||
            containsIgnoreCase(result.message, "maximum number of tokens") ||
            containsIgnoreCase(result.message, "context length")))
    result.code = LLMErrorCode::ContextLengthExceeded;
  else if ((result.httpStatus && *result.httpStatus >= 500) ||
           code == "INTERNAL" || code == "UNAVAILABLE")
    result.code = LLMErrorCode::ServerError;
  else if ((result.httpStatus && *result.httpStatus >= 400) ||
           code == "INVALID_ARGUMENT" || code == "FAILED_PRECONDITION" ||
           code == "NOT_FOUND")
    result.code = LLMErrorCode::InvalidRequest;
  return result;
}

LLMError replyError(QNetworkReply &reply, const QByteArray &body) {
  auto statusValue = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute);
  std::optional<int> status;
  if (statusValue.isValid())
    status = statusValue.toInt();
  if (status && *status >= 400) {
    auto result = apiError(QJsonDocument::fromJson(body).object(), status);
    if (result.message == "Gemini API request failed")
      result.message = reply.errorString().toStdString();
    return result;
  }
  auto code = reply.error() == QNetworkReply::TimeoutError
                  ? LLMErrorCode::Timeout
                  : LLMErrorCode::Network;
  return {code, reply.errorString().toStdString(), status};
}

LLMError currentError() {
  try {
    throw;
  } catch (const LLMException &error) {
    return error.error();
  } catch (const std::exception &error) {
    return {LLMErrorCode::Unknown, error.what()};
  } catch (...) {
    return {LLMErrorCode::Unknown, "Unknown provider failure"};
  }
}

QUrl parseBaseUrl(const Config &config) {
  QUrl url(utf8(config.baseUrl));
  if (!url.isValid() || url.host().isEmpty() ||
      (url.scheme() != "https" && url.scheme() != "http") || url.hasQuery() ||
      url.hasFragment() || !url.userInfo().isEmpty())
    invalid("Invalid Gemini API base URL");
  auto path = url.path();
  while (path.endsWith('/'))
    path.chop(1);
  url.setPath(path);
  return url;
}

QNetworkRequest
buildNetworkRequest(const Config &config, const QUrl &url,
                    std::optional<std::chrono::milliseconds> timeout = {}) {
  auto effectiveTimeout = config.timeout;
  if (timeout) {
    if (timeout->count() <= 0)
      invalid("Invalid request timeout");
    effectiveTimeout = *timeout;
  }
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setRawHeader("Accept", "application/json");
  request.setTransferTimeout(static_cast<int>(std::clamp<long long>(
      effectiveTimeout.count(), 1, std::numeric_limits<int>::max())));
  return request;
}

QNetworkRequest
requestFor(const Config &config, const QString &endpoint,
           const QUrlQuery &query = {},
           std::optional<std::chrono::milliseconds> timeout = {}) {
  auto url = parseBaseUrl(config);
  url.setPath(url.path() + '/' + endpoint);
  if (!query.isEmpty())
    url.setQuery(query);
  return buildNetworkRequest(config, url, timeout);
}

QNetworkRequest uploadRequestFor(const Config &config) {
  auto url = parseBaseUrl(config);
  auto path = url.path();
  const auto slash = path.lastIndexOf('/');
  const auto last = slash >= 0 ? path.mid(slash + 1) : path;
  if (last == "v1" || last == "v1beta" || last == "v1alpha") {
    const auto prefix = slash > 0 ? path.left(slash) : QString{};
    url.setPath(prefix + "/upload/" + last + "/files");
  } else {
    url.setPath(path + "/upload/files");
  }
  QUrlQuery query;
  query.addQueryItem("uploadType", "multipart");
  url.setQuery(query);
  return buildNetworkRequest(config, url);
}

QString modelEndpoint(const std::string &model, const char *action) {
  if (model.empty())
    invalid("Model ID cannot be empty");
  const auto id = utf8(model);
  if (id.contains('?') || id.contains('#') || id.contains(".."))
    invalid("Invalid Gemini model ID");
  const auto resource =
      id.startsWith("models/") ? id : QStringLiteral("models/") + id;
  return resource + ':' + QLatin1String(action);
}

std::string stripModelPrefix(std::string id) {
  constexpr std::string_view prefix = "models/";
  if (id.starts_with(prefix))
    id.erase(0, prefix.size());
  return id;
}

QNetworkReply *
postGenerate(GlobalContext &ctx, const Config &config, const std::string &model,
             const QJsonObject &body, bool stream,
             std::optional<std::chrono::milliseconds> timeout = {}) {
  QUrlQuery query;
  if (stream)
    query.addQueryItem("alt", "sse");
  auto request =
      requestFor(config,
                 modelEndpoint(model, stream ? "streamGenerateContent"
                                             : "generateContent"),
                 query, timeout);
  request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  if (stream)
    request.setRawHeader("Accept", "text/event-stream");
  return ctx.network.post(
      ctx.authentication.authorizeApiKey(config.authId, request),
      QJsonDocument(body).toJson(QJsonDocument::Compact));
}

bool matchesProvider(const UploadedFile &uploaded, const Config &config) {
  return uploaded.protocol == "gemini" && uploaded.provider == config.baseUrl &&
         !uploaded.fileId.empty();
}

QJsonObject uploadedFilePart(const UploadedFile &uploaded,
                             const Config &config) {
  if (!matchesProvider(uploaded, config))
    invalid("Uploaded file does not match this Gemini API provider");
  return {{"fileData", QJsonObject{{"mimeType", utf8(uploaded.mimeType)},
                                   {"fileUri", utf8(uploaded.fileId)}}}};
}

QJsonObject remoteResourcePart(const RemoteResource &remote) {
  QUrl url(utf8(remote.url));
  if (!url.isValid() || url.host().isEmpty() ||
      (url.scheme() != "https" && url.scheme() != "http"))
    invalid("Invalid remote resource URL");
  return {{"fileData", QJsonObject{{"mimeType", utf8(remote.mimeType)},
                                   {"fileUri", utf8(remote.url)}}}};
}

QJsonObject resourcePart(const ResourceInput &input, const Config &config) {
  if (!input.resource)
    invalid("Resource inputs require a valid resource");
  if (input.uploaded && matchesProvider(*input.uploaded, config))
    return uploadedFilePart(*input.uploaded, config);
  const auto &resource = *input.resource;
  auto device = resource.open();
  // Gemini inline requests are bounded; larger media should use upload().
  constexpr qint64 limit = qint64{20} * 1024 * 1024;
  QByteArray bytes;
  while (!device->atEnd()) {
    const auto chunk = device->read(qint64{64} * 1024);
    if (chunk.isEmpty())
      throw LLMException(
          {LLMErrorCode::InvalidRequest, "Could not read resource"});
    bytes += chunk;
    if (bytes.size() > limit)
      invalid("Inline resource exceeds 20 MiB");
  }
  return {{"inlineData",
           QJsonObject{{"mimeType", utf8(resource.mimeType())},
                       {"data", QString::fromLatin1(bytes.toBase64())}}}};
}

std::optional<QJsonObject> replayReasoning(const ReasoningContent &reasoning,
                                           const Config &config,
                                           const std::string &model) {
  if (!reasoning.context)
    return std::nullopt;
  const auto &context = *reasoning.context;
  if (context.protocol != "gemini" || context.provider != config.baseUrl ||
      context.model != model)
    return std::nullopt;
  auto part = parseObject(QByteArray::fromStdString(context.payload),
                          LLMErrorCode::InvalidRequest);
  if (!part.value("thought").toBool() && !part.contains("thoughtSignature"))
    invalid("Invalid Gemini reasoning context");
  return part;
}

QJsonObject replayToolCall(const ToolCall &call, const Config &config,
                           const std::string &model) {
  if (call.context) {
    const auto &context = *call.context;
    if (context.protocol == "gemini" && context.provider == config.baseUrl &&
        context.model == model) {
      auto part = parseObject(QByteArray::fromStdString(context.payload),
                              LLMErrorCode::InvalidRequest);
      if (!part.value("functionCall").isObject())
        invalid("Invalid Gemini tool call context");
      return part;
    }
  }
  QJsonObject functionCall{{"name", utf8(call.name)},
                           {"args", parseArguments(call.arguments)}};
  if (!call.id.empty())
    functionCall["id"] = utf8(call.id);
  return {{"functionCall", functionCall}};
}

QJsonObject
toolResultPart(const ToolResult &result, const Config &config,
               const std::unordered_map<std::string, std::string> &callNames) {
  std::string toolName;
  if (result.name && !result.name->empty()) {
    toolName = *result.name;
  } else if (const auto it = callNames.find(result.callId);
             it != callNames.end()) {
    toolName = it->second;
  } else {
    invalid("Gemini tool results require a tool name or matching prior tool "
            "call");
  }

  QString textOutput;
  QJsonArray mediaParts;
  for (const auto &item : result.content) {
    if (const auto *string = std::get_if<std::string>(&item.data)) {
      textOutput += utf8(*string);
    } else if (const auto *resource = std::get_if<ResourceInput>(&item.data)) {
      mediaParts.append(resourcePart(*resource, config));
    } else if (const auto *uploaded = std::get_if<UploadedFile>(&item.data)) {
      mediaParts.append(uploadedFilePart(*uploaded, config));
    } else {
      const auto &remote = std::get<RemoteResource>(item.data);
      mediaParts.append(remoteResourcePart(remote));
    }
  }

  QJsonObject responseObj;
  if (result.isError)
    responseObj["error"] = textOutput.isEmpty()
                               ? QStringLiteral("Tool execution failed")
                               : textOutput;
  else
    responseObj["result"] = textOutput;

  QJsonObject functionResponse{{"name", utf8(toolName)},
                               {"response", responseObj}};
  if (!result.callId.empty())
    functionResponse["id"] = utf8(result.callId);
  if (!mediaParts.isEmpty())
    functionResponse["parts"] = mediaParts;
  return {{"functionResponse", functionResponse}};
}

void addTools(QJsonObject &body, const LLMRequest &request) {
  const auto &options = request.options;
  if (options.parallelToolCalls && !*options.parallelToolCalls)
    throw LLMException(
        {LLMErrorCode::UnsupportedCapability,
         "Gemini API does not support disabling parallel tool calls"});

  QJsonArray declarations;
  for (const auto &tool : request.tools) {
    QJsonObject declaration{
        {"name", utf8(tool.name)},
        {"description", utf8(tool.description)},
        {"parametersJsonSchema",
         parseObject(QByteArray::fromStdString(tool.parametersSchema),
                     LLMErrorCode::InvalidRequest)}};
    declarations.append(declaration);
  }
  if (!declarations.isEmpty())
    body["tools"] =
        QJsonArray{QJsonObject{{"functionDeclarations", declarations}}};

  QJsonObject functionCallingConfig;
  if (options.requiredTool) {
    if (options.toolChoice && *options.toolChoice == ToolChoice::None)
      invalid("A required tool cannot be combined with tool choice none");
    if (std::ranges::none_of(request.tools, [&](const ToolDefinition &tool) {
          return tool.name == *options.requiredTool;
        }))
      invalid("Required tool is missing");
    functionCallingConfig["mode"] = "ANY";
    functionCallingConfig["allowedFunctionNames"] =
        QJsonArray{utf8(*options.requiredTool)};
  } else if (options.toolChoice) {
    switch (*options.toolChoice) {
    case ToolChoice::None:
      functionCallingConfig["mode"] = "NONE";
      break;
    case ToolChoice::Auto:
      functionCallingConfig["mode"] = "AUTO";
      break;
    case ToolChoice::Required:
      if (declarations.isEmpty())
        invalid("Tool choice requires at least one tool");
      functionCallingConfig["mode"] = "ANY";
      break;
    }
  }
  if (!functionCallingConfig.isEmpty())
    body["toolConfig"] =
        QJsonObject{{"functionCallingConfig", functionCallingConfig}};
}

void addGenerationConfig(QJsonObject &body, const Config &config,
                         const GenerationOptions &options) {
  QJsonObject generationConfig;
  if (options.maxOutputTokens) {
    if (*options.maxOutputTokens == 0 ||
        *options.maxOutputTokens >
            static_cast<std::size_t>(std::numeric_limits<int>::max()))
      invalid("Invalid max output tokens");
    generationConfig["maxOutputTokens"] =
        static_cast<int>(*options.maxOutputTokens);
  }
  if (!options.stopSequences.empty()) {
    QJsonArray stops;
    for (const auto &stop : options.stopSequences)
      stops.append(utf8(stop));
    generationConfig["stopSequences"] = stops;
  }
  if (options.responseFormat) {
    switch (options.responseFormat->type) {
    case ResponseFormat::Type::Text:
      generationConfig["responseMimeType"] = "text/plain";
      break;
    case ResponseFormat::Type::JsonObject:
      generationConfig["responseMimeType"] = "application/json";
      break;
    case ResponseFormat::Type::JsonSchema:
      if (!options.responseFormat->schema)
        invalid("JSON schema format requires a schema");
      generationConfig["responseMimeType"] = "application/json";
      generationConfig["responseJsonSchema"] = parseObject(
          QByteArray::fromStdString(*options.responseFormat->schema),
          LLMErrorCode::InvalidRequest);
      break;
    }
  }

  if (options.reasoningEffort && options.reasoningBudgetTokens)
    invalid("Cannot specify both reasoningEffort and reasoningBudgetTokens");
  QJsonObject thinkingConfig;
  if (options.reasoningEffort) {
    switch (*options.reasoningEffort) {
    case ReasoningEffort::None:
      thinkingConfig["thinkingBudget"] = 0;
      break;
    case ReasoningEffort::Minimal:
      thinkingConfig["thinkingLevel"] = "MINIMAL";
      break;
    case ReasoningEffort::Low:
      thinkingConfig["thinkingLevel"] = "LOW";
      break;
    case ReasoningEffort::Medium:
      thinkingConfig["thinkingLevel"] = "MEDIUM";
      break;
    case ReasoningEffort::High:
    case ReasoningEffort::XHigh:
      thinkingConfig["thinkingLevel"] = "HIGH";
      break;
    }
  } else if (options.reasoningBudgetTokens) {
    if (*options.reasoningBudgetTokens >
        static_cast<std::size_t>(std::numeric_limits<int>::max()))
      invalid("Invalid reasoning budget tokens");
    thinkingConfig["thinkingBudget"] =
        static_cast<int>(*options.reasoningBudgetTokens);
  }
  if (options.reasoningSummary || config.includeThoughts)
    thinkingConfig["includeThoughts"] = true;
  if (!thinkingConfig.isEmpty())
    generationConfig["thinkingConfig"] = thinkingConfig;

  if (!generationConfig.isEmpty())
    body["generationConfig"] = generationConfig;
}

QJsonObject buildRequest(const Config &config, const std::string &model,
                         const LLMRequest &request) {
  QJsonArray systemParts;
  QJsonArray contents;
  std::unordered_map<std::string, std::string> callNames;

  auto appendPart = [&](const QString &geminiRole, const QJsonObject &part) {
    if (!contents.isEmpty()) {
      auto last = contents.last().toObject();
      if (last.value("role").toString() == geminiRole) {
        auto parts = last.value("parts").toArray();
        parts.append(part);
        last["parts"] = parts;
        contents.replace(contents.size() - 1, last);
        return;
      }
    }
    contents.append(
        QJsonObject{{"role", geminiRole}, {"parts", QJsonArray{part}}});
  };

  for (const auto &message : request.input.messages) {
    if (message.role == Role::System || message.role == Role::Developer) {
      for (const auto &item : message.items) {
        const auto *string = std::get_if<std::string>(&item.data);
        if (!string)
          invalid("System and developer messages support text items only");
        systemParts.append(QJsonObject{{"text", utf8(*string)}});
      }
      continue;
    }

    const QString geminiRole = message.role == Role::Assistant
                                   ? QStringLiteral("model")
                                   : QStringLiteral("user");
    for (const auto &item : message.items) {
      if (const auto *string = std::get_if<std::string>(&item.data)) {
        if (message.role == Role::Tool)
          invalid("Tool messages require a tool result");
        appendPart(geminiRole, QJsonObject{{"text", utf8(*string)}});
      } else if (const auto *refusal =
                     std::get_if<RefusalContent>(&item.data)) {
        if (message.role != Role::Assistant)
          invalid("Refusal items require an assistant message");
        appendPart(geminiRole, QJsonObject{{"text", utf8(refusal->text)}});
      } else if (const auto *resource =
                     std::get_if<ResourceInput>(&item.data)) {
        if (!resource->resource || message.role != Role::User)
          invalid(
              "Resource inputs require a user message and a valid resource");
        appendPart(geminiRole, resourcePart(*resource, config));
      } else if (const auto *uploaded = std::get_if<UploadedFile>(&item.data)) {
        if (message.role != Role::User)
          invalid("Uploaded file inputs require a user message");
        appendPart(geminiRole, uploadedFilePart(*uploaded, config));
      } else if (const auto *remote = std::get_if<RemoteResource>(&item.data)) {
        if (message.role != Role::User)
          invalid("Remote resource inputs require a user message");
        appendPart(geminiRole, remoteResourcePart(*remote));
      } else if (const auto *reasoning =
                     std::get_if<ReasoningContent>(&item.data)) {
        if (message.role != Role::Assistant)
          invalid("Reasoning items require an assistant message");
        if (auto replay = replayReasoning(*reasoning, config, model))
          appendPart(geminiRole, *replay);
      } else if (const auto *call = std::get_if<ToolCall>(&item.data)) {
        if (message.role != Role::Assistant)
          invalid("Tool calls require an assistant message");
        if (!call->id.empty() && !call->name.empty())
          callNames[call->id] = call->name;
        appendPart(geminiRole, replayToolCall(*call, config, model));
      } else {
        const auto &result = std::get<ToolResult>(item.data);
        if (message.role != Role::Tool)
          invalid("Tool results require a tool message");
        appendPart(geminiRole, toolResultPart(result, config, callNames));
      }
    }
  }

  QJsonObject body{{"contents", contents}};
  if (!systemParts.isEmpty())
    body["systemInstruction"] = QJsonObject{{"parts", systemParts}};
  if (request.options.promptCacheKey) {
    if (request.options.promptCacheKey->empty())
      invalid("Prompt cache key cannot be empty");
    if (request.options.promptCacheKey->starts_with("cachedContents/"))
      body["cachedContent"] = utf8(*request.options.promptCacheKey);
  }
  addTools(body, request);
  addGenerationConfig(body, config, request.options);
  return body;
}

std::optional<std::size_t> count(const QJsonObject &object, const char *name) {
  auto value = object.value(QLatin1String(name));
  if (!value.isDouble() || value.toInteger(-1) < 0)
    return {};
  return static_cast<std::size_t>(value.toInteger());
}

FinishReason mapFinishReason(const std::string &candidateReason,
                             const std::string &promptBlockReason,
                             bool hasToolCalls) {
  if (!promptBlockReason.empty())
    return FinishReason::ContentFiltered;
  if (candidateReason == "MAX_TOKENS")
    return FinishReason::MaxOutputTokens;
  if (candidateReason == "SAFETY" || candidateReason == "RECITATION" ||
      candidateReason == "BLOCKLIST" ||
      candidateReason == "PROHIBITED_CONTENT" || candidateReason == "SPII" ||
      candidateReason == "IMAGE_SAFETY")
    return FinishReason::ContentFiltered;
  if (candidateReason == "STOP")
    return hasToolCalls ? FinishReason::ToolCall : FinishReason::Completed;
  return FinishReason::Unknown;
}

class OutputAccumulator {
public:
  OutputAccumulator(const Config &config, std::string model)
      : config(config), model(std::move(model)) {}

  template <typename OnText, typename OnReasoning, typename OnToolCall,
            typename OnUsage>
  void consume(const QJsonObject &response, OnText &&onText,
               OnReasoning &&onReasoning, OnToolCall &&onToolCall,
               OnUsage &&onUsage) {
    if (response.value("error").isObject())
      throw LLMException(apiError(response));
    receivedChunk = true;

    const auto blockReason =
        text(response.value("promptFeedback").toObject(), "blockReason");
    if (!blockReason.empty())
      promptBlockReason = blockReason;

    const auto candidates = response.value("candidates").toArray();
    if (!candidates.isEmpty()) {
      const auto candidate = candidates.first().toObject();
      const auto reason = text(candidate, "finishReason");
      if (!reason.empty())
        candidateFinishReason = reason;
      const auto parts =
          candidate.value("content").toObject().value("parts").toArray();
      for (const auto &partValue : parts) {
        const auto part = partValue.toObject();
        if (part.value("thought").toBool()) {
          consumeThought(part, onReasoning);
        } else if (part.value("functionCall").isObject()) {
          consumeFunctionCall(part, onToolCall);
        } else if (part.value("text").isString()) {
          consumeText(part, onText);
        }
      }
    }

    const auto usage = response.value("usageMetadata").toObject();
    if (!usage.isEmpty()) {
      output.usage =
          TokenUsage{count(usage, "promptTokenCount").value_or(0),
                     count(usage, "candidatesTokenCount").value_or(0),
                     count(usage, "thoughtsTokenCount"),
                     count(usage, "cachedContentTokenCount")};
      onUsage(*output.usage);
    }
  }

  bool hasData() const noexcept { return receivedChunk; }

  LLMOutput finalize() {
    finishThought();
    output.finishReason = mapFinishReason(
        candidateFinishReason, promptBlockReason, !output.toolCalls.empty());
    return std::move(output);
  }

private:
  template <typename OnReasoning>
  void consumeThought(const QJsonObject &part, OnReasoning &&onReasoning) {
    const auto delta = text(part, "text");
    const auto signature = text(part, "thoughtSignature");
    if (!delta.empty())
      onReasoning(ReasoningTextKind::Summary, delta);

    if (!thought)
      thought.emplace();
    if (!delta.empty()) {
      if (!thought->summary)
        thought->summary.emplace();
      *thought->summary += delta;
    }
    if (!signature.empty())
      finishThought(signature);
  }

  // Only materialize replay JSON and the second representation once per
  // segment.
  void finishThought(const std::string &signature = {}) {
    if (!thought)
      return;
    const auto replay = buildThoughtPart(thought->summary, signature);
    thought->context = ProviderContext{
        "gemini", config.baseUrl, model,
        QJsonDocument(replay).toJson(QJsonDocument::Compact).toStdString()};
    output.reasoning.push_back(*thought);
    output.items.emplace_back(std::move(*thought));
    thought.reset();
  }

  static QJsonObject buildThoughtPart(const std::optional<std::string> &summary,
                                      const std::string &signature) {
    QJsonObject part{{"thought", true}};
    if (summary)
      part["text"] = utf8(*summary);
    if (!signature.empty())
      part["thoughtSignature"] = utf8(signature);
    return part;
  }

  template <typename OnToolCall>
  void consumeFunctionCall(const QJsonObject &part, OnToolCall &&onToolCall) {
    finishThought();
    const auto fc = part.value("functionCall").toObject();
    auto id = text(fc, "id");
    if (id.empty())
      id = "call_" + std::to_string(nextCallIndex++);
    auto name = text(fc, "name");
    std::string arguments = "{}";
    if (fc.value("args").isObject())
      arguments = QJsonDocument(fc.value("args").toObject())
                      .toJson(QJsonDocument::Compact)
                      .toStdString();

    ToolCall call{std::move(id), std::move(name), std::move(arguments),
                  std::nullopt};
    if (!text(part, "thoughtSignature").empty()) {
      call.context = ProviderContext{
          "gemini", config.baseUrl, model,
          QJsonDocument(part).toJson(QJsonDocument::Compact).toStdString()};
    }
    output.toolCalls.push_back(call);
    output.items.emplace_back(call);
    onToolCall(call);
  }

  template <typename OnText>
  void consumeText(const QJsonObject &part, OnText &&onText) {
    finishThought();
    const auto delta = text(part, "text");
    if (delta.empty())
      return;
    output.text += delta;
    if (!output.items.empty() &&
        std::holds_alternative<std::string>(output.items.back()))
      std::get<std::string>(output.items.back()) += delta;
    else
      output.items.emplace_back(delta);
    onText(delta);
  }

  const Config &config;
  std::string model;
  LLMOutput output;
  std::string candidateFinishReason;
  std::string promptBlockReason;
  std::optional<ReasoningContent> thought;
  std::size_t nextCallIndex = 0;
  bool receivedChunk = false;
};

LLMOutput parseOutput(const QJsonObject &response, const Config &config,
                      const std::string &model) {
  OutputAccumulator accumulator(config, model);
  accumulator.consume(
      response, [](const std::string &) {},
      [](ReasoningTextKind, const std::string &) {}, [](const ToolCall &) {},
      [](const TokenUsage &) {});
  return accumulator.finalize();
}

template <typename T, typename Parse>
QFuture<T> jsonFuture(QNetworkReply *reply, Parse parse) {
  auto promise = std::make_shared<QPromise<T>>();
  promise->start();
  auto future = promise->future();
  QObject::connect(
      reply, &QNetworkReply::finished, reply,
      [reply, promise, parse = std::move(parse)] {
        reply->deleteLater();
        if (!promise->isCanceled()) {
          try {
            const auto body = reply->readAll();
            auto status =
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)
                    .toInt();
            if (reply->error() != QNetworkReply::NoError || status < 200 ||
                status >= 300)
              throw LLMException(replyError(*reply, body));
            auto object = parseObject(body);
            if (object.value("error").isObject())
              throw LLMException(apiError(object));
            promise->addResult(parse(object));
          } catch (...) {
            promise->setException(
                std::make_exception_ptr(LLMException(currentError())));
          }
        }
        promise->finish();
      });
  auto watcher = new QFutureWatcher<T>(reply);
  QObject::connect(watcher, &QFutureWatcher<T>::canceled, reply,
                   &QNetworkReply::abort);
  watcher->setFuture(future);
  return future;
}

template <typename T> QFuture<T> failedFuture(LLMError error) {
  QPromise<T> promise;
  promise.start();
  promise.setException(std::make_exception_ptr(LLMException(std::move(error))));
  promise.finish();
  return promise.future();
}

class GeminiStream final : public LLMStream {
public:
  GeminiStream(Config config, std::string model, LLMRequest request,
               QObject *parent, GlobalContext &ctx)
      : LLMStream(parent), ctx(ctx), config(std::move(config)),
        model(std::move(model)), request(std::move(request)),
        accumulator(this->config, this->model) {}

  ~GeminiStream() override {
    if (reply) {
      reply->disconnect(this);
      if (reply->isRunning())
        reply->abort();
      reply->deleteLater();
    }
  }

  void start() override {
    if (started || terminal)
      return;
    started = true;
    try {
      reply =
          postGenerate(ctx, config, model, buildRequest(config, model, request),
                       true, request.options.timeout);
      connect(reply, &QNetworkReply::readyRead, this, [this] { readEvents(); });
      connect(reply, &QNetworkReply::finished, this,
              [this] { replyFinished(); });
    } catch (...) {
      fail(currentError());
    }
  }

  void cancel() override {
    if (terminal)
      return;
    terminal = true;
    if (reply)
      reply->abort();
    emit canceled();
  }

  void appendInput(LLMInputItem /*item*/) override {
    fail({LLMErrorCode::UnsupportedCapability,
          "Gemini REST API does not support appendInput"});
  }

  void finishInput() override {
    fail({LLMErrorCode::UnsupportedCapability,
          "Gemini REST API does not support finishInput"});
  }

private:
  void fail(const LLMError &error) {
    if (terminal)
      return;
    terminal = true;
    if (reply && reply->isRunning())
      reply->abort();
    emit failed(error);
  }

  void readEvents() {
    if (terminal || !reply)
      return;
    const auto status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status < 200 || status >= 300)
      return; // Retain the HTTP error body until finished.
    buffer += reply->readAll();
    while (!terminal) {
      auto newline = buffer.indexOf('\n');
      if (newline < 0)
        break;
      auto line = buffer.left(newline);
      buffer.remove(0, newline + 1);
      consumeLine(std::move(line));
    }
  }

  void flushPendingEvent() {
    auto data = std::exchange(eventData, {});
    if (data.isEmpty() || data == "[DONE]")
      return;
    try {
      dispatch(parseObject(data));
    } catch (...) {
      fail(currentError());
    }
  }

  void consumeLine(QByteArray line) {
    if (line.endsWith('\r'))
      line.chop(1);
    if (line.isEmpty()) {
      flushPendingEvent();
      return;
    }
    if (!line.startsWith("data:"))
      return;
    line.remove(0, 5);
    if (line.startsWith(' '))
      line.remove(0, 1);
    if (!eventData.isEmpty())
      eventData += '\n';
    eventData += line;
  }

  void dispatch(const QJsonObject &chunk) {
    accumulator.consume(
        chunk, [this](const std::string &delta) { emit textDelta(delta); },
        [this](ReasoningTextKind kind, const std::string &delta) {
          emit reasoningDelta(kind, delta);
        },
        [this](const ToolCall &call) {
          emit toolCallStarted(call);
          if (!call.arguments.empty())
            emit toolCallDelta(call.id, call.arguments);
          emit toolCallFinished(call);
        },
        [this](const TokenUsage &usage) { emit usageUpdated(usage); });
  }

  void replyFinished() {
    if (!reply)
      return;
    if (!terminal) {
      auto status =
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      if (reply->error() != QNetworkReply::NoError || status < 200 ||
          status >= 300) {
        fail(replyError(*reply, reply->readAll()));
      } else {
        readEvents();
        if (!terminal && !buffer.isEmpty()) {
          consumeLine(std::exchange(buffer, {}));
        }
        if (!terminal && !eventData.isEmpty())
          flushPendingEvent();
        if (!terminal) {
          if (!accumulator.hasData()) {
            fail({LLMErrorCode::Network,
                  "Response stream ended without any events"});
          } else {
            terminal = true;
            emit finished(accumulator.finalize());
          }
        }
      }
    }
    reply->deleteLater();
  }

  GlobalContext &ctx;
  Config config;
  std::string model;
  LLMRequest request;
  bool started = false;
  bool terminal = false;
  QPointer<QNetworkReply> reply;
  QByteArray buffer;
  QByteArray eventData;
  OutputAccumulator accumulator;
};

QFuture<LLMOutput> generate(const Provider &provider, const ModelSpec &model,
                            const LLMRequest &request, GlobalContext &ctx) {
  try {
    Config config(provider);
    return jsonFuture<LLMOutput>(
        postGenerate(ctx, config, model.id,
                     buildRequest(config, model.id, request), false,
                     request.options.timeout),
        [config = config, id = model.id](const QJsonObject &response) {
          return parseOutput(response, config, id);
        });
  } catch (...) {
    return failedFuture<LLMOutput>(currentError());
  }
}

LLMStream *generateStream(const Provider &provider, const ModelSpec &model,
                          const LLMRequest &request, QObject *parent,
                          GlobalContext &ctx) {
  return new GeminiStream(Config(provider), model.id, request, parent, ctx);
}

QFuture<std::vector<ModelSpec>> getModels(const Provider &provider,
                                          GlobalContext &ctx) {
  try {
    Config config(provider);
    return jsonFuture<std::vector<ModelSpec>>(
        ctx.network.get(ctx.authentication.authorizeApiKey(
            config.authId, requestFor(config, "models"))),
        [&provider](const QJsonObject &response) {
          if (!response.value("models").isArray())
            throw LLMException(
                {LLMErrorCode::Unknown, "Invalid models response"});
          std::vector<ModelSpec> models;
          for (const auto &value : response.value("models").toArray()) {
            const auto entry = value.toObject();
            const auto methods =
                entry.value("supportedGenerationMethods").toArray();
            if (!methods.isEmpty() && !methods.contains("generateContent"))
              continue;
            auto id = stripModelPrefix(text(entry, "name"));
            if (id.empty())
              continue;
            auto displayName = entry.value("displayName").toString();
            ModelSpec model{id, displayName.isEmpty() ? utf8(id) : displayName,
                            provider};
            model.providerId = provider.id;
            model.capabilities.streaming = true;
            model.capabilities.tools = true;
            model.capabilities.structured_output = true;
            model.capabilities.vision = true;
            model.capabilities.audio = true;
            model.capabilities.prompt_caching = true;
            if (entry.value("thinking").toBool()) {
              model.capabilities.reasoning = true;
              model.capabilities.reasoning_summary = true;
              model.capabilities.reasoning_budget = true;
            }
            if (auto inputLimit = count(entry, "inputTokenLimit"))
              model.context_window = *inputLimit;
            if (auto outputLimit = count(entry, "outputTokenLimit"))
              model.max_output_tokens = *outputLimit;

            const auto metadata =
                std::ranges::find(provider.models, id, &ModelMetadata::id);
            if (metadata != provider.models.end()) {
              if (!metadata->name.isEmpty())
                model.name = metadata->name;
              model.capabilities = metadata->capabilities;
              model.context_window = metadata->contextWindow;
              model.max_output_tokens = metadata->maxOutputTokens;
            }
            models.push_back(std::move(model));
          }
          return models;
        });
  } catch (...) {
    return failedFuture<std::vector<ModelSpec>>(currentError());
  }
}

QFuture<ResourceInput> upload(const Provider &provider,
                              const types::resource &resource,
                              GlobalContext &ctx) {
  try {
    Config config(provider);
    auto request = ctx.authentication.authorizeApiKey(config.authId,
                                                      uploadRequestFor(config));
    auto device = resource.open();
    const auto mimeType = resource.mimeType();
    const auto filename = resource.name();

    auto multipart =
        std::make_unique<QHttpMultiPart>(QHttpMultiPart::RelatedType);
    QHttpPart metadataPart;
    metadataPart.setHeader(QNetworkRequest::ContentTypeHeader,
                           "application/json; charset=UTF-8");
    metadataPart.setBody(
        QJsonDocument(QJsonObject{{"file", QJsonObject{{"display_name",
                                                        utf8(filename)}}}})
            .toJson(QJsonDocument::Compact));
    multipart->append(metadataPart);

    QHttpPart mediaPart;
    mediaPart.setHeader(QNetworkRequest::ContentTypeHeader, utf8(mimeType));
    mediaPart.setBodyDevice(device.get());
    device.release()->setParent(multipart.get());
    multipart->append(mediaPart);

    auto *reply = ctx.network.post(request, multipart.get());
    multipart.release()->setParent(reply);
    return jsonFuture<ResourceInput>(
        reply, [baseUrl = config.baseUrl, mimeType, filename,
                local = std::make_shared<const types::resource>(resource)](
                   const QJsonObject &object) {
          const auto fileObj = object.value("file").isObject()
                                   ? object.value("file").toObject()
                                   : object;
          auto uri = text(fileObj, "uri");
          if (uri.empty())
            uri = text(fileObj, "name");
          if (uri.empty())
            throw LLMException(
                {LLMErrorCode::Unknown, "File upload returned no URI"});
          auto effectiveMime = text(fileObj, "mimeType");
          if (effectiveMime.empty())
            effectiveMime = mimeType;
          return ResourceInput{local,
                               {},
                               UploadedFile{"gemini", baseUrl, std::move(uri),
                                            std::move(effectiveMime), filename,
                                            std::nullopt}};
        });
  } catch (...) {
    return failedFuture<ResourceInput>(currentError());
  }
}
} // namespace

Provider makeGeminiProvider(GlobalContext &ctx, GeminiConfig config) {
  auto auth =
      ctx.authentication.bind(config.baseUrl, std::move(config.authentication),
                              AuthenticationManager::Scheme::GoogleKey);
  return {.id = std::move(config.providerId),
          .name = std::move(config.name),
          .protocol = "gemini",
          .data = {std::move(config.baseUrl), std::move(auth),
                   std::to_string(config.timeout.count()),
                   config.includeThoughts ? "1" : "0"},
          .models = std::move(config.models),
          .generate = generate,
          .generate_stream = generateStream,
          .get_models = getModels,
          .upload = upload};
}
} // namespace lyra::desktop

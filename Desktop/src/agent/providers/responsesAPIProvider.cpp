#include "responsesAPIProvider.hpp"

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
#include <algorithm>
#include <limits>
#include <unordered_map>

namespace lyra::desktop {
namespace {
enum Field : std::size_t {
  BaseUrl,
  AuthId,
  Timeout,
  RequestEncryptedReasoning,
  Plan
};

struct Config {
  explicit Config(const Provider &provider)
      : baseUrl(provider.data.at(BaseUrl)), authId(provider.data.at(AuthId)),
        timeout(std::stoll(provider.data.at(Timeout))),
        requestEncryptedReasoning(provider.data.at(RequestEncryptedReasoning) ==
                                  "1"),
        plan(provider.data.at(Plan) == "1") {}

  std::string baseUrl;
  std::string authId;
  std::chrono::milliseconds timeout;
  bool requestEncryptedReasoning;
  bool plan;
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

LLMError apiError(const QJsonObject &object, std::optional<int> status = {}) {
  auto error = object.value("error").toObject();
  if (error.isEmpty())
    error = object;
  LLMError result;
  result.httpStatus = status;
  result.message = text(error, "message");
  if (result.message.empty())
    result.message = "Responses API request failed";
  auto code = text(error, "code");
  if (!code.empty())
    result.providerCode = code;
  if (code == "context_length_exceeded")
    result.code = LLMErrorCode::ContextLengthExceeded;
  else if (status == 401 || code == "invalid_api_key")
    result.code = LLMErrorCode::Authentication;
  else if (code == "subscription_sharing_unsupported_capability")
    result.code = LLMErrorCode::UnsupportedCapability;
  else if (code == "subscription_sharing_usage_limit_exceeded")
    result.code = LLMErrorCode::RateLimit;
  else if (code == "subscription_sharing_usage_unavailable" ||
           code == "subscription_sharing_user_unavailable")
    result.code = LLMErrorCode::ServerError;
  else if (code == "subscription_sharing_invalid_user")
    result.code = LLMErrorCode::Authentication;
  else if (status == 403 || code == "subscription_sharing_user_not_eligible" ||
           code == "chatpass_v2_scope_not_authorized" ||
           code == "chatpass_v2_invalid_authorization_context")
    result.code = LLMErrorCode::PermissionDenied;
  else if (status == 429 || code == "rate_limit_exceeded")
    result.code = LLMErrorCode::RateLimit;
  else if (status == 408 || status == 504 || code == "timeout")
    result.code = LLMErrorCode::Timeout;
  else if (status && *status >= 500)
    result.code = LLMErrorCode::ServerError;
  else if (status && *status >= 400)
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
    if (result.message == "Responses API request failed")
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

QNetworkRequest
requestFor(const Config &config, const QString &endpoint,
           std::optional<std::chrono::milliseconds> timeout = std::nullopt) {
  QUrl url(utf8(config.baseUrl));
  if (!url.isValid() || url.host().isEmpty() ||
      (url.scheme() != "https" && url.scheme() != "http") || url.hasQuery() ||
      url.hasFragment() || !url.userInfo().isEmpty())
    invalid("Invalid Responses API base URL");
  auto effectiveTimeout = config.timeout;
  if (timeout) {
    if (timeout->count() <= 0)
      invalid("Invalid request timeout");
    effectiveTimeout = *timeout;
  }
  auto path = url.path();
  while (path.endsWith('/'))
    path.chop(1);
  url.setPath(path + '/' + endpoint);
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setRawHeader("Accept", "application/json");
  request.setTransferTimeout(static_cast<int>(std::clamp<long long>(
      effectiveTimeout.count(), 1, std::numeric_limits<int>::max())));
  return request;
}

QNetworkReply *post(QNetworkAccessManager &network, QNetworkRequest request,
                    const QJsonObject &body, bool stream) {
  request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  if (stream)
    request.setRawHeader("Accept", "text/event-stream");
  return network.post(request,
                      QJsonDocument(body).toJson(QJsonDocument::Compact));
}

QString roleName(Role role) {
  switch (role) {
  case Role::System:
    return "system";
  case Role::Developer:
    return "developer";
  case Role::User:
    return "user";
  case Role::Assistant:
    return "assistant";
  case Role::Tool:
    break;
  }
  invalid("Tool messages require a tool result");
}

QString effortName(ReasoningEffort effort) {
  switch (effort) {
  case ReasoningEffort::None:
    return "none";
  case ReasoningEffort::Minimal:
    return "minimal";
  case ReasoningEffort::Low:
    return "low";
  case ReasoningEffort::Medium:
    return "medium";
  case ReasoningEffort::High:
    return "high";
  case ReasoningEffort::XHigh:
    return "xhigh";
  }
  invalid("Invalid reasoning effort");
}

QString detailName(ImageDetail detail) {
  switch (detail) {
  case ImageDetail::Auto:
    return "auto";
  case ImageDetail::Low:
    return "low";
  case ImageDetail::High:
    return "high";
  }
  invalid("Invalid image detail");
}

bool matchesProvider(const UploadedFile &uploaded, const Config &config) {
  return uploaded.protocol == "responses" &&
         uploaded.provider == config.baseUrl && !uploaded.fileId.empty();
}

QJsonObject
uploadedFileInput(const UploadedFile &uploaded, const Config &config,
                  std::optional<ImageDetail> detailOverride = std::nullopt) {
  if (!matchesProvider(uploaded, config))
    invalid("Uploaded file does not match this Responses API provider");
  const auto mime = utf8(uploaded.mimeType);
  const auto detail =
      detailOverride.value_or(uploaded.detail.value_or(ImageDetail::Auto));
  if (mime.startsWith("image/"))
    return {{"type", "input_image"},
            {"file_id", utf8(uploaded.fileId)},
            {"detail", detailName(detail)}};
  if (mime.startsWith("audio/") || mime.startsWith("video/"))
    throw LLMException({LLMErrorCode::UnsupportedCapability,
                        "Audio and video input are not implemented"});
  return {{"type", "input_file"}, {"file_id", utf8(uploaded.fileId)}};
}

QJsonObject remoteResourceInput(const RemoteResource &remote) {
  QUrl url(utf8(remote.url));
  if (!url.isValid() || url.host().isEmpty() ||
      (url.scheme() != "https" && url.scheme() != "http"))
    invalid("Invalid remote resource URL");
  const auto mime = utf8(remote.mimeType);
  if (mime.startsWith("image/"))
    return {{"type", "input_image"},
            {"image_url", utf8(remote.url)},
            {"detail", detailName(remote.detail.value_or(ImageDetail::Auto))}};
  if (mime.startsWith("audio/") || mime.startsWith("video/"))
    throw LLMException({LLMErrorCode::UnsupportedCapability,
                        "Audio and video input are not implemented"});
  return {{"type", "input_file"}, {"file_url", utf8(remote.url)}};
}

QJsonObject resourceInput(const ResourceInput &input, const Config &config) {
  if (!input.resource)
    invalid("Resource inputs require a valid resource");
  if (!config.plan && input.uploaded &&
      matchesProvider(*input.uploaded, config))
    return uploadedFileInput(*input.uploaded, config, input.detail);
  const auto &resource = *input.resource;
  const auto mime = utf8(resource.mimeType());
  auto device = resource.open();
  // Inline requests are bounded; the Files API can stream larger resources.
  constexpr qint64 limit = qint64{50} * 1024 * 1024;
  QByteArray bytes;
  while (!device->atEnd()) {
    const auto chunk = device->read(qint64{64} * 1024);
    if (chunk.isEmpty())
      throw LLMException(
          {LLMErrorCode::InvalidRequest, "Could not read resource"});
    bytes += chunk;
    if (bytes.size() > limit)
      invalid("Inline resource exceeds 50 MiB");
  }
  auto data = QStringLiteral("data:") + mime + ";base64," +
              QString::fromLatin1(bytes.toBase64());
  if (mime.startsWith("image/"))
    return {{"type", "input_image"},
            {"image_url", data},
            {"detail", detailName(input.detail.value_or(ImageDetail::Auto))}};
  if (mime.startsWith("audio/") || mime.startsWith("video/"))
    throw LLMException({LLMErrorCode::UnsupportedCapability,
                        "Audio and video input are not implemented"});
  return {{"type", "input_file"},
          {"filename", utf8(resource.name())},
          {"file_data", data}};
}

QJsonObject messageText(Role role, const std::string &value) {
  if (role == Role::Assistant)
    return {{"type", "output_text"},
            {"text", utf8(value)},
            {"annotations", QJsonArray{}}};
  return {{"type", "input_text"}, {"text", utf8(value)}};
}

// Summary text alone is for display; only replay an intact, matching item.
std::optional<QJsonObject> replayReasoning(const ReasoningContent &reasoning,
                                           const Config &config,
                                           const std::string &model) {
  if (!reasoning.context)
    return std::nullopt;
  const auto &context = *reasoning.context;
  if (context.protocol != "responses" || context.provider != config.baseUrl ||
      context.model != model)
    return std::nullopt;
  auto item = parseObject(QByteArray::fromStdString(context.payload),
                          LLMErrorCode::InvalidRequest);
  if (text(item, "type") != "reasoning")
    invalid("Invalid Responses reasoning context");
  return item;
}

QJsonObject replayToolCall(const ToolCall &call, const Config &config,
                           const std::string &model) {
  if (call.context) {
    const auto &context = *call.context;
    if (context.protocol == "responses" && context.provider == config.baseUrl &&
        context.model == model) {
      auto item = parseObject(QByteArray::fromStdString(context.payload),
                              LLMErrorCode::InvalidRequest);
      if (text(item, "type") != "function_call")
        invalid("Invalid Responses tool call context");
      return item;
    }
  }
  return {{"type", "function_call"},
          {"call_id", utf8(call.id)},
          {"name", utf8(call.name)},
          {"arguments", utf8(call.arguments)}};
}

QJsonValue toolResultOutput(const ToolResult &result, const Config &config) {
  const bool multimodal =
      std::ranges::any_of(result.content, [](const ToolResultItem &item) {
        return !std::holds_alternative<std::string>(item.data);
      });
  if (!multimodal) {
    QString output;
    for (const auto &item : result.content)
      output += utf8(std::get<std::string>(item.data));
    if (result.isError)
      output.prepend("Tool execution failed: ");
    return output;
  }

  QJsonArray parts;
  bool errorPrefixed = !result.isError;
  for (const auto &item : result.content) {
    if (const auto *string = std::get_if<std::string>(&item.data)) {
      auto value = utf8(*string);
      if (!errorPrefixed) {
        value.prepend("Tool execution failed: ");
        errorPrefixed = true;
      }
      parts.append(QJsonObject{{"type", "input_text"}, {"text", value}});
    } else if (const auto *resource = std::get_if<ResourceInput>(&item.data)) {
      parts.append(resourceInput(*resource, config));
    } else if (const auto *uploaded = std::get_if<UploadedFile>(&item.data)) {
      parts.append(uploadedFileInput(*uploaded, config));
    } else {
      const auto &remote = std::get<RemoteResource>(item.data);
      parts.append(remoteResourceInput(remote));
    }
  }
  if (!errorPrefixed)
    parts.prepend(
        QJsonObject{{"type", "input_text"}, {"text", "Tool execution failed"}});
  return parts;
}

void appendMessage(QJsonArray &input, const LLMMessage &message,
                   const Config &config, const std::string &model) {
  QJsonArray content;
  auto flush = [&] {
    if (!content.isEmpty()) {
      input.append(QJsonObject{{"type", "message"},
                               {"role", roleName(message.role)},
                               {"content", content}});
      content = {};
    }
  };
  for (const auto &item : message.items) {
    if (const auto *string = std::get_if<std::string>(&item.data)) {
      content.append(messageText(message.role, *string));
    } else if (const auto *refusal = std::get_if<RefusalContent>(&item.data)) {
      if (message.role != Role::Assistant)
        invalid("Refusal items require an assistant message");
      content.append(
          QJsonObject{{"type", "refusal"}, {"refusal", utf8(refusal->text)}});
    } else if (const auto *resource = std::get_if<ResourceInput>(&item.data)) {
      if (!resource->resource || message.role != Role::User)
        invalid("Resource inputs require a user message and a valid resource");
      content.append(resourceInput(*resource, config));
    } else if (const auto *uploaded = std::get_if<UploadedFile>(&item.data)) {
      if (message.role != Role::User)
        invalid("Uploaded file inputs require a user message");
      content.append(uploadedFileInput(*uploaded, config));
    } else if (const auto *remote = std::get_if<RemoteResource>(&item.data)) {
      if (message.role != Role::User)
        invalid("Remote resource inputs require a user message");
      content.append(remoteResourceInput(*remote));
    } else if (const auto *reasoning =
                   std::get_if<ReasoningContent>(&item.data)) {
      if (message.role != Role::Assistant)
        invalid("Reasoning items require an assistant message");
      if (auto replay = replayReasoning(*reasoning, config, model)) {
        flush();
        input.append(*replay);
      }
    } else if (const auto *call = std::get_if<ToolCall>(&item.data)) {
      flush();
      if (message.role != Role::Assistant)
        invalid("Tool calls require an assistant message");
      input.append(replayToolCall(*call, config, model));
    } else {
      const auto &result = std::get<ToolResult>(item.data);
      flush();
      if (message.role != Role::Tool)
        invalid("Tool results require a tool message");
      input.append(QJsonObject{{"type", "function_call_output"},
                               {"call_id", utf8(result.callId)},
                               {"output", toolResultOutput(result, config)}});
    }
  }
  flush();
}

void addTools(QJsonObject &body, const LLMRequest &request) {
  const auto &options = request.options;
  QJsonArray tools;
  for (const auto &tool : request.tools) {
    tools.append(QJsonObject{
        {"type", "function"},
        {"name", utf8(tool.name)},
        {"description", utf8(tool.description)},
        {"parameters",
         parseObject(QByteArray::fromStdString(tool.parametersSchema),
                     LLMErrorCode::InvalidRequest)},
        {"strict", tool.strict}});
  }
  if (!tools.isEmpty())
    body["tools"] = tools;
  if (options.parallelToolCalls)
    body["parallel_tool_calls"] = *options.parallelToolCalls;
  if (options.requiredTool) {
    if (options.toolChoice && *options.toolChoice == ToolChoice::None)
      invalid("A required tool cannot be combined with tool choice none");
    if (std::ranges::none_of(request.tools, [&](const ToolDefinition &tool) {
          return tool.name == *options.requiredTool;
        }))
      invalid("Required tool is missing");
    body["tool_choice"] = QJsonObject{{"type", "function"},
                                      {"name", utf8(*options.requiredTool)}};
  } else if (options.toolChoice) {
    switch (*options.toolChoice) {
    case ToolChoice::None:
      body["tool_choice"] = "none";
      break;
    case ToolChoice::Auto:
      body["tool_choice"] = "auto";
      break;
    case ToolChoice::Required:
      if (tools.isEmpty())
        invalid("Tool choice requires at least one tool");
      body["tool_choice"] = "required";
      break;
    }
  }
}

void addResponseFormat(QJsonObject &body, const GenerationOptions &options) {
  if (options.responseFormat) {
    QJsonObject format;
    switch (options.responseFormat->type) {
    case ResponseFormat::Type::Text:
      format["type"] = "text";
      break;
    case ResponseFormat::Type::JsonObject:
      format["type"] = "json_object";
      break;
    case ResponseFormat::Type::JsonSchema:
      if (!options.responseFormat->schema)
        invalid("JSON schema format requires a schema");
      if (options.responseFormat->name && options.responseFormat->name->empty())
        invalid("JSON schema format name cannot be empty");
      format = {{"type", "json_schema"},
                {"name", options.responseFormat->name
                             ? utf8(*options.responseFormat->name)
                             : QStringLiteral("response")},
                {"schema", parseObject(QByteArray::fromStdString(
                                           *options.responseFormat->schema),
                                       LLMErrorCode::InvalidRequest)},
                {"strict", options.responseFormat->strict.value_or(true)}};
      if (options.responseFormat->description)
        format["description"] = utf8(*options.responseFormat->description);
      break;
    }
    body["text"] = QJsonObject{{"format", format}};
  }
}

QJsonObject buildRequest(const Config &config, const std::string &model,
                         const LLMRequest &request, bool stream) {
  const auto &options = request.options;
  if (options.reasoningBudgetTokens)
    throw LLMException({LLMErrorCode::UnsupportedCapability,
                        "Responses API uses reasoningEffort instead of "
                        "reasoningBudgetTokens"});
  if (!options.stopSequences.empty())
    throw LLMException({LLMErrorCode::UnsupportedCapability,
                        "Responses API does not support stopSequences"});
  QJsonArray input;
  if (config.plan && options.maxOutputTokens)
    throw LLMException(
        {LLMErrorCode::UnsupportedCapability,
         "ChatGPT plan usage does not support max_output_tokens"});
  for (const auto &message : request.input.messages) {
    if (config.plan && message.role == Role::System) {
      auto developer = message;
      developer.role = Role::Developer;
      appendMessage(input, developer, config, model);
    } else {
      appendMessage(input, message, config, model);
    }
  }
  QJsonObject body{{"model", utf8(model)},
                   {"input", input},
                   {"stream", stream},
                   {"store", false}};
  QJsonObject reasoning;
  if (options.reasoningEffort)
    reasoning["effort"] = effortName(*options.reasoningEffort);
  if (options.reasoningSummary) {
    switch (*options.reasoningSummary) {
    case ReasoningSummary::Auto:
      reasoning["summary"] = "auto";
      break;
    case ReasoningSummary::Concise:
      reasoning["summary"] = "concise";
      break;
    case ReasoningSummary::Detailed:
      reasoning["summary"] = "detailed";
      break;
    }
  }
  if (!reasoning.isEmpty()) {
    body["reasoning"] = reasoning;
    if (config.requestEncryptedReasoning)
      body["include"] = QJsonArray{"reasoning.encrypted_content"};
  }
  if (options.maxOutputTokens) {
    if (*options.maxOutputTokens == 0 ||
        *options.maxOutputTokens >
            static_cast<std::size_t>(std::numeric_limits<int>::max()))
      invalid("Invalid max output tokens");
    body["max_output_tokens"] = static_cast<int>(*options.maxOutputTokens);
  }
  if (options.promptCacheKey) {
    if (options.promptCacheKey->empty())
      invalid("Prompt cache key cannot be empty");
    body["prompt_cache_key"] = utf8(*options.promptCacheKey);
  }
  addTools(body, request);
  addResponseFormat(body, options);
  return body;
}

ToolCall parseCall(const QJsonObject &item, const Config &config,
                   const std::string &model) {
  ToolCall call{text(item, "call_id"), text(item, "name"),
                text(item, "arguments"), std::nullopt};
  if (!text(item, "id").empty()) {
    call.context = ProviderContext{
        "responses", config.baseUrl, model,
        QJsonDocument(item).toJson(QJsonDocument::Compact).toStdString()};
  }
  return call;
}

std::optional<std::size_t> count(const QJsonObject &object, const char *name) {
  auto value = object.value(QLatin1String(name));
  if (!value.isDouble() || value.toInteger(-1) < 0)
    return {};
  return static_cast<std::size_t>(value.toInteger());
}

FinishReason finishReason(const QJsonObject &response, bool refusal,
                          bool hasToolCalls) {
  if (text(response, "status") == "incomplete") {
    const auto reason =
        text(response.value("incomplete_details").toObject(), "reason");
    if (reason == "max_output_tokens")
      return FinishReason::MaxOutputTokens;
    if (reason == "content_filter")
      return FinishReason::ContentFiltered;
    return FinishReason::Unknown;
  }
  if (refusal)
    return FinishReason::ContentFiltered;
  if (hasToolCalls)
    return FinishReason::ToolCall;
  return FinishReason::Completed;
}

std::optional<std::string> reasoningText(const QJsonArray &parts,
                                         const char *kind) {
  std::optional<std::string> result;
  for (const auto &value : parts) {
    const auto part = value.toObject();
    if (text(part, "type") == kind && part.value("text").isString()) {
      if (!result)
        result.emplace();
      *result += text(part, "text");
    }
  }
  return result;
}

ReasoningContent parseReasoning(const QJsonObject &item, const Config &config,
                                const std::string &model) {
  ReasoningContent content{
      reasoningText(item.value("summary").toArray(), "summary_text"),
      reasoningText(item.value("content").toArray(), "reasoning_text"),
      std::nullopt};
  // The API can return encrypted state without any human-readable content.
  if (!text(item, "id").empty() &&
      (!text(item, "encrypted_content").empty() || content.text)) {
    content.context = ReasoningContext{
        "responses", config.baseUrl, model,
        QJsonDocument(item).toJson(QJsonDocument::Compact).toStdString()};
  }
  return content;
}

LLMOutput parseOutput(const QJsonObject &response, const Config &config,
                      const std::string &model) {
  const auto status = text(response, "status");
  if (status == "failed" || response.value("error").isObject())
    throw LLMException(apiError(response));
  if (status != "completed" && status != "incomplete")
    throw LLMException(
        {LLMErrorCode::Unknown, "Unexpected response status: " + status});
  LLMOutput output;
  bool refusal = false;
  for (const auto &value : response.value("output").toArray()) {
    auto item = value.toObject();
    auto type = text(item, "type");
    if (type == "message") {
      for (const auto &partValue : item.value("content").toArray()) {
        const auto part = partValue.toObject();
        if (text(part, "type") == "output_text") {
          auto value = text(part, "text");
          output.text += value;
          output.items.emplace_back(std::move(value));
        } else if (text(part, "type") == "refusal") {
          refusal = true;
          auto value = text(part, "refusal");
          output.text += value;
          output.items.emplace_back(RefusalContent{std::move(value)});
        }
      }
    } else if (type == "function_call") {
      auto call = parseCall(item, config, model);
      output.toolCalls.push_back(call);
      output.items.emplace_back(std::move(call));
    } else if (type == "reasoning") {
      auto reasoning = parseReasoning(item, config, model);
      output.reasoning.push_back(reasoning);
      output.items.emplace_back(std::move(reasoning));
    }
  }
  auto usage = response.value("usage").toObject();
  if (!usage.isEmpty())
    output.usage = TokenUsage{
        count(usage, "input_tokens").value_or(0),
        count(usage, "output_tokens").value_or(0),
        count(usage.value("output_tokens_details").toObject(),
              "reasoning_tokens"),
        count(usage.value("input_tokens_details").toObject(), "cached_tokens")};
  output.finishReason =
      finishReason(response, refusal, !output.toolCalls.empty());
  return output;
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

class ResponsesStream final : public LLMStream {
public:
  ResponsesStream(Config config, std::string model, LLMRequest request,
                  QObject *parent, GlobalContext &ctx)
      : LLMStream(parent), ctx(ctx), config(std::move(config)),
        model(std::move(model)), request(std::move(request)) {}

  ~ResponsesStream() override {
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
      auto authorization = ctx.authentication.authorize(
          config.authId,
          requestFor(config, "responses", request.options.timeout));
      if (authorization.isFinished()) {
        startRequest(authorization);
        return;
      }
      auto *watcher = new QFutureWatcher<QNetworkRequest>(this);
      connect(watcher, &QFutureWatcher<QNetworkRequest>::finished, this,
              [this, watcher] {
                watcher->deleteLater();
                if (terminal)
                  return;
                try {
                  startRequest(watcher->future());
                } catch (...) {
                  fail(currentError());
                }
              });
      watcher->setFuture(authorization);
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
          "Responses API does not support appendInput"});
  }

  void finishInput() override {
    fail({LLMErrorCode::UnsupportedCapability,
          "Responses API does not support finishInput"});
  }

private:
  void startRequest(QFuture<QNetworkRequest> authorization) {
    authorization.waitForFinished();
    if (authorization.isCanceled() || !authorization.resultCount())
      throw LLMException(
          {LLMErrorCode::Authentication, "Credential request canceled"});
    reply = post(ctx.network, authorization.result(),
                 buildRequest(config, model, request, true), true);
    connect(reply, &QNetworkReply::readyRead, this, [this] { readEvents(); });
    connect(reply, &QNetworkReply::finished, this, [this] { replyFinished(); });
  }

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

  void consumeLine(QByteArray line) {
    if (line.endsWith('\r'))
      line.chop(1);
    if (line.isEmpty()) {
      auto data = std::exchange(eventData, {});
      if (data.isEmpty() || data == "[DONE]")
        return;
      try {
        dispatch(parseObject(data));
      } catch (...) {
        fail(currentError());
      }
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

  void dispatch(const QJsonObject &event) {
    const auto type = text(event, "type");
    if (type == "response.output_text.delta" ||
        type == "response.refusal.delta") {
      emit textDelta(text(event, "delta"));
    } else if (type == "response.reasoning_summary_text.delta") {
      emit reasoningDelta(ReasoningTextKind::Summary, text(event, "delta"));
    } else if (type == "response.reasoning_text.delta") {
      emit reasoningDelta(ReasoningTextKind::Text, text(event, "delta"));
    } else if (type == "response.output_item.added") {
      auto item = event.value("item").toObject();
      if (text(item, "type") == "function_call") {
        auto call = parseCall(item, config, model);
        calls[text(item, "id")] = call;
        emit toolCallStarted(call);
      }
    } else if (type == "response.function_call_arguments.delta") {
      auto it = calls.find(text(event, "item_id"));
      if (it != calls.end()) {
        auto delta = text(event, "delta");
        it->second.arguments += delta;
        emit toolCallDelta(it->second.id, delta);
      }
    } else if (type == "response.output_item.done") {
      auto item = event.value("item").toObject();
      if (text(item, "type") == "function_call") {
        auto call = parseCall(item, config, model);
        calls.erase(text(item, "id"));
        emit toolCallFinished(call);
      }
    } else if (type == "response.failed" || type == "error") {
      fail(apiError(type == "error" ? event
                                    : event.value("response").toObject()));
    } else if (type == "response.completed" || type == "response.incomplete") {
      auto output =
          parseOutput(event.value("response").toObject(), config, model);
      if (output.usage)
        emit usageUpdated(*output.usage);
      if (!terminal) {
        terminal = true;
        emit finished(output);
      }
    }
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
        if (!terminal)
          fail({LLMErrorCode::Network,
                "Response stream ended before a terminal event"});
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
  std::unordered_map<std::string, ToolCall> calls;
};

QFuture<LLMOutput> generate(const Provider &provider, const ModelSpec &model,
                            const LLMRequest &request, GlobalContext &ctx) {
  try {
    Config config(provider);
    return jsonFuture<LLMOutput>(
        post(ctx.network,
             ctx.authentication.authorizeApiKey(
                 config.authId,
                 requestFor(config, "responses", request.options.timeout)),
             buildRequest(config, model.id, request, false), false),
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
  return new ResponsesStream(Config(provider), model.id, request, parent, ctx);
}

QFuture<std::vector<ModelSpec>> getModels(const Provider &provider,
                                          GlobalContext &ctx) {
  try {
    Config config(provider);
    return ctx.authentication
        .authorize(config.authId, requestFor(config, "models"))
        .then(&ctx.network,
              [&ctx, &provider, config](QNetworkRequest request) {
                return jsonFuture<std::vector<ModelSpec>>(
                    ctx.network.get(request),
                    [config, &provider](const QJsonObject &response) {
                      const bool plan = config.plan;
                      auto list = response.value(plan ? "models" : "data");
                      if (!list.isArray())
                        throw LLMException(
                            {LLMErrorCode::Unknown, "Invalid models response"});
                      std::vector<ModelSpec> models;
                      for (const auto &value : list.toArray()) {
                        const auto entry = value.toObject();
                        if (plan && text(entry, "visibility") != "list")
                          continue;
                        auto id = text(entry, plan ? "slug" : "id");
                        if (id.empty())
                          continue;
                        ModelSpec model{id, utf8(id), provider};
                        model.providerId = provider.id;
                        if (plan) {
                          model.capabilities.streaming = true;
                          model.capabilities.tools = true;
                          auto name = text(entry, "display_name");
                          if (!name.empty())
                            model.name = utf8(name);
                        }
                        const auto metadata = std::ranges::find(
                            provider.models, id, &ModelMetadata::id);
                        if (metadata != provider.models.end()) {
                          if (!metadata->name.isEmpty())
                            model.name = metadata->name;
                          model.capabilities = metadata->capabilities;
                          model.context_window = metadata->contextWindow;
                          model.max_output_tokens = metadata->maxOutputTokens;
                        }
                        if (plan)
                          model.capabilities.streaming = true;
                        models.push_back(std::move(model));
                      }
                      return models;
                    });
              })
        .unwrap();
  } catch (...) {
    return failedFuture<std::vector<ModelSpec>>(currentError());
  }
}

QFuture<ResourceInput> upload(const Provider &provider,
                              const types::resource &resource,
                              GlobalContext &ctx) {
  try {
    Config config(provider);
    auto request = ctx.authentication.authorizeApiKey(
        config.authId, requestFor(config, "files"));
    auto device = resource.open();
    const auto mimeType = resource.mimeType();
    const auto filename = resource.name();
    auto multipart =
        std::make_unique<QHttpMultiPart>(QHttpMultiPart::FormDataType);
    QHttpPart purpose;
    purpose.setHeader(QNetworkRequest::ContentDispositionHeader,
                      "form-data; name=\"purpose\"");
    purpose.setBody("user_data");
    multipart->append(purpose);

    auto name = utf8(filename);
    name.replace('\\', '_').replace('"', '_').replace('\r', '_').replace('\n',
                                                                         '_');
    QHttpPart file;
    file.setHeader(QNetworkRequest::ContentDispositionHeader,
                   QStringLiteral("form-data; name=\"file\"; filename=\"") +
                       name + '"');
    file.setHeader(QNetworkRequest::ContentTypeHeader, utf8(mimeType));
    file.setBodyDevice(device.get());
    device.release()->setParent(multipart.get());
    multipart->append(file);
    auto *reply = ctx.network.post(request, multipart.get());
    multipart.release()->setParent(reply);
    return jsonFuture<ResourceInput>(
        reply, [baseUrl = config.baseUrl, mimeType, filename,
                local = std::make_shared<const types::resource>(resource)](
                   const QJsonObject &object) {
          auto id = text(object, "id");
          if (id.empty())
            throw LLMException(
                {LLMErrorCode::Unknown, "File upload returned no ID"});
          return ResourceInput{local,
                               {},
                               UploadedFile{"responses", baseUrl, std::move(id),
                                            mimeType, filename, std::nullopt}};
        });
  } catch (...) {
    return failedFuture<ResourceInput>(currentError());
  }
}
} // namespace

Provider makeResponsesProvider(GlobalContext &ctx, ResponsesConfig config) {
  const bool plan = std::holds_alternative<OAuthAuth>(config.authentication);
  while (plan && config.baseUrl.ends_with('/'))
    config.baseUrl.pop_back();
  auto auth =
      ctx.authentication.bind(config.baseUrl, std::move(config.authentication),
                              AuthenticationManager::Scheme::Bearer);
  return {.id = std::move(config.providerId),
          .name = std::move(config.name),
          .protocol = "responses",
          .data = {std::move(config.baseUrl), std::move(auth),
                   std::to_string(config.timeout.count()),
                   config.requestEncryptedReasoning ? "1" : "0",
                   plan ? "1" : "0"},
          .models = std::move(config.models),
          .generate = plan ? fallback::generate : generate,
          .generate_stream = generateStream,
          .get_models = getModels,
          .upload = plan ? fallback::upload : upload};
}
} // namespace lyra::desktop

#include "restoredMessage.hpp"
#include "persistentId.hpp"
#include "resource/resourceManager.hpp"
#include <QSet>

#include <stdexcept>
#include <type_traits>

namespace lyra::desktop {
namespace {
[[noreturn]] void invalid(const char *message) {
  throw std::invalid_argument(message);
}

QString roleName(Role role) {
  switch (role) {
  case Role::System:
    return QStringLiteral("system");
  case Role::Developer:
    return QStringLiteral("developer");
  case Role::User:
    return QStringLiteral("user");
  case Role::Assistant:
    return QStringLiteral("assistant");
  case Role::Tool:
    return QStringLiteral("tool");
  }
  invalid("Invalid message role");
}

Role parseRole(const QString &role) {
  if (role == "system")
    return Role::System;
  if (role == "developer")
    return Role::Developer;
  if (role == "user")
    return Role::User;
  if (role == "assistant")
    return Role::Assistant;
  if (role == "tool")
    return Role::Tool;
  invalid("Unknown restored message role");
}

QString detailName(ImageDetail detail) {
  switch (detail) {
  case ImageDetail::Auto:
    return QStringLiteral("auto");
  case ImageDetail::Low:
    return QStringLiteral("low");
  case ImageDetail::High:
    return QStringLiteral("high");
  }
  invalid("Invalid image detail");
}

ImageDetail parseDetail(const QString &detail) {
  if (detail == "auto")
    return ImageDetail::Auto;
  if (detail == "low")
    return ImageDetail::Low;
  if (detail == "high")
    return ImageDetail::High;
  invalid("Unknown image detail");
}

QString requiredString(const QJsonObject &object, const QString &key) {
  const auto field = object.value(key);
  if (!field.isString())
    throw std::invalid_argument("Invalid restored message field: " +
                                key.toStdString());
  return field.toString();
}

std::optional<std::string> optionalString(const QJsonObject &object,
                                          const QString &key) {
  if (!object.contains(key))
    return std::nullopt;
  return requiredString(object, key).toStdString();
}

std::optional<ImageDetail> optionalDetail(const QJsonObject &object) {
  if (!object.contains("detail"))
    return std::nullopt;
  return parseDetail(requiredString(object, "detail"));
}

bool requiredBool(const QJsonObject &object, const QString &key) {
  const auto field = object.value(key);
  if (!field.isBool())
    throw std::invalid_argument("Invalid restored message field: " +
                                key.toStdString());
  return field.toBool();
}

QJsonObject providerContextToJson(const ProviderContext &context) {
  return {{"protocol", QString::fromUtf8(context.protocol)},
          {"provider", QString::fromUtf8(context.provider)},
          {"model", QString::fromUtf8(context.model)},
          {"payload", QString::fromUtf8(context.payload)}};
}

ProviderContext providerContextFromJson(const QJsonObject &object) {
  return {requiredString(object, "protocol").toStdString(),
          requiredString(object, "provider").toStdString(),
          requiredString(object, "model").toStdString(),
          requiredString(object, "payload").toStdString()};
}

std::optional<ProviderContext> optionalContext(const QJsonObject &object) {
  if (!object.contains("context"))
    return std::nullopt;
  if (!object.value("context").isObject())
    invalid("Invalid provider context");
  return providerContextFromJson(object.value("context").toObject());
}

QJsonObject uploadedFileFields(const UploadedFile &uploaded) {
  QJsonObject object{{"protocol", QString::fromUtf8(uploaded.protocol)},
                     {"provider", QString::fromUtf8(uploaded.provider)},
                     {"file_id", QString::fromUtf8(uploaded.fileId)},
                     {"mime_type", QString::fromUtf8(uploaded.mimeType)},
                     {"filename", QString::fromUtf8(uploaded.filename)}};
  if (uploaded.detail)
    object["detail"] = detailName(*uploaded.detail);
  return object;
}

UploadedFile uploadedFileFromJson(const QJsonObject &object) {
  return {requiredString(object, "protocol").toStdString(),
          requiredString(object, "provider").toStdString(),
          requiredString(object, "file_id").toStdString(),
          requiredString(object, "mime_type").toStdString(),
          requiredString(object, "filename").toStdString(),
          optionalDetail(object)};
}

QJsonObject uploadedFileToJson(const UploadedFile &uploaded) {
  auto object = uploadedFileFields(uploaded);
  object["type"] = QStringLiteral("uploaded_file");
  return object;
}

QJsonObject remoteResourceToJson(const RemoteResource &remote) {
  QJsonObject object{{"type", "remote_resource"},
                     {"url", QString::fromUtf8(remote.url)},
                     {"mime_type", QString::fromUtf8(remote.mimeType)}};
  if (remote.filename)
    object["filename"] = QString::fromUtf8(*remote.filename);
  if (remote.detail)
    object["detail"] = detailName(*remote.detail);
  return object;
}

RemoteResource remoteResourceFromJson(const QJsonObject &object) {
  return {requiredString(object, "url").toStdString(),
          requiredString(object, "mime_type").toStdString(),
          optionalString(object, "filename"), optionalDetail(object)};
}

QJsonObject restoredResourceToJson(const RestoredResource &resource) {
  QJsonObject object{{"type", "resource"}, {"id", uuidString(resource.id)}};
  if (resource.detail)
    object["detail"] = detailName(*resource.detail);
  if (resource.uploaded)
    object["uploaded"] = uploadedFileFields(*resource.uploaded);
  return object;
}

RestoredResource restoredResourceFromJson(const QJsonObject &object) {
  RestoredResource resource{parseUuid(requiredString(object, "id")),
                            optionalDetail(object), std::nullopt};
  if (object.contains("uploaded")) {
    if (!object.value("uploaded").isObject())
      invalid("Invalid uploaded file metadata");
    resource.uploaded =
        uploadedFileFromJson(object.value("uploaded").toObject());
  }
  return resource;
}

QJsonObject reasoningToJson(const ReasoningContent &reasoning) {
  QJsonObject object{{"type", "reasoning"}};
  if (reasoning.summary)
    object["summary"] = QString::fromUtf8(*reasoning.summary);
  if (reasoning.text)
    object["text"] = QString::fromUtf8(*reasoning.text);
  if (reasoning.context)
    object["context"] = providerContextToJson(*reasoning.context);
  return object;
}

ReasoningContent reasoningFromJson(const QJsonObject &object) {
  return {optionalString(object, "summary"), optionalString(object, "text"),
          optionalContext(object)};
}

QJsonObject toolCallToJson(const ToolCall &call) {
  QJsonObject object{{"type", "tool_call"},
                     {"id", QString::fromUtf8(call.id)},
                     {"name", QString::fromUtf8(call.name)},
                     {"arguments", QString::fromUtf8(call.arguments)}};
  if (call.context)
    object["context"] = providerContextToJson(*call.context);
  return object;
}

ToolCall toolCallFromJson(const QJsonObject &object) {
  return {requiredString(object, "id").toStdString(),
          requiredString(object, "name").toStdString(),
          requiredString(object, "arguments").toStdString(),
          optionalContext(object)};
}

ResourceInput toResourceInput(const RestoredResource &resource,
                              const ResourceManager &resources) {
  return {std::make_shared<const types::resource>(
              resources.getResource(resource.id)),
          resource.detail, resource.uploaded};
}

RestoredResource fromResourceInput(const ResourceInput &input,
                                   const ResourceManager &resources) {
  if (!input.resource)
    invalid("Cannot store a null resource");
  const auto id = resources.resourceId(*input.resource);
  if (!id)
    invalid("Resource must be imported before storing a message");
  return {*id, input.detail, input.uploaded};
}

ToolResult toToolResult(const RestoredToolResult &restored,
                        const ResourceManager &resources) {
  ToolResult result{restored.callId, {}, restored.isError, restored.name};
  result.content.reserve(restored.content.size());
  for (const auto &item : restored.content) {
    result.content.push_back(std::visit(
        [&](const auto &value) -> ToolResultItem {
          using Type = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<Type, RestoredResource>)
            return {toResourceInput(value, resources)};
          else
            return {value};
        },
        item.data));
  }
  return result;
}

RestoredToolResult fromToolResult(const ToolResult &result,
                                  const ResourceManager &resources) {
  RestoredToolResult restored{result.callId, {}, result.isError, result.name};
  restored.content.reserve(result.content.size());
  for (const auto &item : result.content) {
    restored.content.push_back(std::visit(
        [&](const auto &value) -> RestoredToolResultItem {
          using Type = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<Type, ResourceInput>)
            return {fromResourceInput(value, resources)};
          else
            return {value};
        },
        item.data));
  }
  return restored;
}
} // namespace

QJsonObject RestoredToolResultItem::toJson() const {
  return std::visit(
      [](const auto &value) -> QJsonObject {
        using Type = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Type, std::string>) {
          return {{"type", "text"}, {"text", QString::fromUtf8(value)}};
        } else if constexpr (std::is_same_v<Type, RestoredResource>) {
          return restoredResourceToJson(value);
        } else if constexpr (std::is_same_v<Type, UploadedFile>) {
          return uploadedFileToJson(value);
        } else {
          static_assert(std::is_same_v<Type, RemoteResource>);
          return remoteResourceToJson(value);
        }
      },
      data);
}

RestoredToolResultItem
RestoredToolResultItem::fromJson(const QJsonObject &object) {
  const auto type = requiredString(object, "type");
  if (type == "text")
    return {requiredString(object, "text").toStdString()};
  if (type == "resource")
    return {restoredResourceFromJson(object)};
  if (type == "uploaded_file")
    return {uploadedFileFromJson(object)};
  if (type == "remote_resource")
    return {remoteResourceFromJson(object)};
  invalid("Unknown restored tool result item type");
}

QJsonObject RestoredToolResult::toJson() const {
  QJsonArray array;
  for (const auto &item : content)
    array.append(item.toJson());
  QJsonObject object{{"type", "tool_result"},
                     {"call_id", QString::fromUtf8(callId)},
                     {"content", array},
                     {"is_error", isError}};
  if (name)
    object["name"] = QString::fromUtf8(*name);
  return object;
}

RestoredToolResult RestoredToolResult::fromJson(const QJsonObject &object) {
  RestoredToolResult result{requiredString(object, "call_id").toStdString(),
                            {},
                            requiredBool(object, "is_error"),
                            optionalString(object, "name")};
  if (object.contains("content")) {
    const auto items = object.value("content");
    if (!items.isArray())
      invalid("Restored tool result content must be an array");
    for (const auto &item : items.toArray()) {
      if (!item.isObject())
        invalid("Restored tool result item must be an object");
      result.content.push_back(
          RestoredToolResultItem::fromJson(item.toObject()));
    }
    return result;
  }
  // Legacy text-only tool_result format compatibility.
  if (object.contains("output")) {
    const auto output = requiredString(object, "output").toStdString();
    if (!output.empty())
      result.content.push_back({output});
    return result;
  }
  invalid("Invalid restored message field: content");
}

ToolResult
RestoredToolResult::toLLMResult(const ResourceManager &resources) const {
  return toToolResult(*this, resources);
}

RestoredToolResult
RestoredToolResult::fromLLMResult(const ToolResult &result,
                                  const ResourceManager &resources) {
  return fromToolResult(result, resources);
}

std::vector<QUuid> RestoredToolResult::resourceIds() const {
  std::vector<QUuid> ids;
  for (const auto &item : content) {
    if (const auto *resource = std::get_if<RestoredResource>(&item.data))
      ids.push_back(resource->id);
  }
  return ids;
}

QJsonObject RestoredMessageItem::toJson() const {
  return std::visit(
      [](const auto &value) -> QJsonObject {
        using Type = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Type, std::string>) {
          return {{"type", "text"}, {"text", QString::fromUtf8(value)}};
        } else if constexpr (std::is_same_v<Type, RefusalContent>) {
          return {{"type", "refusal"}, {"text", QString::fromUtf8(value.text)}};
        } else if constexpr (std::is_same_v<Type, RestoredResource>) {
          return restoredResourceToJson(value);
        } else if constexpr (std::is_same_v<Type, UploadedFile>) {
          return uploadedFileToJson(value);
        } else if constexpr (std::is_same_v<Type, RemoteResource>) {
          return remoteResourceToJson(value);
        } else if constexpr (std::is_same_v<Type, ReasoningContent>) {
          return reasoningToJson(value);
        } else if constexpr (std::is_same_v<Type, ToolCall>) {
          return toolCallToJson(value);
        } else {
          static_assert(std::is_same_v<Type, RestoredToolResult>);
          return value.toJson();
        }
      },
      data);
}

RestoredMessageItem RestoredMessageItem::fromJson(const QJsonObject &object) {
  const auto type = requiredString(object, "type");
  if (type == "text")
    return {requiredString(object, "text").toStdString()};
  if (type == "refusal")
    return {RefusalContent{requiredString(object, "text").toStdString()}};
  if (type == "resource")
    return {restoredResourceFromJson(object)};
  if (type == "uploaded_file")
    return {uploadedFileFromJson(object)};
  if (type == "remote_resource")
    return {remoteResourceFromJson(object)};
  if (type == "reasoning")
    return {reasoningFromJson(object)};
  if (type == "tool_call")
    return {toolCallFromJson(object)};
  if (type == "tool_result")
    return {RestoredToolResult::fromJson(object)};
  invalid("Unknown restored message item type");
}

QJsonObject RestoredMessage::toJson() const {
  QJsonArray array;
  for (const auto &item : items)
    array.append(item.toJson());
  return {{"message_id", uuidString(messageId)},
          {"role", roleName(role)},
          {"items", array}};
}

RestoredMessage RestoredMessage::fromJson(const QJsonObject &object) {
  RestoredMessage message{parseRole(requiredString(object, "role")), {}};
  if (object.contains("message_id"))
    message.messageId = parseUuid(requiredString(object, "message_id"));
  const auto items = object.value("items");
  if (!items.isArray())
    invalid("Restored message items must be an array");
  for (const auto &item : items.toArray()) {
    if (!item.isObject())
      invalid("Restored message item must be an object");
    message.items.push_back(RestoredMessageItem::fromJson(item.toObject()));
  }
  return message;
}

RestoredMessage RestoredMessage::fromLLMOutput(const LLMOutput &output) {
  RestoredMessage message{Role::Assistant, {}, output.messageId};
  if (!output.items.empty()) {
    message.items.reserve(output.items.size());
    for (const auto &item : output.items) {
      message.items.push_back(std::visit(
          [](const auto &value) -> RestoredMessageItem { return {value}; },
          item));
    }
    return message;
  }
  // Providers without ordered output items still preserve their visible data.
  for (const auto &reasoning : output.reasoning)
    message.items.push_back({reasoning});
  if (!output.text.empty())
    message.items.push_back({output.text});
  for (const auto &call : output.toolCalls)
    message.items.push_back({call});
  return message;
}

LLMMessage
RestoredMessage::toLLMMessage(const ResourceManager &resources) const {
  LLMMessage message{role, {}, std::nullopt, messageId};
  message.items.reserve(items.size());
  for (const auto &item : items) {
    message.items.push_back(std::visit(
        [&](const auto &value) -> LLMInputItem {
          using Type = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<Type, RestoredResource>)
            return {toResourceInput(value, resources)};
          else if constexpr (std::is_same_v<Type, RestoredToolResult>)
            return {toToolResult(value, resources)};
          else
            return {value};
        },
        item.data));
  }
  return message;
}

RestoredMessage
RestoredMessage::fromLLMMessage(const LLMMessage &message,
                                const ResourceManager &resources) {
  RestoredMessage restored{message.role, {}, message.messageId};
  restored.items.reserve(message.items.size());
  for (const auto &item : message.items) {
    restored.items.push_back(std::visit(
        [&](const auto &value) -> RestoredMessageItem {
          using Type = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<Type, ResourceInput>)
            return {fromResourceInput(value, resources)};
          else if constexpr (std::is_same_v<Type, ToolResult>)
            return {fromToolResult(value, resources)};
          else
            return {value};
        },
        item.data));
  }
  return restored;
}

std::vector<QUuid> RestoredMessage::resourceIds() const {
  std::vector<QUuid> ids;
  for (const auto &item : items) {
    if (const auto *resource = std::get_if<RestoredResource>(&item.data)) {
      ids.push_back(resource->id);
    } else if (const auto *result =
                   std::get_if<RestoredToolResult>(&item.data)) {
      const auto resultIds = result->resourceIds();
      ids.insert(ids.end(), resultIds.begin(), resultIds.end());
    }
  }
  return ids;
}

void RestoredInput::validateMessageIds() const {
  QSet<QUuid> ids;
  for (const auto &message : messages) {
    if (message.messageId.isNull() || ids.contains(message.messageId))
      invalid("Null or duplicate message ID in history");
    ids.insert(message.messageId);
  }
}

QJsonArray RestoredInput::toJson() const {
  QJsonArray array;
  for (const auto &message : messages)
    array.append(message.toJson());
  return array;
}

RestoredInput RestoredInput::fromJson(const QJsonArray &array) {
  RestoredInput input;
  for (const auto &message : array) {
    if (!message.isObject())
      invalid("Restored input message must be an object");
    input.messages.push_back(RestoredMessage::fromJson(message.toObject()));
  }
  input.validateMessageIds();
  return input;
}

LLMInput RestoredInput::toLLMInput(const ResourceManager &resources) const {
  LLMInput input;
  input.messages.reserve(messages.size());
  for (const auto &message : messages)
    input.messages.push_back(message.toLLMMessage(resources));
  return input;
}

RestoredInput RestoredInput::fromLLMInput(const LLMInput &input,
                                          const ResourceManager &resources) {
  RestoredInput restored;
  restored.messages.reserve(input.messages.size());
  for (const auto &message : input.messages)
    restored.messages.push_back(
        RestoredMessage::fromLLMMessage(message, resources));
  return restored;
}

std::vector<QUuid> RestoredInput::resourceIds() const {
  std::vector<QUuid> ids;
  for (const auto &message : messages) {
    const auto messageIds = message.resourceIds();
    ids.insert(ids.end(), messageIds.begin(), messageIds.end());
  }
  return ids;
}
} // namespace lyra::desktop

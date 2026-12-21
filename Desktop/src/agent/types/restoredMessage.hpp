#pragma once

#include "outputTypes.hpp"
#include "requestTypes.hpp"
#include "resource/resourceManager.hpp"
#include <QJsonArray>
#include <QJsonObject>
#include <QUuid>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace lyra::desktop {
struct RestoredResource {
  QUuid id;
  std::optional<ImageDetail> detail;
  std::optional<UploadedFile> uploaded;
};

struct RestoredToolResultItem {
  std::variant<std::string, RestoredResource, UploadedFile, RemoteResource>
      data;

  QJsonObject toJson() const;
  static RestoredToolResultItem fromJson(const QJsonObject &object);
};

struct RestoredToolResult {
  std::string callId;
  std::vector<RestoredToolResultItem> content;
  bool isError = false;
  std::optional<std::string> name;

  QJsonObject toJson() const;
  static RestoredToolResult fromJson(const QJsonObject &object);
  ToolResult toLLMResult(const ResourceManager &resources) const;
  static RestoredToolResult fromLLMResult(const ToolResult &result,
                                          const ResourceManager &resources);
  std::vector<QUuid> resourceIds() const;
};

// Persistent message items store resource IDs instead of device/path objects.
struct RestoredMessageItem {
  std::variant<std::string, RefusalContent, RestoredResource, UploadedFile,
               RemoteResource, ReasoningContent, ToolCall, RestoredToolResult>
      data;

  QJsonObject toJson() const;
  static RestoredMessageItem fromJson(const QJsonObject &object);
};

struct RestoredMessage {
  Role role;
  std::vector<RestoredMessageItem> items;
  QUuid messageId = QUuid::createUuid();

  QJsonObject toJson() const;
  static RestoredMessage fromJson(const QJsonObject &object);
  static RestoredMessage fromLLMOutput(const LLMOutput &output);

  LLMMessage toLLMMessage(const ResourceManager &resources) const;
  // Resource inputs must have been imported into the supplied resource store.
  static RestoredMessage fromLLMMessage(const LLMMessage &message,
                                        const ResourceManager &resources);

  // Preserves multiplicity for persistent reference accounting.
  std::vector<QUuid> resourceIds() const;
};

struct RestoredInput {
  std::vector<RestoredMessage> messages;

  void validateMessageIds() const;
  QJsonArray toJson() const;
  static RestoredInput fromJson(const QJsonArray &array);

  LLMInput toLLMInput(const ResourceManager &resources) const;
  static RestoredInput fromLLMInput(const LLMInput &input,
                                    const ResourceManager &resources);

  std::vector<QUuid> resourceIds() const;
};
} // namespace lyra::desktop

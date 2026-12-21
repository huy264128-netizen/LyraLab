#pragma once

#include "restoredMessage.hpp"
#include <QList>
#include <QString>
#include <QUuid>
#include <optional>
#include <variant>

namespace lyra::desktop {

struct DisplayRefusalContent {
  QString text;
  bool operator==(const DisplayRefusalContent &) const = default;
};

struct DisplayRemoteResource {
  QString label;
  QString mimeType;
  QString source;
  bool operator==(const DisplayRemoteResource &) const = default;
};

struct DisplayReasoningContent {
  std::optional<QString> summary;
  std::optional<QString> text;
  bool operator==(const DisplayReasoningContent &) const = default;
};

struct DisplayToolCall {
  QString id;
  QString name;
  QString arguments;
  bool operator==(const DisplayToolCall &) const = default;
};

struct DisplayToolResultItem {
  std::variant<QString, QUuid, DisplayRemoteResource> data;

  static DisplayToolResultItem
  fromRestoredItem(const RestoredToolResultItem &item);
  bool operator==(const DisplayToolResultItem &) const = default;
};

struct DisplayToolResult {
  QString callId;
  QList<DisplayToolResultItem> content;
  bool isError = false;
  std::optional<QString> name;
  bool operator==(const DisplayToolResult &) const = default;
};

struct DisplayMessageItem {
  std::variant<QString, DisplayRefusalContent, QUuid, DisplayRemoteResource,
               DisplayReasoningContent, DisplayToolCall, DisplayToolResult>
      data;

  static DisplayMessageItem fromRestoredItem(const RestoredMessageItem &item);
  bool operator==(const DisplayMessageItem &) const = default;
};

struct DisplayMessage {
  Role role;
  QList<DisplayMessageItem> items;
  QUuid messageId = QUuid::createUuid();

  static DisplayMessage fromRestoredMessage(const RestoredMessage &message);
  static DisplayMessage fromLLMOutput(const LLMOutput &output);
  bool operator==(const DisplayMessage &) const = default;
};

using DisplayMessageList = QList<DisplayMessage>;

DisplayMessageList toDisplayMessageList(const RestoredInput &input);

} // namespace lyra::desktop

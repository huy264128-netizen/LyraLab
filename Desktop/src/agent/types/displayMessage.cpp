#include "displayMessage.hpp"

#include <type_traits>

namespace lyra::desktop {
namespace {
std::optional<QString> displayText(const std::optional<std::string> &text) {
  if (!text)
    return std::nullopt;
  return QString::fromUtf8(*text);
}

DisplayRemoteResource fromUploadedFile(const UploadedFile &uploaded) {
  const auto label = uploaded.filename.empty()
                         ? QString::fromUtf8(uploaded.fileId)
                         : QString::fromUtf8(uploaded.filename);
  return {label, QString::fromUtf8(uploaded.mimeType),
          QString::fromUtf8(uploaded.fileId)};
}

DisplayRemoteResource fromRemoteResource(const RemoteResource &remote) {
  const auto label = remote.filename && !remote.filename->empty()
                         ? QString::fromUtf8(*remote.filename)
                         : QString::fromUtf8(remote.url);
  return {label, QString::fromUtf8(remote.mimeType),
          QString::fromUtf8(remote.url)};
}
} // namespace

DisplayToolResultItem
DisplayToolResultItem::fromRestoredItem(const RestoredToolResultItem &item) {
  return std::visit(
      [](const auto &value) -> DisplayToolResultItem {
        using Type = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Type, std::string>) {
          return {QString::fromUtf8(value)};
        } else if constexpr (std::is_same_v<Type, RestoredResource>) {
          return {value.id};
        } else if constexpr (std::is_same_v<Type, UploadedFile>) {
          return {fromUploadedFile(value)};
        } else {
          static_assert(std::is_same_v<Type, RemoteResource>);
          return {fromRemoteResource(value)};
        }
      },
      item.data);
}

DisplayMessageItem
DisplayMessageItem::fromRestoredItem(const RestoredMessageItem &item) {
  return std::visit(
      [](const auto &value) -> DisplayMessageItem {
        using Type = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Type, std::string>) {
          return {QString::fromUtf8(value)};
        } else if constexpr (std::is_same_v<Type, RefusalContent>) {
          return {DisplayRefusalContent{QString::fromUtf8(value.text)}};
        } else if constexpr (std::is_same_v<Type, RestoredResource>) {
          return {value.id};
        } else if constexpr (std::is_same_v<Type, UploadedFile>) {
          return {fromUploadedFile(value)};
        } else if constexpr (std::is_same_v<Type, RemoteResource>) {
          return {fromRemoteResource(value)};
        } else if constexpr (std::is_same_v<Type, ReasoningContent>) {
          return {DisplayReasoningContent{displayText(value.summary),
                                          displayText(value.text)}};
        } else if constexpr (std::is_same_v<Type, ToolCall>) {
          return {DisplayToolCall{QString::fromUtf8(value.id),
                                  QString::fromUtf8(value.name),
                                  QString::fromUtf8(value.arguments)}};
        } else {
          static_assert(std::is_same_v<Type, RestoredToolResult>);
          QList<DisplayToolResultItem> content;
          content.reserve(static_cast<qsizetype>(value.content.size()));
          for (const auto &part : value.content)
            content.append(DisplayToolResultItem::fromRestoredItem(part));
          return {DisplayToolResult{QString::fromUtf8(value.callId),
                                    std::move(content), value.isError,
                                    displayText(value.name)}};
        }
      },
      item.data);
}

DisplayMessage
DisplayMessage::fromRestoredMessage(const RestoredMessage &message) {
  DisplayMessage display{message.role, {}, message.messageId};
  display.items.reserve(static_cast<qsizetype>(message.items.size()));
  for (const auto &item : message.items)
    display.items.append(DisplayMessageItem::fromRestoredItem(item));
  return display;
}

DisplayMessage DisplayMessage::fromLLMOutput(const LLMOutput &output) {
  return fromRestoredMessage(RestoredMessage::fromLLMOutput(output));
}

DisplayMessageList toDisplayMessageList(const RestoredInput &input) {
  DisplayMessageList list;
  list.reserve(static_cast<qsizetype>(input.messages.size()));
  for (const auto &message : input.messages)
    list.append(DisplayMessage::fromRestoredMessage(message));
  return list;
}
} // namespace lyra::desktop

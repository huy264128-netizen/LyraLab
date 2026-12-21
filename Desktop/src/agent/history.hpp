#pragma once

#include "types/restoredMessage.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>

#include <QSet>
#include <utility>

namespace lyra::desktop {

class HistoryImpl {
public:
  HistoryImpl() = default;
  explicit HistoryImpl(RestoredInput input) : stored(std::move(input)) {
    stored.validateMessageIds();
    for (const auto &message : stored.messages)
      ids.insert(message.messageId);
  }

  void append(RestoredMessage message) {
    // Reusing a message as input creates a new occurrence in this history.
    while (message.messageId.isNull() || containsMessage(message.messageId))
      message.messageId = QUuid::createUuid();
    ids.insert(message.messageId);
    stored.messages.push_back(std::move(message));
  }

  void appendMessage(const LLMMessage &message,
                     const ResourceManager &resources) {
    append(RestoredMessage::fromLLMMessage(message, resources));
  }

  void appendOutput(const LLMOutput &output) {
    append(RestoredMessage::fromLLMOutput(output));
  }

  bool containsMessage(QUuid id) const noexcept { return ids.contains(id); }

  const RestoredInput &storedInput() const noexcept { return stored; }

  LLMInput toLLMInput(const ResourceManager &resources) const {
    // Only newly appended messages need conversion. Resolve local attachments
    // against the supplied store on each request to detect removal or a store
    // switch.
    LLMInput input;
    input.messages.reserve(stored.messages.size());
    for (std::size_t i = 0; i < stored.messages.size(); ++i) {
      const auto &message = stored.messages[i];
      if (i == converted.size()) {
        if (message.resourceIds().empty())
          converted.emplace_back(message.toLLMMessage(resources));
        else
          converted.emplace_back(std::nullopt);
      }
      if (converted[i])
        input.messages.push_back(*converted[i]);
      else
        input.messages.push_back(message.toLLMMessage(resources));
    }
    return input;
  }

private:
  RestoredInput stored;
  QSet<QUuid> ids;
  mutable std::vector<std::optional<LLMMessage>> converted;
};

using History = maotl::reflectable<HistoryImpl, "History">;

} // namespace lyra::desktop

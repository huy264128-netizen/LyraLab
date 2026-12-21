#pragma once

#include "agent/types/displayMessage.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QScrollArea>

class QVBoxLayout;

namespace lyra::desktop {

struct MessageRow {
  QUuid messageId;
  Role role;
  QList<DisplayMessageItem> items;
  QWidget *widget = nullptr;
};

struct MessageListElements {
  QScrollArea *view = nullptr;
  QWidget *content = nullptr;
  QVBoxLayout *layout = nullptr;
  const DisplayMessageList *messages = nullptr;
  QList<MessageRow> rows;
  bool refreshPending = false;

  void setMessages(const DisplayMessageList *value);
  void refresh();
};

using ReflectedMessageListElements = maotl::reflectable<MessageListElements>;

class MessageListWidget : public QScrollArea {
public:
  explicit MessageListWidget(QWidget *parent = nullptr);

  // Non-owning pointer. The list must outlive its attachment to the widget.
  // Passing nullptr clears the view. Pass a new pointer to replace the list.
  void setMessages(const DisplayMessageList *messages);

  // Apply in-place changes now or coalesce a burst of streaming updates.
  void scheduleRefresh();
  void refresh();

private:
  ReflectedMessageListElements reflected{};
};

} // namespace lyra::desktop

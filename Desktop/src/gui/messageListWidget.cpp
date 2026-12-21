#include "messageListWidget.hpp"
#include "markdownWidget.hpp"

#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QQueue>
#include <QSet>
#include <QSizePolicy>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace lyra::desktop {
namespace {

QString roleName(Role role) {
  switch (role) {
  case Role::System:
    return QObject::tr("System");
  case Role::Developer:
    return QObject::tr("Developer");
  case Role::User:
    return QObject::tr("User");
  case Role::Assistant:
    return QObject::tr("Assistant");
  case Role::Tool:
    return QObject::tr("Tool");
  }
  return {};
}

QLabel *plainText(const QString &text, QWidget *parent) {
  auto *label = new QLabel(text, parent);
  label->setTextFormat(Qt::PlainText);
  label->setWordWrap(true);
  label->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                 Qt::TextSelectableByKeyboard);
  auto policy = label->sizePolicy();
  policy.setHorizontalPolicy(QSizePolicy::Ignored);
  label->setSizePolicy(policy);
  return label;
}

QLabel *heading(const QString &text, QWidget *parent) {
  auto *label = plainText(text, parent);
  auto font = label->font();
  font.setBold(true);
  label->setFont(font);
  label->setTextInteractionFlags(Qt::NoTextInteraction);
  return label;
}

void appendAttachmentLabel(const QString &label, const QString &tooltip,
                           QWidget *parent, QVBoxLayout *layout) {
  auto *widget = plainText(QObject::tr("Attachment · %1").arg(label), parent);
  widget->setToolTip(tooltip);
  layout->addWidget(widget);
}

void appendItem(const DisplayMessageItem &item, Role role, QWidget *card,
                QVBoxLayout *layout) {
  if (const auto *text = std::get_if<QString>(&item.data)) {
    if (role == Role::Assistant)
      layout->addWidget(new MarkdownWidget(*text, card));
    else
      layout->addWidget(plainText(*text, card));
  } else if (const auto *refusal =
                 std::get_if<DisplayRefusalContent>(&item.data)) {
    layout->addWidget(plainText(refusal->text, card));
  } else if (const auto *resource = std::get_if<QUuid>(&item.data)) {
    const auto id = resource->toString(QUuid::WithoutBraces);
    appendAttachmentLabel(id, id, card, layout);
  } else if (const auto *remote =
                 std::get_if<DisplayRemoteResource>(&item.data)) {
    appendAttachmentLabel(remote->label, remote->source, card, layout);
  }
}

QVBoxLayout *appendMessageContent(MessageListElements &ui, Role role) {
  auto *row = new QWidget(ui.content);
  auto *rowLayout = new QHBoxLayout(row);
  rowLayout->setContentsMargins(0, 0, 0, 0);
  rowLayout->setSpacing(0);

  const bool assistant = role == Role::Assistant;
  QWidget *body = nullptr;
  if (assistant) {
    body = new QWidget(row);
    body->setObjectName(QStringLiteral("assistantMessage"));
  } else {
    auto *card = new QFrame(row);
    card->setObjectName(QStringLiteral("messageCard"));
    card->setProperty("userMessage", role == Role::User);
    body = card;
  }
  body->setAccessibleName(roleName(role));
  body->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  if (role == Role::User)
    rowLayout->addSpacing(44);
  rowLayout->addWidget(body, 1);
  if (role != Role::User && !assistant)
    rowLayout->addSpacing(44);

  auto *layout = new QVBoxLayout(body);
  if (assistant)
    layout->setContentsMargins(8, 4, 8, 4);
  else
    layout->setContentsMargins(14, 12, 14, 12);
  layout->setSpacing(6);
  if (role != Role::User && !assistant)
    layout->addWidget(heading(roleName(role), body));
  ui.layout->addWidget(row);
  return layout;
}

// Match a result to the earliest preceding unresolved call with the same ID.
// Pointers refer to items in the attached list and are used only during
// refresh.
struct ToolPairs {
  QHash<const DisplayToolCall *, const DisplayToolResult *> results;
  QSet<const DisplayToolResult *> matchedResults;
};

ToolPairs pairTools(const DisplayMessageList &messages) {
  ToolPairs pairs;
  QHash<QString, QQueue<const DisplayToolCall *>> pending;
  for (const auto &message : messages) {
    for (const auto &item : message.items) {
      if (const auto *call = std::get_if<DisplayToolCall>(&item.data)) {
        if (!call->id.isEmpty())
          pending[call->id].enqueue(call);
      } else if (const auto *result =
                     std::get_if<DisplayToolResult>(&item.data)) {
        auto position = pending.find(result->callId);
        if (position == pending.end())
          continue;
        const auto *call = position->dequeue();
        pairs.results.insert(call, result);
        pairs.matchedResults.insert(result);
        if (position->isEmpty())
          pending.erase(position);
      }
    }
  }
  return pairs;
}

void bindDisclosure(MessageListElements &ui, QToolButton *toggle,
                    QWidget *details) {
  toggle->setCheckable(true);
  toggle->setArrowType(Qt::RightArrow);
  toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  toggle->setAutoRaise(true);
  details->hide();
  QObject::connect(
      toggle, &QToolButton::toggled, ui.view, [toggle, details](bool expanded) {
        toggle->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        details->setVisible(expanded);
      });
}

void appendToolCard(MessageListElements &ui, const DisplayToolCall *call,
                    const DisplayToolResult *result) {
  auto *row = new QWidget(ui.content);
  auto *rowLayout = new QHBoxLayout(row);
  rowLayout->setContentsMargins(8, 0, 44, 0);

  auto *card = new QFrame(row);
  card->setObjectName(QStringLiteral("toolCard"));
  auto *layout = new QVBoxLayout(card);
  layout->setContentsMargins(10, 6, 10, 6);
  layout->setSpacing(6);

  auto *toggle = new QToolButton(card);
  toggle->setObjectName(QStringLiteral("toolToggle"));
  const auto name = call ? call->name
                         : (result->name && !result->name->isEmpty()
                                ? *result->name
                                : QObject::tr("Tool result"));
  const auto status = !result ? QObject::tr("Pending")
                              : (result->isError ? QObject::tr("Error")
                                                 : QObject::tr("Completed"));
  toggle->setText(QObject::tr("%1 · %2").arg(name, status));
  toggle->setToolTip(call ? call->id : result->callId);
  layout->addWidget(toggle, 0, Qt::AlignLeft);

  auto *details = new QWidget(card);
  details->setObjectName(QStringLiteral("toolDetails"));
  auto *detailsLayout = new QVBoxLayout(details);
  detailsLayout->setContentsMargins(8, 0, 8, 4);
  detailsLayout->setSpacing(6);
  if (call) {
    detailsLayout->addWidget(heading(QObject::tr("Arguments"), details));
    detailsLayout->addWidget(plainText(call->arguments.isEmpty()
                                           ? QObject::tr("No arguments")
                                           : call->arguments,
                                       details));
  }
  if (result) {
    detailsLayout->addWidget(
        heading(result->isError ? QObject::tr("Error") : QObject::tr("Result"),
                details));
    bool renderedOutput = false;
    for (const auto &part : result->content) {
      if (const auto *text = std::get_if<QString>(&part.data)) {
        if (!text->isEmpty()) {
          detailsLayout->addWidget(plainText(*text, details));
          renderedOutput = true;
        }
      } else if (const auto *resource = std::get_if<QUuid>(&part.data)) {
        const auto id = resource->toString(QUuid::WithoutBraces);
        appendAttachmentLabel(id, id, details, detailsLayout);
        renderedOutput = true;
      } else if (const auto *remote =
                     std::get_if<DisplayRemoteResource>(&part.data)) {
        appendAttachmentLabel(remote->label, remote->source, details,
                              detailsLayout);
        renderedOutput = true;
      }
    }
    if (!renderedOutput)
      detailsLayout->addWidget(plainText(QObject::tr("No output"), details));
  }
  layout->addWidget(details);
  bindDisclosure(ui, toggle, details);
  rowLayout->addWidget(card);
  ui.layout->addWidget(row);
}

bool hasText(const std::optional<QString> &text) {
  return text && !text->isEmpty();
}

void appendReasoning(MessageListElements &ui,
                     const DisplayReasoningContent &reasoning) {
  if (!hasText(reasoning.summary) && !hasText(reasoning.text))
    return;

  auto *section = new QWidget(ui.content);
  section->setObjectName(QStringLiteral("reasoningSection"));
  auto *layout = new QVBoxLayout(section);
  layout->setContentsMargins(8, 0, 44, 0);
  layout->setSpacing(4);

  auto *toggle = new QToolButton(section);
  toggle->setObjectName(QStringLiteral("reasoningToggle"));
  toggle->setText(hasText(reasoning.text) ? QObject::tr("Reasoning")
                                          : QObject::tr("Reasoning summary"));
  layout->addWidget(toggle, 0, Qt::AlignLeft);

  auto *details = new QWidget(section);
  details->setObjectName(QStringLiteral("reasoningDetails"));
  auto *detailsLayout = new QVBoxLayout(details);
  detailsLayout->setContentsMargins(16, 0, 0, 4);
  detailsLayout->setSpacing(6);
  if (hasText(reasoning.summary)) {
    if (hasText(reasoning.text))
      detailsLayout->addWidget(heading(QObject::tr("Summary"), details));
    detailsLayout->addWidget(new MarkdownWidget(*reasoning.summary, details));
  }
  if (hasText(reasoning.text))
    detailsLayout->addWidget(new MarkdownWidget(*reasoning.text, details));
  layout->addWidget(details);
  bindDisclosure(ui, toggle, details);
  ui.layout->addWidget(section);
}

QList<MessageRow> describeRows(const DisplayMessageList &messages) {
  QList<MessageRow> rows;
  rows.reserve(messages.size());
  const auto pairs = pairTools(messages);
  for (const auto &message : messages) {
    bool content = false;
    for (const auto &item : message.items) {
      if (auto *reasoning = std::get_if<DisplayReasoningContent>(&item.data)) {
        if (!hasText(reasoning->summary) && !hasText(reasoning->text))
          continue;
      } else if (auto *call = std::get_if<DisplayToolCall>(&item.data)) {
        rows.append({message.messageId, message.role, {item}});
        if (auto *result = pairs.results.value(call, nullptr))
          rows.last().items.append(DisplayMessageItem{*result});
        content = false;
        continue;
      } else if (auto *result = std::get_if<DisplayToolResult>(&item.data)) {
        if (pairs.matchedResults.contains(result))
          continue;
      } else {
        if (!content)
          rows.append({message.messageId, message.role, {}});
        rows.last().items.append(item);
        content = true;
        continue;
      }
      rows.append({message.messageId, message.role, {item}});
      content = false;
    }
  }
  return rows;
}

QWidget *renderRow(MessageListElements &ui, const MessageRow &row) {
  const auto &first = row.items.front().data;
  if (auto *reasoning = std::get_if<DisplayReasoningContent>(&first))
    appendReasoning(ui, *reasoning);
  else if (auto *call = std::get_if<DisplayToolCall>(&first))
    appendToolCard(ui, call,
                   row.items.size() > 1
                       ? std::get_if<DisplayToolResult>(&row.items.back().data)
                       : nullptr);
  else if (auto *result = std::get_if<DisplayToolResult>(&first))
    appendToolCard(ui, nullptr, result);
  else {
    auto *body = appendMessageContent(ui, row.role);
    for (const auto &item : row.items)
      appendItem(item, row.role, body->parentWidget(), body);
  }
  return ui.layout->itemAt(ui.layout->count() - 1)->widget();
}

} // namespace

void MessageListElements::setMessages(const DisplayMessageList *value) {
  messages = value;
}

void MessageListElements::refresh() {
  refreshPending = false;
  auto next = messages ? describeRows(*messages) : QList<MessageRow>{};
  // A message may have several rows, including separate calls with identical
  // IDs.
  QHash<QUuid, QQueue<QWidget *>> previous;
  QHash<QWidget *, qsizetype> indices;
  for (qsizetype i = 0; i < rows.size(); ++i) {
    const auto &row = rows.at(i);
    previous[row.messageId].enqueue(row.widget);
    indices.insert(row.widget, i);
  }
  for (auto &row : next) {
    auto found = previous.find(row.messageId);
    if (found == previous.end() || found->empty())
      continue;
    auto *widget = found->dequeue();
    const auto &old = rows.at(indices.value(widget));
    if (old.role == row.role && old.items == row.items) {
      row.widget = widget;
      indices.remove(widget);
    } else if (auto *toggle = widget->findChild<QToolButton *>();
               toggle && toggle->isChecked()) {
      // Carry expansion across status transitions of the same call or thought.
      const auto &before = old.items.front().data;
      const auto &after = row.items.front().data;
      if (before.index() == after.index() &&
          (std::holds_alternative<DisplayReasoningContent>(after) ||
           old.items.front() == row.items.front())) {
        row.widget = renderRow(*this, row);
        if (auto *replacement = row.widget->findChild<QToolButton *>())
          replacement->setChecked(true);
      }
    }
  }
  for (auto *widget : indices.keys())
    delete widget;
  for (qsizetype i = 0; i < next.size(); ++i) {
    auto &row = next[i];
    if (!row.widget)
      row.widget = renderRow(*this, row);
    if (layout->itemAt(i)->widget() != row.widget)
      layout->insertWidget(i, row.widget);
  }
  rows = std::move(next);
  layout->activate();
}

MessageListWidget::MessageListWidget(QWidget *parent) : QScrollArea(parent) {
  setObjectName(QStringLiteral("messageListWidget"));
  setWidgetResizable(true);
  setFrameShape(QFrame::NoFrame);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  setStyleSheet(QStringLiteral("QFrame#messageCard, QFrame#toolCard {"
                               " background-color: palette(base);"
                               " border: 1px solid palette(mid);"
                               " border-radius: 10px;"
                               "}"
                               "QFrame#messageCard[userMessage=true] {"
                               " background-color: palette(alternate-base);"
                               "}"));

  auto &ui = reflected.wrapped_object();
  ui.view = this;
  ui.content = new QWidget(this);
  ui.layout = new QVBoxLayout(ui.content);
  ui.layout->setContentsMargins(12, 12, 12, 12);
  ui.layout->setSpacing(12);
  ui.layout->setAlignment(Qt::AlignTop);
  ui.layout->setSizeConstraint(QLayout::SetMinAndMaxSize);
  setWidget(ui.content);
}

void MessageListWidget::setMessages(const DisplayMessageList *messages) {
  reflected.setMessages(messages);
  reflected.refresh();
}

void MessageListWidget::scheduleRefresh() {
  auto &ui = reflected.wrapped_object();
  if (ui.refreshPending)
    return;
  ui.refreshPending = true;
  QTimer::singleShot(16, this, [this] {
    if (reflected.wrapped_object().refreshPending)
      reflected.refresh();
  });
}

void MessageListWidget::refresh() { reflected.refresh(); }

} // namespace lyra::desktop

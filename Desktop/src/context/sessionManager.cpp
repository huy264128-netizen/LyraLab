#include "sessionManager.hpp"
#include "agent/types/providerTypes.hpp"
#include "session/session.hpp"
#include <QFileInfo>
#include <algorithm>
#include <stdexcept>

namespace lyra::desktop {

ChatSession::ChatSession(std::unique_ptr<session> value)
    : runtime(std::move(value)) {}
ChatSession::~ChatSession() = default;

QUuid SessionManagerImpl::createSession() {
  return addSession(std::make_unique<session>(global, chatTools()));
}

QUuid SessionManagerImpl::addSession(std::unique_ptr<session> &&value) {
  if (!value || &value->global() != &global)
    throw std::invalid_argument("Invalid session context");
  const auto id = value->sessionId();
  auto [it, inserted] = chats.try_emplace(id, std::move(value));
  if (!inserted)
    throw std::invalid_argument("Duplicate session ID");
  auto &chat = it->second;
  ids.append(id);
  auto &agent = chat.runtime->mainAgent().notifications();
  // Coalesce deltas across all views. Only committed history goes to the model.
  chat.streamRefresh.setSingleShot(true);
  chat.streamRefresh.setInterval(40);
  QObject::connect(&chat.streamRefresh, &QTimer::timeout, &events,
                   [this, id] { emit events.messagesChanged(id); });
  QObject::connect(&agent, &AgentNotifications::textDelta, &events,
                   [&chat](const std::string &text) {
                     if (chat.partialId.isNull())
                       chat.partialId = QUuid::createUuid();
                     chat.partialReply += QString::fromUtf8(text);
                     if (!chat.streamRefresh.isActive())
                       chat.streamRefresh.start();
                   });
  auto refreshHistory = [this, id, &chat] {
    chat.streamRefresh.stop();
    chat.partialReply.clear();
    chat.partialId = {};
    emit events.messagesChanged(id);
  };
  QObject::connect(&agent, &AgentNotifications::historyChanged, &events,
                   refreshHistory);
  QObject::connect(&agent, &AgentNotifications::failed, &events,
                   [this, id, &chat, refreshHistory](const LLMError &error) {
                     chat.error = error.message.empty()
                                      ? QObject::tr("Model request failed.")
                                      : QString::fromUtf8(error.message);
                     refreshHistory();
                     emit events.runChanged(id);
                   });
  QObject::connect(&agent, &AgentNotifications::canceled, &events,
                   refreshHistory);
  auto refreshRun = [this, id] {
    emit events.runChanged(id);
    emit events.catalogChanged();
  };
  QObject::connect(&agent, &AgentNotifications::stateChanged, &events,
                   refreshRun);
  QObject::connect(&agent, &AgentNotifications::asyncTasksChanged, &events,
                   refreshRun);
  emit events.catalogChanged();
  return id;
}

const ChatSession *SessionManagerImpl::find(QUuid id) const {
  const auto it = chats.find(id);
  return it == chats.end() ? nullptr : &it->second;
}

session &SessionManagerImpl::runtime(QUuid id) { return *chats.at(id).runtime; }

SessionStatus SessionManagerImpl::status(QUuid id) const {
  const auto *chat = find(id);
  if (!chat)
    return SessionStatus::Idle;
  const auto &agent = chat->runtime->mainAgent();
  const bool busy =
      agent.state() != AgentStateKind::Idle || agent.activeToolCount() != 0;
  return busy ? SessionStatus::Processing : SessionStatus::Idle;
}

DisplayMessageList SessionManagerImpl::displayMessages(QUuid id) const {
  const auto &chat = chats.at(id);
  auto messages = toDisplayMessageList(
      chat.runtime->mainAgent().historyView().storedInput());
  for (const auto &entry : chat.localMessages)
    messages.insert(std::min(entry.position, messages.size()), entry.message);
  if (!chat.partialReply.isEmpty())
    messages.append(
        DisplayMessage{Role::Assistant, {{chat.partialReply}}, chat.partialId});
  return messages;
}

void SessionManagerImpl::setDraft(QUuid id, QString text, QStringList files) {
  auto &chat = chats.at(id);
  if (chat.draft == text && chat.files == files)
    return;
  chat.draft = std::move(text);
  chat.files = std::move(files);
  emit events.draftChanged(id);
}

const ModelSpec *SessionManagerImpl::chatModel(QUuid id) const {
  const auto &current = chats.at(id).runtime->mainAgent().model();
  return current ? &*current : nullptr;
}

bool SessionManagerImpl::selectModel(QUuid id,
                                     std::optional<ChatModel> selection) {
  auto &chat = chats.at(id);
  auto &agent = chat.runtime->mainAgent();
  if (agent.state() != AgentStateKind::Idle || agent.resumePending())
    return false;
  if (selection) {
    if (selection->provider.get() != &selection->spec.Provider ||
        selection->provider->shouldDelete || selection->spec.id.empty() ||
        selection->spec.providerId.empty())
      return false;
    agent.setModel(std::move(selection->spec));
    chat.provider = std::move(selection->provider);
  } else {
    agent.clearModel();
    chat.provider.reset();
  }
  chat.error.clear();
  emit events.modelChanged(id);
  return true;
}

bool SessionManagerImpl::canSend(QUuid id) const {
  const auto &chat = chats.at(id);
  const auto &agent = chat.runtime->mainAgent();
  if (agent.state() != AgentStateKind::Idle &&
      agent.state() != AgentStateKind::Yielding)
    return false;
  if (!chat.files.isEmpty())
    return !agent.model();
  return !chat.draft.trimmed().isEmpty();
}

bool SessionManagerImpl::send(QUuid id) {
  if (!canSend(id))
    return false;
  auto &chat = chats.at(id);
  auto &agent = chat.runtime->mainAgent();
  const auto historySize = agent.historyView().storedInput().messages.size();
  if (agent.model()) {
    try {
      if (!agent.submit(AgentInput{
              {Role::User, {{chat.draft.toUtf8().toStdString()}}}, {}}))
        return false;
    } catch (const std::exception &error) {
      chat.error = QString::fromUtf8(error.what());
      emit events.runChanged(id);
      return false;
    }
  } else {
    DisplayMessage message{Role::User, {}};
    if (!chat.draft.trimmed().isEmpty())
      message.items.append(DisplayMessageItem{chat.draft});
    for (const auto &path : chat.files)
      message.items.append(DisplayMessageItem{
          DisplayRemoteResource{QFileInfo(path).fileName(), {}, path}});
    const auto position = chat.localMessages.size() + qsizetype(historySize);
    chat.localMessages.append({position, std::move(message)});
  }
  // Page discovery exposes titles across sessions. Keep local text private.
  if (historySize == 0)
    chat.title = agent.model()
                     ? chat.draft.simplified().left(48)
                     : QObject::tr("Local chat · %1")
                           .arg(id.toString(QUuid::WithoutBraces).left(6));
  chat.error.clear();
  chat.draft.clear();
  chat.files.clear();
  emit events.draftChanged(id);
  emit events.messagesChanged(id);
  emit events.catalogChanged();
  return true;
}

} // namespace lyra::desktop

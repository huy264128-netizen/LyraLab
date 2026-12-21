#pragma once

#include "agent/types/displayMessage.hpp"
#include "agent/types/modelTypes.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <QTimer>
#include <map>
#include <memory>
#include <optional>

namespace lyra {
struct GlobalContext;
class session;
} // namespace lyra

namespace lyra::desktop {

struct ChatModel {
  std::shared_ptr<Provider> provider;
  ModelSpec spec;
};

enum class SessionStatus { Idle, Processing };

struct ChatSession {
  explicit ChatSession(std::unique_ptr<session> value);
  ~ChatSession();

  // ModelSpec borrows the provider. Destroy the Agent before its provider.
  std::shared_ptr<Provider> provider;
  std::unique_ptr<session> runtime;
  QString title = QObject::tr("New chat");
  // Local-only messages stay at their original position outside model history.
  struct LocalMessage {
    qsizetype position;
    DisplayMessage message;
  };
  QList<LocalMessage> localMessages;
  QString error;
  QString partialReply;
  QUuid partialId;
  QTimer streamRefresh;
  QString draft;
  QStringList files;
};

class SessionEvents final : public QObject {
  Q_OBJECT
signals:
  void catalogChanged();
  void draftChanged(QUuid id);
  void messagesChanged(QUuid id);
  void modelChanged(QUuid id);
  void runChanged(QUuid id);
};

// GlobalContext owns this catalog. It never holds pages or windows.
class SessionManagerImpl {
public:
  explicit SessionManagerImpl(GlobalContext &global) : global(global) {}

  GlobalContext &context() const { return global; }
  QUuid createSession();
  QUuid addSession(std::unique_ptr<session> &&value);
  const ChatSession *find(QUuid id) const;
  session &runtime(QUuid id);
  const QList<QUuid> &sessionIds() const { return ids; }
  SessionEvents &notifications() { return events; }
  SessionStatus status(QUuid id) const;
  DisplayMessageList displayMessages(QUuid id) const;
  void setDraft(QUuid id, QString text, QStringList files);
  const ModelSpec *chatModel(QUuid id) const;
  bool selectModel(QUuid id, std::optional<ChatModel> selection);
  bool canSend(QUuid id) const;
  bool send(QUuid id);

private:
  GlobalContext &global;
  std::map<QUuid, ChatSession> chats;
  QList<QUuid> ids;
  SessionEvents events;
};

using SessionManager = maotl::reflectable<SessionManagerImpl>;

} // namespace lyra::desktop

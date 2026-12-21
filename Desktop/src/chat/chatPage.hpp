#pragma once

#include "context/sessionManager.hpp"
#include "page/page.hpp"
#include <MaoTL/dynamic_reflection/reflectable.hpp>

class QHBoxLayout;
class QLabel;
class QPlainTextEdit;
class QScrollArea;
class QToolButton;
class QVBoxLayout;

namespace lyra::desktop {

class ChatPage;
class MessageListWidget;
class ModelPicker;

struct ChatElements {
  ChatPage *page = nullptr;
  QVBoxLayout *column = nullptr;
  QLabel *welcome = nullptr;
  QLabel *local = nullptr;
  QLabel *notice = nullptr;
  QToolButton *attach = nullptr;
  MessageListWidget *list = nullptr;
  DisplayMessageList messages;
  QPlainTextEdit *input = nullptr;
  QScrollArea *attachments = nullptr;
  QHBoxLayout *files = nullptr;
  QStringList filePaths;
  QToolButton *send = nullptr;
  QToolButton *tools = nullptr;
  QToolButton *model = nullptr;
  std::optional<ChatModel> pendingModel;
  Qt::KeyboardModifiers sendModifiers = Qt::NoModifier;
  bool composing = false;
  SessionManager *sessions = nullptr;
  QUuid id;
  bool syncing = false;

  bool bindSession(QUuid value);
  void syncDraft();
  void syncModel();
  void syncRun();
  void chooseModel();
  void onModelSelected(ModelPicker *picker);
  void syncMessages();
  void onDraftChanged();
  void resizeInput();
  void chooseFiles();
  void addFiles(const QStringList &paths);
  void removeFile(QToolButton *file);
  void insertCode();
  void insertQuote();
  void updateSendShortcut();
  void onSend();
};

using ReflectedChatElements = maotl::reflectable<ChatElements>;

class ChatPage final : public TypedPage<PageType::Chat> {
  Q_OBJECT
public:
  explicit ChatPage(SessionManager &sessions, QWidget *parent = nullptr);
  bool bindSession(QUuid id) { return reflected.bindSession(id); }
  QUuid sessionId() const { return reflected.wrapped_object().id; }
  bool usesCatalog(const SessionManager &sessions) const {
    return reflected.wrapped_object().sessions == &sessions;
  }

signals:
  void bindingChanged();

private:
  friend struct ChatElements;
  void showEvent(QShowEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;
  ReflectedChatElements reflected{};
};

} // namespace lyra::desktop

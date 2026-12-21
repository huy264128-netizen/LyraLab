#include "chatPage.hpp"
#include "chat/modelPicker.hpp"
#include "gui/messageListWidget.hpp"
#include "window/layout.hpp"
#include "window/preferences.hpp"

#include <QAbstractTextDocumentLayout>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QTextDocumentFragment>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <algorithm>

namespace lyra::desktop {

bool ChatElements::bindSession(QUuid value) {
  if (!sessions->find(value))
    return false;
  if (id != value) {
    id = value;
    composing = false;
    pendingModel.reset();
    page->reflected.syncModel();
    page->reflected.syncDraft();
    input->document()->clearUndoRedoStacks();
    page->reflected.syncMessages();
    emit page->bindingChanged();
  }
  page->setFocus();
  return true;
}

namespace {
const ModelSpec *currentModel(const ChatElements &ui) {
  if (ui.id.isNull())
    return ui.pendingModel ? &ui.pendingModel->spec : nullptr;
  return ui.sessions->chatModel(ui.id);
}
} // namespace

void ChatElements::syncModel() {
  const auto *current = currentModel(*this);
  const auto label =
      current ? QString::fromUtf8(current->id) : ChatPage::tr("Model");
  const auto width =
      std::clamp(page->width() - (page->width() < 430 ? 278 : 330), 40, 200);
  model->setText(model->fontMetrics()
                     .elidedText(label, Qt::ElideMiddle, width)
                     .replace('&', "&&") +
                 QStringLiteral("  ▾"));
  model->setToolTip(current
                        ? QString::fromUtf8(current->providerId) + " · " + label
                        : ChatPage::tr("Choose a model for this chat"));
  model->setAccessibleName(ChatPage::tr("Choose model: %1").arg(label));
  local->setVisible(!current);
  attach->setEnabled(!current);
  attach->setToolTip(
      current ? ChatPage::tr("Attachments are available in local mode only.")
              : ChatPage::tr("Attach files"));
  page->reflected.syncRun();
}

void ChatElements::syncRun() {
  const auto *chat = sessions->find(id);
  send->setEnabled(chat && sessions->canSend(id));
  QString message;
  if (chat) {
    message = chat->error;
    if (currentModel(*this) && !chat->files.isEmpty())
      message = ChatPage::tr("Remove attachments to send text to the model.");
    else if (message.isEmpty() &&
             sessions->status(id) == SessionStatus::Processing)
      message = ChatPage::tr("Processing…");
  }
  notice->setText(message);
  notice->setVisible(!message.isEmpty());
}

void ChatElements::chooseModel() {
  auto *picker =
      new ModelPicker(sessions->context(), currentModel(*this), page);
  picker->setAttribute(Qt::WA_DeleteOnClose);
  QObject::connect(picker, &QDialog::accepted, page,
                   [this, picker, original = id] {
                     if (id == original)
                       page->reflected.onModelSelected(picker);
                   });
  picker->open();
}

void ChatElements::onModelSelected(ModelPicker *picker) {
  const auto &choice = picker->selection();
  if (id.isNull()) {
    pendingModel.reset();
    if (choice)
      pendingModel.emplace(*choice);
    page->reflected.syncModel();
  } else if (!sessions->selectModel(id, choice)) {
    QToolTip::showText(
        model->mapToGlobal(model->rect().bottomLeft()),
        ChatPage::tr("Finish the current run before changing models."), model);
  }
}

void ChatElements::syncDraft() {
  const auto *chat = sessions->find(id);
  if (!chat)
    return;
  QScopedValueRollback guard(syncing, true);
  if (input->toPlainText() != chat->draft)
    input->setPlainText(chat->draft);
  if (filePaths != chat->files) {
    filePaths.clear();
    while (files->count()) {
      auto *item = files->takeAt(0);
      delete item->widget();
      delete item;
    }
    page->reflected.addFiles(chat->files);
  }
  page->reflected.syncRun();
}

void ChatElements::syncMessages() {
  const auto *chat = sessions->find(id);
  if (!chat)
    return;
  messages = sessions->displayMessages(id);
  const bool empty = messages.isEmpty();
  welcome->setVisible(empty);
  column->setStretch(0, empty ? 1 : 0);
  column->setStretch(column->count() - 1, empty ? 1 : 0);
  list->setVisible(!empty);
  list->refresh();
  page->setWindowTitle(chat->title);
  QTimer::singleShot(0, list, [bar = list->verticalScrollBar()] {
    bar->setValue(bar->maximum());
  });
}

void ChatElements::onDraftChanged() {
  if (syncing)
    return;
  auto text = input->toPlainText();
  const bool ready = !filePaths.isEmpty() || !text.trimmed().isEmpty();

  if (id.isNull()) {
    if (!ready)
      return;
    id = sessions->createSession();
    if (pendingModel) {
      sessions->selectModel(id, std::move(pendingModel));
      pendingModel.reset();
    }
    emit page->bindingChanged();
  }
  sessions->setDraft(id, std::move(text), filePaths);
}

void ChatElements::resizeInput() {
  // QPlainTextDocumentLayout counts visual lines, including soft wraps.
  const auto lines = std::clamp(input->document()->lineCount(), 2, 8);
  const auto lineHeight = qCeil(QFontMetricsF(input->font()).lineSpacing());
  input->setFixedHeight(lines * lineHeight +
                        2 * qCeil(input->document()->documentMargin()) + 6);
}

void ChatElements::chooseFiles() {
  auto *dialog = new QFileDialog(page, QObject::tr("Attach files"));
  dialog->setFileMode(QFileDialog::ExistingFiles);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  QObject::connect(dialog, &QFileDialog::filesSelected, page,
                   [this, original = id](const QStringList &paths) {
                     if (id == original)
                       page->reflected.addFiles(paths);
                   });
  dialog->open();
}

void ChatElements::addFiles(const QStringList &paths) {
  for (const auto &path : paths) {
    if (path.isEmpty() || filePaths.contains(path))
      continue;
    const auto name = QFileInfo(path).fileName();
    auto *file = new QToolButton(attachments->widget());
    filePaths.append(path);
    file->setObjectName("attachment");
    file->setText(file->fontMetrics()
                      .elidedText(name, Qt::ElideMiddle, 160)
                      .replace('&', "&&"));
    file->setIcon(symbolIcon(Symbol::Close));
    file->setIconSize({14, 14});
    file->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    file->setAccessibleName(QObject::tr("Remove %1").arg(name));
    file->setToolTip(path);
    file->setCursor(Qt::PointingHandCursor);
    files->addWidget(file);
    QObject::connect(file, &QToolButton::clicked, page,
                     [this, file] { page->reflected.removeFile(file); });
  }
  attachments->setVisible(files->count() > 0);
  if (!syncing) {
    page->reflected.onDraftChanged();
    input->setFocus();
  }
}

void ChatElements::removeFile(QToolButton *file) {
  const auto index = files->indexOf(file);
  if (index < 0)
    return;
  filePaths.removeAt(index);
  files->removeWidget(file);
  file->hide();
  file->deleteLater();
  attachments->setVisible(files->count() > 0);
  page->reflected.onDraftChanged();
  input->setFocus();
}

void ChatElements::insertCode() {
  auto cursor = input->textCursor();
  const QString selected = cursor.selection().toPlainText();
  cursor.insertText("```\n" + selected + "\n```");
  if (selected.isEmpty())
    cursor.movePosition(QTextCursor::PreviousBlock);
  input->setTextCursor(cursor);
  input->setFocus();
}

void ChatElements::insertQuote() {
  auto cursor = input->textCursor();
  cursor.insertText("> " +
                    cursor.selection().toPlainText().replace("\n", "\n> "));
  input->setFocus();
}

void ChatElements::updateSendShortcut() {
  const bool ctrl = preferences().ctrlEnterToSend();
  sendModifiers = ctrl ? Qt::ControlModifier : Qt::NoModifier;
  send->setToolTip(ctrl
                       ? ChatPage::tr("Send (Ctrl+Enter) · New line (Enter)")
                       : ChatPage::tr("Send (Enter) · New line (Shift+Enter)"));
}

void ChatElements::onSend() {
  if (!id.isNull())
    sessions->send(id);
  input->setFocus();
}

ChatPage::ChatPage(SessionManager &sessions, QWidget *parent)
    : TypedPage(parent) {
  setWindowTitle(tr("New chat"));
  auto &ui = reflected.wrapped_object();
  ui.page = this;
  ui.sessions = &sessions;
  auto &events = sessions.notifications();
  connect(&events, &SessionEvents::modelChanged, this, [this](QUuid id) {
    if (id == sessionId())
      reflected.syncModel();
  });
  connect(&events, &SessionEvents::runChanged, this, [this](QUuid id) {
    if (id == sessionId())
      reflected.syncRun();
  });
  connect(&events, &SessionEvents::draftChanged, this, [this](QUuid id) {
    if (id == sessionId())
      reflected.syncDraft();
  });
  connect(&events, &SessionEvents::messagesChanged, this, [this](QUuid id) {
    if (id == sessionId())
      reflected.syncMessages();
  });
  auto *outer = new QHBoxLayout(this);
  outer->setContentsMargins(16, 12, 16, 20);
  auto *body = new QWidget(this);
  body->setMaximumWidth(760);
  outer->addWidget(body);
  ui.column = new QVBoxLayout(body);
  ui.column->setContentsMargins(0, 0, 0, 0);
  ui.column->setSpacing(16);
  ui.column->addStretch(1);
  ui.welcome = new QLabel(tr("What are you working on?"), body);
  ui.welcome->setAlignment(Qt::AlignCenter);
  ui.welcome->setWordWrap(true);
  ui.welcome->setStyleSheet(
      "font-size: 24px; font-weight: 600; padding-bottom: 6px;");
  ui.column->addWidget(ui.welcome);
  ui.list = new MessageListWidget(body);
  ui.list->setMessages(&ui.messages);
  ui.list->hide();
  ui.column->addWidget(ui.list, 1);

  ui.notice = new QLabel(body);
  ui.notice->setObjectName("chatNotice");
  ui.notice->setTextFormat(Qt::PlainText);
  ui.notice->setWordWrap(true);
  ui.notice->setTextInteractionFlags(Qt::TextSelectableByMouse);
  ui.notice->hide();
  ui.column->addWidget(ui.notice);

  auto *composer = new QFrame(body);
  composer->setObjectName("composer");
  composer->setStyleSheet(R"(
    QFrame#composer { background: palette(base); border: 1px solid palette(mid);
      border-radius: 20px; }
    QPlainTextEdit, QScrollArea, QWidget#fileStrip { background: transparent; border: none; }
    QPlainTextEdit { font-size: 15px; padding: 0 4px; }
    QToolButton { border: none; background: transparent; border-radius: 14px; padding: 6px; }
    QToolButton:hover, QToolButton:focus, QToolButton:pressed { background: palette(alternate-base); }
    QToolButton#tools::menu-indicator { subcontrol-position: right center;
      subcontrol-origin: padding; right: 6px; }
    QWidget#fileStrip QToolButton { background: palette(alternate-base); }
    QWidget#fileStrip QToolButton:hover { background: palette(midlight); }
    QToolButton#chooseModel { background: palette(alternate-base); font-weight: 600; padding: 0 9px; }
    QToolButton#chooseModel:hover, QToolButton#chooseModel:focus { background: #eef1ff; color: #394fbf; }
    QToolButton#send { background: palette(text); border-radius: 17px; }
    QToolButton#send:disabled { background: palette(midlight); }
    QToolButton#send:hover, QToolButton#send:focus { border: 2px solid #7487ec; }
    QLabel { color: palette(placeholder-text); padding-right: 6px; }
  )");
  ui.column->addWidget(composer);
  ui.column->addStretch(1);
  auto *box = new QVBoxLayout(composer);
  box->setContentsMargins(11, 12, 11, 10);
  box->setSpacing(8);

  ui.attachments = new QScrollArea(composer);
  ui.attachments->setWidgetResizable(true);
  ui.attachments->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  const int stripHeight = fontMetrics().height() + 16;
  ui.attachments->setFixedHeight(stripHeight);
  connect(ui.attachments->horizontalScrollBar(), &QScrollBar::rangeChanged,
          this, [area = ui.attachments, stripHeight](int min, int max) {
            const int extra =
                max > min ? area->horizontalScrollBar()->sizeHint().height()
                          : 0;
            area->setFixedHeight(stripHeight + extra);
          });
  auto *strip = new QWidget;
  strip->setObjectName("fileStrip");
  ui.files = new QHBoxLayout(strip);
  ui.files->setAlignment(Qt::AlignLeft);
  ui.files->setContentsMargins(4, 0, 4, 0);
  ui.files->setSizeConstraint(QLayout::SetMinAndMaxSize);
  ui.attachments->setWidget(strip);
  ui.attachments->hide();
  box->addWidget(ui.attachments);

  ui.input = new QPlainTextEdit(composer);
  ui.input->setObjectName("chatInput");
  ui.input->setPlaceholderText(tr("Ask anything"));
  ui.input->setAccessibleName(tr("Message"));
  ui.input->setTabChangesFocus(true);
  ui.input->ensurePolished();
  ui.input->installEventFilter(this);
  box->addWidget(ui.input);
  setFocusProxy(ui.input);

  auto *row = new QHBoxLayout;
  row->setSpacing(4);
  box->addLayout(row);
  auto button = [composer, row](const QString &name, Symbol symbol,
                                const QString &label) {
    auto *item = new QToolButton(composer);
    item->setObjectName(name);
    item->setIcon(symbolIcon(symbol));
    item->setIconSize({20, 20});
    item->setFixedSize(34, 34);
    item->setAccessibleName(label);
    item->setToolTip(label);
    item->setCursor(Qt::PointingHandCursor);
    row->addWidget(item);
    return item;
  };
  auto *attach = ui.attach = button("attach", Symbol::Add, tr("Attach files"));
  auto *tools = ui.tools = button("tools", Symbol::Tools, tr("Tools"));
  tools->setText(tr("Tools"));
  tools->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  tools->setFixedWidth(tools->sizeHint().width() + 12);
  tools->setPopupMode(QToolButton::InstantPopup);
  auto *menu = new QMenu(tools);
  tools->setMenu(menu);
  menu->addAction(tr("Insert code block"), this,
                  [this] { reflected.insertCode(); });
  menu->addAction(tr("Quote text"), this, [this] { reflected.insertQuote(); });
  row->addStretch();
  auto *local = ui.local = new QLabel(tr("Local only"), composer);
  local->setToolTip(
      tr("Select a model to chat. Local messages will not be sent."));
  row->addWidget(local);
  ui.model = new QToolButton(composer);
  ui.model->setObjectName("chooseModel");
  ui.model->setCursor(Qt::PointingHandCursor);
  ui.model->setFixedHeight(34);
  row->addWidget(ui.model);
  connect(ui.model, &QToolButton::clicked, this,
          [this] { reflected.chooseModel(); });
  ui.send = button("send", Symbol::Send, tr("Send"));
  reflected.syncModel();
  connect(&preferences(), &Preferences::changed, this,
          [this] { reflected.updateSendShortcut(); });
  reflected.updateSendShortcut();

  connect(attach, &QToolButton::clicked, this,
          [this] { reflected.chooseFiles(); });
  connect(ui.send, &QToolButton::clicked, this, [this] { reflected.onSend(); });
  connect(ui.input, &QPlainTextEdit::textChanged, this,
          [this] { reflected.onDraftChanged(); });
  connect(ui.input->document()->documentLayout(),
          &QAbstractTextDocumentLayout::documentSizeChanged, this,
          [this] { reflected.resizeInput(); });
  reflected.resizeInput();
  reflected.onDraftChanged();
}

void ChatPage::resizeEvent(QResizeEvent *event) {
  TypedPage::resizeEvent(event);
  auto &ui = reflected.wrapped_object();
  const bool compact = width() < 430;
  ui.tools->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly
                                       : Qt::ToolButtonTextBesideIcon);
  ui.tools->setFixedWidth(compact ? 40 : ui.tools->sizeHint().width() + 12);
  reflected.syncModel();
}

void ChatPage::showEvent(QShowEvent *event) {
  TypedPage::showEvent(event);
  setFocus(Qt::OtherFocusReason);
}

bool ChatPage::eventFilter(QObject *watched, QEvent *event) {
  auto &ui = reflected.wrapped_object();
  if (watched == ui.input) {
    if (event->type() == QEvent::InputMethod)
      ui.composing =
          !static_cast<QInputMethodEvent *>(event)->preeditString().isEmpty();
    if (event->type() == QEvent::FocusOut)
      ui.composing = false;
    if (event->type() == QEvent::KeyPress && !ui.composing) {
      auto *key = static_cast<QKeyEvent *>(event);
      if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
          (key->modifiers() & ~Qt::KeypadModifier) == ui.sendModifiers) {
        if (!key->isAutoRepeat())
          ui.send->click();
        return true;
      }
    }
  }
  return TypedPage::eventFilter(watched, event);
}

} // namespace lyra::desktop

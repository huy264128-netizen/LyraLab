#include "agent/types/providerTypes.hpp"
#include "chat/chatPage.hpp"
#include "chat/chatWindow.hpp"
#include "chat/modelPicker.hpp"
#include "session/session.hpp"
#include "windowSettings.hpp"
#include <QApplication>
#include <QComboBox>
#include <QFileDialog>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPromise>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QThread>
#include <QToolButton>
#include <algorithm>

using namespace lyra::desktop;

namespace {
struct PendingProvider final : Provider {
  PendingProvider() {
    generate = [](const Provider &self, const ModelSpec &,
                  const LLMRequest &request, lyra::GlobalContext &) {
      return static_cast<const PendingProvider &>(self).onGenerate(request);
    };
  }

  mutable QPromise<LLMOutput> pending;
  QFuture<LLMOutput> onGenerate(const LLMRequest &) const {
    pending.start();
    return pending.future();
  }
};

bool waitFor(auto predicate) {
  QElapsedTimer timer;
  timer.start();
  while (!predicate() && timer.elapsed() < 3000) {
    QApplication::processEvents();
    QThread::msleep(5);
  }
  return predicate();
}

class ChatStream final : public LLMStream {
public:
  using LLMStream::LLMStream;
  void start() override {}
  void cancel() override { emit canceled(); }
  void appendInput(LLMInputItem) override {}
  void finishInput() override {}
};

struct ChatProvider final : Provider {
  ChatProvider() {
    generate_stream = [](const Provider &self, const ModelSpec &,
                         const LLMRequest &request, QObject *parent,
                         lyra::GlobalContext &) -> LLMStream * {
      auto &test = static_cast<const ChatProvider &>(self);
      test.requests.push_back(request);
      test.stream = new ChatStream(parent);
      return test.stream;
    };
  }

  bool hasTool(const std::string &name) const {
    return std::ranges::find(requests.back().tools, name,
                             &ToolDefinition::name) !=
           requests.back().tools.end();
  }
  bool invoke(std::string name, std::string args) {
    const auto round = requests.size();
    emit stream->finished(
        LLMOutput{.toolCalls = {{std::to_string(round), name, std::move(args)}},
                  .finishReason = FinishReason::ToolCall});
    if (!waitFor([&] { return requests.size() == round + 1; }))
      return false;
    const auto &message = requests.back().input.messages.back();
    const auto *result = std::get_if<ToolResult>(&message.items.front().data);
    return result && !result->isError && result->name == name;
  }
  mutable std::vector<LLMRequest> requests;
  mutable ChatStream *stream = nullptr;
};

int checkAgentChat(const QString &path) {
  lyra::GlobalContext global{ResourceManager{path}};
  auto &sessions = global.sessions;
  auto &windows = global.windows;
  const auto window = windows.addWindow(std::make_unique<ChatWindow>(global));
  auto *page =
      qobject_cast<ChatPage *>(windows.findWindow(window)->currentPage());
  auto *input = page->findChild<QPlainTextEdit *>("chatInput");
  auto *send = page->findChild<QToolButton *>("send");
  input->setPlainText("private note");
  send->click();
  if (page->pageTitle().contains("private note"))
    return 62;
  const auto id = page->sessionId();
  auto provider = std::make_shared<ChatProvider>();
  ModelSpec model{"test", QStringLiteral("Test"), *provider};
  model.providerId = "mock";
  model.capabilities.streaming = model.capabilities.tools = true;
  if (!sessions.selectModel(id, ChatModel{provider, model}))
    return 50;
  sessions.setDraft(id, QStringLiteral("查看页面"), QStringList{"private.txt"});
  send->click();
  if (send->isEnabled() || !provider->requests.empty() ||
      sessions.find(id)->files.isEmpty())
    return 51;
  sessions.setDraft(id, QStringLiteral("查看页面"), QStringList{});
  send->click();
  if (provider->requests.size() != 1 || !input->toPlainText().isEmpty() ||
      sessions.status(id) != SessionStatus::Processing ||
      !provider->hasTool("get_page_infos") || !provider->hasTool("get_page") ||
      provider->hasTool("page_close"))
    return 52;
  const auto &messages = provider->requests.front().input.messages;
  if (messages.size() != 1 || messages.front().role != Role::User ||
      std::get<std::string>(messages.front().items.front().data) != "查看页面")
    return 53;
  input->setPlainText("next");
  send->click();
  if (send->isEnabled() || input->toPlainText() != "next" ||
      !provider->invoke("get_page_infos", "{}"))
    return 54;
  const auto &result = std::get<ToolResult>(
      provider->requests.back().input.messages.back().items.front().data);
  const auto pages =
      QJsonDocument::fromJson(QByteArray::fromStdString(std::get<std::string>(
                                  result.content.front().data)))
          .object()["pages"]
          .toArray();
  if (pages.size() != 1 || windows.holder(page->pageId()))
    return 55;
  const auto pageId = pages.first().toObject()["page_id"].toInteger();
  const auto args =
      QJsonDocument(QJsonObject{{"page_id", pageId}}).toJson().toStdString();
  if (!provider->invoke("get_page", args) ||
      windows.holder(page->pageId()) != &sessions.runtime(id).mainAgent() ||
      !provider->hasTool("page_release") ||
      !provider->invoke("page_release", args) ||
      windows.holder(page->pageId()) || provider->hasTool("page_close"))
    return 56;
  emit provider->stream->textDelta("完成");
  if (!waitFor([&] {
        return page->findChild<QWidget *>("assistantMessage") != nullptr;
      }))
    return 57;
  emit provider->stream->finished(
      LLMOutput{.text = "完成。", .finishReason = FinishReason::Completed});
  if (!waitFor([&] { return send->isEnabled(); }))
    return 58;
  const auto display = sessions.displayMessages(id);
  if (display.size() != 9 ||
      std::get<QString>(display.first().items.first().data) != "private note" ||
      std::get<QString>(display.last().items.first().data) != "完成。" ||
      input->toPlainText() != "next")
    return 59;
  send->click();
  if (provider->requests.size() != 5)
    return 60;
  emit provider->stream->failed(LLMError{LLMErrorCode::Network, "offline"});
  auto *notice = page->findChild<QLabel *>("chatNotice");
  if (!waitFor([&] { return notice->text() == "offline"; }) ||
      sessions.status(id) != SessionStatus::Idle)
    return 61;
  return 0;
}

int checkModelChoice(const QString &path) {
  lyra::GlobalContext global{ResourceManager{path}};
  auto &catalog = global.sessions;
  ChatPage page(catalog);
  page.show();
  QApplication::processEvents();
  auto *button = page.findChild<QToolButton *>("chooseModel");
  if (!button || !button->isVisible())
    return 40;
  button->click();
  auto *picker = page.findChild<ModelPicker *>();
  if (!picker)
    return 41;
  picker->findChild<QComboBox *>("modelProvider")->setCurrentIndex(1);
  picker->findChild<QComboBox *>("modelId")->setEditText("custom-gemini");
  picker->findChild<QPushButton *>("applyModel")->click();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  if (!catalog.sessionIds().isEmpty() ||
      !button->toolTip().contains("custom-gemini"))
    return 42;
  auto *input = page.findChild<QPlainTextEdit *>("chatInput");
  input->setPlainText("my draft");
  const auto first = page.sessionId();
  const auto &selected = catalog.runtime(first).mainAgent().model();
  if (!selected || selected->id != "custom-gemini" ||
      selected->providerId != "gemini" ||
      selected->Provider.protocol != "gemini")
    return 43;
  ChatPage other(catalog);
  auto *secondButton = other.findChild<QToolButton *>("chooseModel");
  if (!other.bindSession(first) || secondButton->toolTip() != button->toolTip())
    return 44;
  const auto second = catalog.createSession();
  if (!page.bindSession(second) ||
      button->toolTip() == secondButton->toolTip() || catalog.chatModel(second))
    return 45;
  page.bindSession(first);
  button->click();
  picker = page.findChild<ModelPicker *>();
  if (!picker || picker->findChild<QComboBox *>("modelId")->currentText() !=
                     "custom-gemini")
    return 46;
  picker->findChild<QPushButton *>("clearModel")->click();
  if (catalog.chatModel(first) ||
      button->toolTip() != secondButton->toolTip() ||
      secondButton->toolTip().contains("custom-gemini") ||
      input->toPlainText() != "my draft")
    return 47;

  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  qputenv("LYRALAB_PROVIDER", "deepseek");
  qputenv("DEEPSEEK_API_KEY", "fixture-only");
  qputenv("LYRALAB_MODEL", "deepseek-flash");
  button->click();
  picker = page.findChild<ModelPicker *>();
  if (!picker || catalog.chatModel(first) ||
      picker->findChild<QComboBox *>("modelId")->currentText() !=
          "deepseek-flash")
    return 64;
  picker->findChild<QPushButton *>("applyModel")->click();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  qunsetenv("LYRALAB_PROVIDER");
  const auto *model = catalog.chatModel(first);
  if (!model || model->providerId != "env-deepseek" ||
      !secondButton->toolTip().contains("deepseek-flash") ||
      input->toPlainText() != "my draft" || catalog.chatModel(second))
    return 63;
  return 0;
}

int checkSessions(const QString &path) {
  PendingProvider provider;
  lyra::GlobalContext global{ResourceManager{path}};
  auto &catalog = global.sessions;
  auto existing = std::make_unique<lyra::session>(global);
  const auto first = existing->sessionId();
  if (catalog.addSession(std::move(existing)) != first || existing)
    return 34;
  auto duplicate =
      std::make_unique<lyra::session>(global, std::vector<lyra::tool>{}, first);
  try {
    catalog.addSession(std::move(duplicate));
    return 35;
  } catch (const std::invalid_argument &) {
    if (!duplicate || catalog.sessionIds().size() != 1)
      return 36;
  }
  auto &agent = catalog.runtime(first).mainAgent();
  agent.setModel(ModelSpec{"test", QStringLiteral("Test"), provider});
  if (!agent.submit(AgentInput{{Role::User, {{std::string("request")}}}, {}}) ||
      catalog.status(first) != SessionStatus::Processing)
    return 17;

  if (catalog.selectModel(first, std::nullopt) || !agent.model())
    return 48;
  QUuid second;
  {
    ChatWindow window(global);
    window.show();
    QApplication::processEvents();
    auto *button = window.findChild<QToolButton *>("sessionMenuButton");
    auto *page = qobject_cast<ChatPage *>(window.currentPage());
    if (!button || !button->isVisible() || !page ||
        !page->sessionId().isNull() || catalog.sessionIds().size() != 1)
      return 18;
    auto *menu = button->menu();
    if (!menu || menu->actions().size() != 3)
      return 19;
    auto *entry = menu->actions().last();
    if (entry->data().toUuid() != first ||
        !entry->text().contains("Processing"))
      return 20;
    menu->popup(button->mapToGlobal(QPoint(0, button->height() + 4)));
    QApplication::processEvents();
    const auto frame = entry->icon().pixmap(18).toImage();
    if (!waitFor([&] { return frame != entry->icon().pixmap(18).toImage(); }))
      return 21;
    menu->hide();
    entry->trigger();
    if (window.currentPage() != page || page->sessionId() != first)
      return 22;
    menu->actions().first()->trigger();
    second = page->sessionId();
    if (second.isNull() || second == first || window.pageIds().size() != 1 ||
        menu->actions().last()->text().contains("Processing"))
      return 23;
    auto *input = page->findChild<QPlainTextEdit *>("chatInput");
    input->setPlainText("Local message");
    page->findChild<QToolButton *>("send")->click();
    catalog.setDraft(second, QStringLiteral("draft"), QStringList{"notes.md"});
    entry->trigger();
    if (!input->toPlainText().isEmpty() || page->sessionId() != first ||
        page->bindSession(QUuid::createUuid()) || page->sessionId() != first)
      return 24;
  }
  // No window or page remains. The same Agent must finish in the context.
  if (&catalog.runtime(first).mainAgent() != &agent ||
      catalog.status(first) != SessionStatus::Processing)
    return 25;
  provider.pending.addResult(
      LLMOutput{.text = "Done", .finishReason = FinishReason::Completed});
  provider.pending.finish();
  if (!waitFor([&] { return catalog.status(first) == SessionStatus::Idle; }) ||
      catalog.displayMessages(first).size() != 2)
    return 28;
  ChatWindow reopened(global);
  reopened.show();
  QApplication::processEvents();
  auto *page = qobject_cast<ChatPage *>(reopened.currentPage());
  auto *menu = reopened.findChild<QMenu *>("sessionMenu");
  if (menu->actions().size() != 4 ||
      menu->actions().at(2)->text().contains("Processing"))
    return 29;
  menu->actions().last()->trigger();
  auto *input = page->findChild<QPlainTextEdit *>("chatInput");
  auto *card = page->findChild<QFrame *>("messageCard");
  if (page->sessionId() != second || input->toPlainText() != "draft" ||
      !page->findChild<QToolButton *>("attachment") || !card ||
      card->findChild<QLabel *>()->text() != "Local message")
    return 30;
  ChatWindow mirror(global);
  auto *other = qobject_cast<ChatPage *>(mirror.currentPage());
  if (!other->bindSession(second))
    return 31;
  input->setPlainText("edited");
  if (other->findChild<QPlainTextEdit *>("chatInput")->toPlainText() !=
      "edited")
    return 32;
  other->findChild<QToolButton *>("send")->click();
  if (!input->toPlainText().isEmpty() ||
      page->findChildren<QFrame *>("messageCard").size() != 2 ||
      !waitFor([&] { return catalog.status(second) == SessionStatus::Idle; }))
    return 33;
  return 0;
}

bool checkTransfer(lyra::GlobalContext &global) {
  auto &windows = global.windows;
  const auto source = windows.addWindow(std::make_unique<ChatWindow>(global));
  const auto target = windows.addWindow(std::make_unique<ChatWindow>(global));
  auto *from = windows.findWindow(source);
  auto *to = windows.findWindow(target);
  auto *page = qobject_cast<ChatPage *>(from->currentPage());
  const auto id = global.sessions.createSession();
  if (!page->bindSession(id))
    return false;
  from->createPage(PageType::Chat);
  const auto pageId = page->pageId();
  if (!windows.movePage(pageId, target) || to->currentPage() != page ||
      page->sessionId() != id || global.sessions.sessionIds().size() != 1)
    return false;
  // Both windows still list the same session, including after closing its page.
  if (!windows.closePage(pageId))
    return false;
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  auto *menu = from->findChild<QMenu *>("sessionMenu");
  menu->actions().last()->trigger();
  return qobject_cast<ChatPage *>(from->currentPage())->sessionId() == id;
}
} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QTemporaryDir root;
  if (!root.isValid())
    return 16;
  isolateWindowSettings(root);
  lyra::GlobalContext global{ResourceManager{root.path()}};
  if (!checkTransfer(global))
    return 27;
  if (auto result = checkAgentChat(root.filePath("agent")))
    return result;
  if (auto result = checkModelChoice(root.filePath("models")))
    return result;
  if (auto result = checkSessions(root.filePath("sessions")))
    return result;
  ChatWindow window(global);
  window.show();
  app.processEvents();
  auto *page = window.currentPage();
  if (!page || page->pageType() != PageType::Chat ||
      window.createPage(PageType::Web))
    return 1;
  auto *input = page->findChild<QPlainTextEdit *>("chatInput");
  auto *send = page->findChild<QToolButton *>("send");
  auto *tools = page->findChild<QToolButton *>("tools");
  auto *attach = page->findChild<QToolButton *>("attach");
  if (!input || !send || !tools || !attach || send->isEnabled() ||
      input->geometry().bottom() >= send->y() || tools->y() != send->y() ||
      tools->x() <= attach->x() || send->x() <= tools->geometry().right())
    return 2;

  if (!input->hasFocus())
    return 14;
  const auto enter = [input](Qt::KeyboardModifiers modifiers) {
    QKeyEvent key(QEvent::KeyPress, Qt::Key_Return, modifiers, "\r");
    QApplication::sendEvent(input, &key);
  };
  input->setPlainText("  \n");
  enter(Qt::NoModifier);
  if (send->isEnabled() || !page->findChildren<QFrame *>("messageCard").empty())
    return 3;

  const int initial = input->height();
  input->setPlainText(QString("Wrap this text ").repeated(300));
  app.processEvents();
  if (input->height() <= initial || input->verticalScrollBar()->maximum() <= 0)
    return 4;
  input->clear();
  input->insertPlainText("Hello");
  enter(Qt::ShiftModifier);
  input->insertPlainText("世界");
  app.processEvents();
  if (!send->isEnabled() ||
      input->toPlainText() != QStringLiteral("Hello\n世界") ||
      input->height() != initial)
    return 5;
  enter(Qt::NoModifier);
  app.processEvents();
  if (global.sessions.status(qobject_cast<ChatPage *>(page)->sessionId()) !=
      SessionStatus::Idle)
    return 26;
  auto *card = page->findChild<QFrame *>("messageCard");
  if (!card ||
      card->findChild<QLabel *>()->text() != QStringLiteral("Hello\n世界") ||
      send->isEnabled() || !input->toPlainText().isEmpty())
    return 6;

  input->setPlainText("draft");
  QInputMethodEvent preedit("ni", {});
  QApplication::sendEvent(input, &preedit);
  enter(Qt::NoModifier);
  QInputMethodEvent end;
  QApplication::sendEvent(input, &end);
  if (page->findChildren<QFrame *>("messageCard").size() != 1)
    return 7;
  input->setPlainText("draft");
  input->selectAll();
  tools->menu()->actions().first()->trigger();
  if (input->toPlainText() != "```\ndraft\n```")
    return 8;
  const auto draft = input->toPlainText();
  if (!window.createPage(PageType::Chat) ||
      !window.currentPage()
           ->findChild<QPlainTextEdit *>()
           ->toPlainText()
           .isEmpty() ||
      !window.activatePage(page->pageId()) || input->toPlainText() != draft)
    return 9;

  input->clear();
  attach->click();
  auto *dialog = page->findChild<QFileDialog *>();
  if (!dialog)
    return 10;
  emit dialog->filesSelected({"notes.md", "notes.md", "main.cpp"});
  dialog->reject();
  app.processEvents();
  auto files = page->findChildren<QToolButton *>("attachment");
  if (files.size() != 2 || !send->isEnabled())
    return 11;
  files.front()->click();
  send->click();
  app.processEvents();
  const auto cards = page->findChildren<QFrame *>("messageCard");
  if (send->isEnabled() || cards.size() != 2 ||
      cards.last()->findChildren<QLabel *>().size() != 1 ||
      !cards.last()->findChild<QLabel *>()->text().contains("main.cpp"))
    return 12;

  window.setWindowLayout(WindowLayout::Mobile);
  window.resize(320, 600);
  app.processEvents();
  if (send->mapTo(page, send->rect().topRight()).x() >= page->width() ||
      !send->isVisible() || tools->y() != send->y())
    return 13;
  for (int i = 0; i < 12; ++i) {
    input->setPlainText(QString::number(i));
    send->click();
    app.processEvents();
  }
  app.processEvents();
  auto *bar =
      page->findChild<QScrollArea *>("messageListWidget")->verticalScrollBar();
  if (!bar->maximum() || bar->value() != bar->maximum())
    return 15;
  return 0;
}

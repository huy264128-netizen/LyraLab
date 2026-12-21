#include "agent.hpp"
#include "dream/recordQueue.hpp"
#include "session/session.hpp"
#include "tool/toolContext.hpp"
#include "tool/toolResultEmitter.hpp"
#include "types/providerTypes.hpp"

#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedValueRollback>
#include <QThread>
#include <QUuid>
#include <algorithm>
#include <stdexcept>
#include <unordered_set>

namespace lyra::desktop {
namespace {

constexpr auto yieldName = "yield";
constexpr auto waitName = "wait";

ToolResult textResult(const ToolCall &call, std::string text,
                      bool error = false) {
  return {call.id, {{std::move(text)}}, error, call.name};
}

std::string jsonText(const QJsonObject &object) {
  return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}

ToolResult statusResult(const ToolCall &call, const char *status) {
  return textResult(call, jsonText({{"status", status}}));
}

LLMError currentError() {
  try {
    throw;
  } catch (const LLMException &error) {
    return error.error();
  } catch (const std::exception &error) {
    return {LLMErrorCode::Unknown, error.what()};
  } catch (...) {
    return {LLMErrorCode::Unknown, "Agent operation failed"};
  }
}

std::vector<ToolCall> orderedCalls(const LLMOutput &output) {
  if (output.items.empty())
    return output.toolCalls;
  std::vector<ToolCall> calls;
  for (const auto &item : output.items) {
    if (const auto *call = std::get_if<ToolCall>(&item))
      calls.push_back(*call);
  }
  return calls;
}

bool isTaskControl(const PendingTool &pending) {
  return pending.call.name == yieldName || pending.call.name == waitName;
}

std::optional<std::string> waitHandle(const ToolCall &call) {
  QJsonParseError error;
  const auto document = QJsonDocument::fromJson(
      QByteArray::fromStdString(call.arguments), &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    return std::nullopt;
  const auto arguments = document.object();
  const auto id = arguments.value("id");
  if (arguments.size() != 1 || !id.isString() || id.toString().isEmpty())
    return std::nullopt;
  return id.toString().toStdString();
}

bool isRunning(const AsyncToolTask &task) {
  return !task.taskId.empty() && !task.result;
}

} // namespace

AgentImpl::AgentImpl(Init init)
    : ownerSession(init.owner), availableTools(std::move(init.tools)) {
  std::unordered_set<std::string> names{yieldName, waitName};
  for (const auto &entry : availableTools) {
    const auto &name = entry.wrapped_object().tool;
    if (name.empty() || !names.insert(name).second)
      throw std::invalid_argument(
          "Duplicate, empty or reserved agent tool name: " + name);
  }
}

Agent &AgentImpl::self() const {
  if (selfWrapper)
    return *selfWrapper;
  for (const auto &candidate : ownerSession.agents()) {
    if (&candidate->wrapped_object() == this)
      return *candidate;
  }
  throw std::logic_error("Agent wrapper is not registered with its session");
}

AgentImpl::~AgentImpl() { retireModel(true); }

PageTypeMask AgentImpl::pageTypeMask() const {
  return run ? run->pageTypes : heldTypes;
}

void AgentImpl::setModel(ModelSpec model) {
  if (!std::holds_alternative<AgentIdle>(machine))
    throw std::logic_error("Cannot change the model during an agent run");
  if (model.Provider.shouldDelete)
    throw std::invalid_argument("Provider is pending deletion");
  providerUse.emplace(model.Provider);
  selectedModel.emplace(std::move(model));
}

void AgentImpl::clearModel() {
  if (state() != AgentStateKind::Idle || pendingResume)
    throw std::logic_error("Cannot clear the model during a run or resume");
  selectedModel.reset();
  providerUse.reset();
}

AgentStateKind AgentImpl::state() const noexcept {
  return static_cast<AgentStateKind>(machine.index());
}

std::size_t AgentImpl::activeToolCount() const noexcept {
  auto count = taskIndex.size() - readyResults.size();
  if (const auto *batch = currentBatchView()) {
    count += static_cast<std::size_t>(
        std::ranges::count_if(batch->calls, [](const PendingTool &pending) {
          return !pending.result && !isTaskControl(pending);
        }));
  } else if (const auto *canceling = std::get_if<AgentCancelling>(&machine)) {
    count += canceling->foregroundCalls.size();
  }
  return count;
}

std::vector<ToolDefinition> AgentImpl::toolDefinitions() const {
  std::vector<ToolDefinition> definitions;
  bool hasAsync = !taskIndex.empty();
  const auto &agent = self();
  for (const auto &entry : availableTools) {
    if (!entry.is_show(agent))
      continue;
    const auto &definition = entry.wrapped_object();
    ToolDefinition result{
        definition.tool, definition.description,
        definition.tool_schema.empty() ? "{}" : definition.tool_schema};
    if (std::holds_alternative<AsyncTool>(definition.tool_function)) {
      hasAsync = true;
      result.description += "\nStarts an async task and returns its handle in "
                            "task_id. Call wait with that id to collect its "
                            "result, or yield to collect any completed task.";
    }
    definitions.push_back(std::move(result));
  }
  if (hasAsync) {
    definitions.push_back(
        {yieldName,
         "Wait for any async task to complete and collect one result. "
         "Returns immediately when a result is ready or no tasks remain. User "
         "input can interrupt the wait.",
         R"({"type":"object","properties":{},"additionalProperties":false})"});
    definitions.push_back(
        {waitName,
         "Wait for the async task with the specified handle and collect its "
         "result. Returns immediately for a completed or unknown task. User "
         "input can interrupt the wait.",
         R"({"type":"object","properties":{"id":{"type":"string","description":"Task handle returned in task_id"}},"required":["id"],"additionalProperties":false})"});
  }
  return definitions;
}

AgentSnapshot AgentImpl::snapshot() const {
  if (QThread::currentThread() != notifier.thread() || dispatching)
    throw std::logic_error(
        "Snapshot must be taken between agent events on its owning thread");

  const auto &resources = ownerSession.global().resources;
  AgentSnapshot saved;
  saved.agentId = identity;
  saved.history = agentHistory.storedInput();
  if (selectedModel) {
    if (selectedModel->providerId.empty() || selectedModel->id.empty())
      throw std::invalid_argument(
          "A stable provider ID and model ID are required to save the agent");
    saved.model = SavedModel{selectedModel->providerId, selectedModel->id};
  }
  for (const auto &entry : availableTools) {
    const auto &definition = entry.wrapped_object();
    saved.tools.push_back({definition.tool, std::holds_alternative<AsyncTool>(
                                                definition.tool_function)});
  }

  // Close the protocol batch in the saved copy without interrupting live tools.
  if (const auto *batch = currentBatchView()) {
    auto closed = *batch;
    for (auto &pending : closed.calls) {
      if (!pending.result)
        pending.result = textResult(
            pending.call, "Tool wait interrupted by session restore", true);
    }
    saved.history.messages.push_back(storedBatch(closed));
    if (closed.wakeInput)
      saved.history.messages.push_back(std::move(*closed.wakeInput));
  }

  // Ready results retain completion order, then unfinished tasks become
  // consumable interruption results in their original launch order.
  for (const auto &id : readyResults) {
    const auto *task = &tasks[taskIndex.at(id).offset];
    saved.readyTasks.push_back(
        {task->taskId, task->origin,
         RestoredToolResult::fromLLMResult(*task->result, resources),
         task->interrupted});
  }
  const auto *canceling = std::get_if<AgentCancelling>(&machine);
  for (const auto &task : tasks) {
    if (!isRunning(task) ||
        (canceling && task.origin.runId == canceling->round.runId))
      continue;
    RestoredToolResult interrupted{
        task.callId,
        {{std::string("Background task interrupted by session restore")}},
        true,
        task.toolName};
    saved.readyTasks.push_back(
        {task.taskId, task.origin, std::move(interrupted), true});
  }
  saved.resumePending =
      pendingResume || (state() != AgentStateKind::Idle &&
                        state() != AgentStateKind::Cancelling);
  if (saved.resumePending) {
    saved.runHistoryStart = runHistoryStart;
    saved.runSettings = run ? std::optional{run->settings} : resumeSettings;
  }
  return saved;
}

void AgentImpl::restore(AgentSnapshot snapshot,
                        std::optional<ModelSpec> model) {
  if (QThread::currentThread() != notifier.thread() || dispatching ||
      state() != AgentStateKind::Idle || !taskIndex.empty() || selectedModel ||
      !usingPages.empty() || !agentHistory.storedInput().messages.empty())
    throw std::logic_error(
        "An agent snapshot must be restored into a fresh agent");
  const auto &resources = ownerSession.global().resources;
  if (snapshot.agentId.isNull())
    throw std::invalid_argument("Snapshot agent ID cannot be null");
  if (snapshot.model.has_value() != model.has_value())
    throw std::invalid_argument("Snapshot model was not resolved");
  if (model) {
    if (model->id != snapshot.model->modelId ||
        (!model->providerId.empty() &&
         model->providerId != snapshot.model->providerId))
      throw std::invalid_argument("Resolved model does not match the snapshot");
    model->providerId = snapshot.model->providerId;
  }
  if (snapshot.tools.size() != availableTools.size())
    throw std::invalid_argument(
        "Resolved tool list does not match the snapshot");
  for (std::size_t index = 0; index < snapshot.tools.size(); ++index) {
    const auto &tool = availableTools[index].wrapped_object();
    if (tool.tool != snapshot.tools[index].name ||
        std::holds_alternative<AsyncTool>(tool.tool_function) !=
            snapshot.tools[index].asynchronous)
      throw std::invalid_argument("Resolved tool does not match the snapshot");
  }
  if (snapshot.resumePending && (!model || snapshot.history.messages.empty()))
    throw std::invalid_argument("Interrupted session has no model or history");

  if (snapshot.runHistoryStart &&
      (!snapshot.resumePending ||
       *snapshot.runHistoryStart >= snapshot.history.messages.size()))
    throw std::invalid_argument("Invalid snapshot run history start");

  if (snapshot.runSettings &&
      (!snapshot.resumePending ||
       snapshot.runSettings->toolRounds > snapshot.runSettings->maxToolRounds))
    throw std::invalid_argument("Invalid snapshot run settings");

  // Resolve all resources before mutating the target agent.
  snapshot.history.toLLMInput(resources);
  std::vector<AsyncToolTask> restoredTasks;
  ReadyQueue restoredReady;
  decltype(taskIndex) restoredIndex;
  std::uint64_t previousRun = 0;
  for (const auto &task : snapshot.readyTasks) {
    if (task.taskId.empty())
      throw std::invalid_argument("Empty task ID in snapshot");
    auto result = task.result.toLLMResult(resources);
    if (!result.name)
      throw std::invalid_argument("Restored task has no tool name");
    restoredTasks.push_back({task.taskId, task.origin, result.callId,
                             *result.name, std::move(result),
                             task.interrupted});
    restoredReady.push_back(task.taskId);
    if (!restoredIndex
             .emplace(task.taskId, TaskLocation{restoredTasks.size() - 1,
                                                std::prev(restoredReady.end())})
             .second)
      throw std::invalid_argument("Duplicate task ID in snapshot");
    previousRun = std::max(previousRun, task.origin.runId);
  }

  if (model)
    setModel(std::move(*model));
  agentHistory = History(std::move(snapshot.history));
  identity = snapshot.agentId;
  tasks = std::move(restoredTasks);
  readyResults = std::move(restoredReady);
  taskIndex = std::move(restoredIndex);
  nextRunId = previousRun;
  pendingResume = snapshot.resumePending;
  resumeSettings = std::move(snapshot.runSettings);
  runHistoryStart = snapshot.runHistoryStart;
  notify(&AgentNotifications::historyChanged);
  notify(&AgentNotifications::asyncTasksChanged);
}

bool AgentImpl::submit(AgentInput input) {
  if (QThread::currentThread() != notifier.thread() || !selectedModel ||
      (state() != AgentStateKind::Idle &&
       state() != AgentStateKind::Yielding) ||
      input.message.role != Role::User)
    return false;

  auto restored = RestoredMessage::fromLLMMessage(
      input.message, ownerSession.global().resources);
  deliver(AgentUserInput{std::move(restored), std::move(input.options)});
  return true;
}

bool AgentImpl::resume(GenerationOptions options) {
  if (QThread::currentThread() != notifier.thread() || !selectedModel ||
      state() != AgentStateKind::Idle || !pendingResume)
    return false;
  deliver(AgentResume{std::move(options)});
  return true;
}

void AgentImpl::cancel() {
  if (QThread::currentThread() == notifier.thread())
    deliver(AgentCancel{});
  else
    queueEvent(AgentCancel{});
}

bool AgentImpl::resetContext() {
  if (QThread::currentThread() != notifier.thread() || dispatching ||
      state() != AgentStateKind::Idle || run || activeStream || activeWatcher ||
      !deferredEvents.empty() || taskIndex.size() != readyResults.size())
    return false;

  agentHistory = History{};
  taskIndex.clear();
  tasks.clear();
  readyResults.clear();
  pendingResume = false;
  resumeSettings.reset();
  runHistoryStart.reset();
  notify(&AgentNotifications::historyChanged);
  notify(&AgentNotifications::asyncTasksChanged);
  return true;
}

void AgentImpl::deliver(AgentEvent event) {
  // Use the reflected entry point even when a callback only has AgentImpl.
  using Dispatch = void(AgentImpl &, AgentEvent);
  static const auto target = [] {
    const auto entries = Agent::reflection_info.find("dispatch");
    return entries.size() == 1 ? entries.front()->target<Dispatch>() : nullptr;
  }();
  if (!target)
    throw std::logic_error("Agent dispatch reflection is unavailable");
  target(*this, std::move(event));
}

void AgentImpl::queueEvent(AgentEvent event) {
  QMetaObject::invokeMethod(
      &notifier,
      [this, event = std::move(event)]() mutable { deliver(std::move(event)); },
      Qt::QueuedConnection);
}

void AgentImpl::setState(AgentState next) {
  const auto old = state();
  machine = std::move(next);
  if (old != state())
    notify(&AgentNotifications::stateChanged, state());
}

void AgentImpl::dispatch(AgentEvent event) {
  if (QThread::currentThread() != notifier.thread()) {
    queueEvent(std::move(event));
    return;
  }
  if (dispatching) {
    deferredEvents.push_back(std::move(event));
    return;
  }

  QScopedValueRollback guard(dispatching, true);
  processEvent(std::move(event));
  while (!deferredEvents.empty()) {
    auto next = std::move(deferredEvents.front());
    deferredEvents.pop_front();
    processEvent(std::move(next));
  }
}

void AgentImpl::processEvent(AgentEvent event) {
  // A background task may complete while any state is active, including Idle.
  const auto current = state();
  if (auto *async = std::get_if<AgentAsyncToolFinished>(&event)) {
    acceptAsyncTool(std::move(*async));
    return;
  }
  if (std::holds_alternative<AgentCancel>(event)) {
    if (current != AgentStateKind::Idle &&
        current != AgentStateKind::Cancelling)
      beginCancellation();
    return;
  }

  switch (current) {
  case AgentStateKind::Idle:
    if (auto *input = std::get_if<AgentUserInput>(&event))
      beginRun(std::move(*input));
    else if (auto *input = std::get_if<AgentResume>(&event))
      beginResume(std::move(*input));
    break;
  case AgentStateKind::WaitingModel: {
    const auto round = std::get<AgentWaitingModel>(machine).round;
    if (auto *finished = std::get_if<AgentModelFinished>(&event);
        finished && finished->round == round) {
      acceptModel(std::move(*finished));
    } else if (auto *failed = std::get_if<AgentModelFailed>(&event);
               failed && failed->round == round) {
      failRun(std::move(failed->error));
    } else if (auto *canceled = std::get_if<AgentModelCanceled>(&event);
               canceled && canceled->round == round) {
      beginCancellation();
    } else if (auto *text = std::get_if<AgentTextDelta>(&event);
               text && text->round == round) {
      notify(&AgentNotifications::textDelta, std::move(text->text));
    } else if (auto *reasoning = std::get_if<AgentReasoningDelta>(&event);
               reasoning && reasoning->round == round) {
      notify(&AgentNotifications::reasoningDelta, reasoning->kind,
             std::move(reasoning->text));
    }
    break;
  }
  case AgentStateKind::Yielding:
    if (auto *input = std::get_if<AgentUserInput>(&event)) {
      resumeWithInput(std::move(*input));
      break;
    }
    [[fallthrough]];
  case AgentStateKind::WaitingTools:
  case AgentStateKind::Cancelling:
    if (auto *result = std::get_if<AgentToolFinished>(&event))
      acceptTool(std::move(*result));
    break;
  }
}

void AgentImpl::beginRun(AgentUserInput input) {
  if (!selectedModel || input.message.role != Role::User)
    return;
  runHistoryStart = agentHistory.storedInput().messages.size();
  agentHistory.append(std::move(input.message));
  notify(&AgentNotifications::historyChanged);
  resumeSettings.reset();
  startRun(std::move(input.options));
}

void AgentImpl::beginResume(AgentResume input) {
  if (!pendingResume || !selectedModel)
    return;
  startRun(std::move(input.options));
}

void AgentImpl::startRun(GenerationOptions options) {
  pendingResume = false;
  const auto &ctx = ownerSession.context();
  auto settings = resumeSettings.value_or(RunSettings{
      ctx.workingDirectory, ctx.projectId, ctx.injectMemory, ctx.recordRuns});
  settings.maxToolRounds =
      resumeSettings ? std::clamp<std::uint64_t>(options.maxToolRounds,
                                                 settings.toolRounds,
                                                 settings.maxToolRounds)
                     : options.maxToolRounds;
  resumeSettings.reset();
  auto pinned = settings.injectMemory && ctx.injectMemory
                    ? ownerSession.global().dream.memory().pinContext(
                          settings.workingDirectory)
                    : PinnedMemoryContext{};
  pinned.access = {settings.workingDirectory, settings.projectId,
                   identity.toString(QUuid::WithoutBraces).toStdString()};
  run.emplace(RunContext{++nextRunId, 0, std::move(options), std::move(pinned),
                         std::move(settings)});
  startModelRound();
}

void AgentImpl::resumeWithInput(AgentUserInput input) {
  if (!run || input.message.role != Role::User)
    return;
  auto &batch = std::get<AgentYielding>(machine).batch;
  if (input.message.messageId.isNull() ||
      input.message.messageId == batch.messageId ||
      agentHistory.containsMessage(input.message.messageId)) {
    input.message.messageId = QUuid::createUuid();
  }
  for (auto &pending : batch.calls) {
    if (isTaskControl(pending) && !pending.result)
      pending.result = statusResult(pending.call, "user_input");
  }
  batch.wakeInput = std::move(input.message);
  advanceBatch();
}

void AgentImpl::startModelRound() {
  const AgentRound round{run->id, ++run->nextRound};
  setState(AgentWaitingModel{round});
  try {
    if (!ownerSession.context().dreamWorkspace)
      run->pageTypes = ownerSession.global().windows.typesFor(self());
    const ContextSource source{
        ownerSession, ownerSession.sessionId(),        identity,   round,
        agentHistory, ownerSession.global().resources, run->memory};
    auto request =
        contextBuilder.buildContext(source, run->options, toolDefinitions());

    // Pin the actual request after context hooks, even if visibility changes
    // while the provider is generating the reply.
    // Feature: toolChoice is a generation preference. Dispatch still accepts
    // tools advertised in this round, including when the preference is None.
    run->roundTools.clear();
    for (const auto &definition : request.tools)
      run->roundTools.insert(definition.name);

    auto &model = *selectedModel;
    const auto &provider = model.Provider;
    auto &global = ownerSession.global();
    if (model.capabilities.streaming) {
      auto *stream =
          provider.generate_stream(provider, model, request, &notifier, global);
      if (!stream)
        throw std::runtime_error("Provider returned no stream");
      activeStream = stream;
      QObject::connect(
          stream, &LLMStream::finished, &notifier,
          [this, round](const LLMOutput &output) {
            deliver(AgentModelFinished{round, output});
          },
          Qt::QueuedConnection);
      QObject::connect(
          stream, &LLMStream::failed, &notifier,
          [this, round](const LLMError &error) {
            deliver(AgentModelFailed{round, error});
          },
          Qt::QueuedConnection);
      QObject::connect(
          stream, &LLMStream::canceled, &notifier,
          [this, round] { deliver(AgentModelCanceled{round}); },
          Qt::QueuedConnection);
      QObject::connect(
          stream, &LLMStream::textDelta, &notifier,
          [this, round](const std::string &text) {
            deliver(AgentTextDelta{round, text});
          },
          Qt::QueuedConnection);
      QObject::connect(
          stream, &LLMStream::reasoningDelta, &notifier,
          [this, round](ReasoningTextKind kind, const std::string &text) {
            deliver(AgentReasoningDelta{round, kind, text});
          },
          Qt::QueuedConnection);
      stream->start();
    } else {
      auto *watcher = new QFutureWatcher<LLMOutput>(&notifier);
      activeWatcher = watcher;
      QObject::connect(
          watcher, &QFutureWatcher<LLMOutput>::finished, &notifier,
          [this, round,
           watcher = QPointer<QFutureWatcher<LLMOutput>>(watcher)] {
            if (!watcher)
              return;
            try {
              auto future = watcher->future();
              // Qt also marks an exceptional future cancelled. Re-throw its
              // exception before distinguishing cancellation from failure.
              future.waitForFinished();
              if (future.isCanceled()) {
                deliver(AgentModelCanceled{round});
                return;
              }
              if (future.resultCount() == 0)
                throw std::runtime_error("Provider returned no model output");
              deliver(AgentModelFinished{round, future.result()});
            } catch (...) {
              deliver(AgentModelFailed{round, currentError()});
            }
          },
          Qt::QueuedConnection);
      watcher->setFuture(provider.generate(provider, model, request, global));
    }
  } catch (...) {
    queueEvent(AgentModelFailed{round, currentError()});
  }
}

void AgentImpl::retireModel(bool cancelRequest) {
  if (auto stream = std::exchange(activeStream, {})) {
    QObject::disconnect(stream, nullptr, &notifier, nullptr);
    if (cancelRequest) {
      try {
        stream->cancel();
      } catch (...) {
        // The stream is being detached and will still be destroyed.
      }
    }
    stream->deleteLater();
  }
  if (auto watcher = std::exchange(activeWatcher, {})) {
    QObject::disconnect(watcher, nullptr, &notifier, nullptr);
    if (cancelRequest)
      watcher->cancel();
    watcher->deleteLater();
  }
}

void AgentImpl::acceptModel(AgentModelFinished event) {
  retireModel(false);
  auto calls = orderedCalls(event.output);
  std::unordered_set<std::string> ids;
  for (const auto &call : calls) {
    if (call.id.empty() || call.name.empty() || !ids.insert(call.id).second) {
      failRun({LLMErrorCode::InvalidRequest,
               "Invalid or duplicate tool call in model output"});
      return;
    }
  }
  if (calls.empty() && event.output.finishReason == FinishReason::ToolCall) {
    failRun({LLMErrorCode::InvalidRequest,
             "Model requested a tool without a complete call"});
    return;
  }
  agentHistory.appendOutput(event.output);
  const auto messageId = agentHistory.storedInput().messages.back().messageId;
  notify(&AgentNotifications::historyChanged);
  if (calls.empty()) {
    finishRun(event.output);
  } else if (event.output.finishReason != FinishReason::ToolCall ||
             run->settings.toolRounds >= run->settings.maxToolRounds) {
    const bool limit = event.output.finishReason == FinishReason::ToolCall;
    ToolBatch batch{event.round};
    for (auto &call : calls) {
      auto result =
          textResult(call,
                     limit ? "Agent tool round limit reached"
                           : "Model generation stopped before tool execution",
                     true);
      batch.calls.push_back({std::move(call), std::move(result)});
    }
    commitBatch(batch);
    if (limit || event.output.finishReason == FinishReason::Unknown ||
        event.output.finishReason == FinishReason::Completed)
      failRun({LLMErrorCode::InvalidRequest,
               limit ? "Agent tool round limit reached"
                     : "Unexpected finish reason for tool calls"});
    else
      finishRun(event.output);
  } else {
    ++run->settings.toolRounds;
    beginToolBatch(event.round, messageId, std::move(calls));
  }
}

void AgentImpl::failRun(LLMError error) {
  retireModel(false);
  runHistoryStart.reset();
  run.reset();
  setState(AgentIdle{});
  notify(&AgentNotifications::failed, std::move(error));
}

void AgentImpl::finishRun(const LLMOutput &output) {
  try {
    auto &global = ownerSession.global();
    if (run->settings.recordRuns && global.dream.started() &&
        ownerSession.context().recordRuns && runHistoryStart &&
        output.finishReason == FinishReason::Completed) {
      const auto &messages = agentHistory.storedInput().messages;
      if (*runHistoryStart < messages.size()) {
        RestoredInput input;
        input.messages.assign(messages.begin() + *runHistoryStart,
                              messages.end());
        ToRecord record{.sessionId = ownerSession.sessionId(),
                        .agentId = identity,
                        .input = std::move(input),
                        .workingDirectory = run->settings.workingDirectory};
        global.dream.submitRecord(std::move(record)).onFailed([] {
          qWarning("Unable to persist completed agent run");
        });
      }
    }
  } catch (...) {
    qWarning("Unable to enqueue completed agent run");
  }
  runHistoryStart.reset();
  run.reset();
  setState(AgentIdle{});
  notify(&AgentNotifications::finished, output);
}

void AgentImpl::beginToolBatch(AgentRound round, QUuid messageId,
                               std::vector<ToolCall> calls) {
  ToolBatch batch{round};
  for (auto &call : calls)
    batch.calls.push_back({std::move(call), std::nullopt});
  setState(AgentWaitingTools{std::move(batch)});

  // Register the full batch before launching anything; tool results are queued.
  for (auto &pending : std::get<AgentWaitingTools>(machine).batch.calls) {
    if (!run->roundTools.contains(pending.call.name)) {
      pending.result =
          textResult(pending.call, "Unknown tool: " + pending.call.name, true);
      continue;
    }
    if (isTaskControl(pending))
      continue;
    auto entry =
        std::ranges::find_if(availableTools, [&](const tool &candidate) {
          return candidate.wrapped_object().tool == pending.call.name;
        });
    if (entry == availableTools.end()) {
      pending.result =
          textResult(pending.call, "Unknown tool: " + pending.call.name, true);
      continue;
    }
    if (std::holds_alternative<AsyncTool>(
            entry->wrapped_object().tool_function)) {
      auto taskId =
          "task-" +
          QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
      taskIndex.emplace(taskId, TaskLocation{tasks.size()});
      tasks.push_back(
          {taskId, round, pending.call.id, pending.call.name, std::nullopt});
      notify(&AgentNotifications::asyncTasksChanged);
      pending.result = textResult(
          pending.call,
          jsonText({{"status", "started"},
                    {"task_id", QString::fromUtf8(taskId)},
                    {"tool", QString::fromUtf8(pending.call.name)}}));
      launchTool(*entry, pending.call, round, messageId, std::move(taskId));
    } else {
      launchTool(*entry, pending.call, round, messageId, std::nullopt);
    }
  }
  advanceBatch();
}

void AgentImpl::launchTool(tool &implementation, ToolCall call,
                           AgentRound round, QUuid messageId,
                           std::optional<std::string> taskId) {
  auto *emitter = new ToolResultEmitter(&notifier);
  QObject::connect(
      emitter, &ToolResultEmitter::finished, &notifier,
      [this, emitter, round, taskId](ToolResult result) {
        emitter->deleteLater();
        if (taskId)
          deliver(AgentAsyncToolFinished{round, *taskId, std::move(result)});
        else
          deliver(AgentToolFinished{round, std::move(result)});
      },
      Qt::SingleShotConnection);
  auto callback = emitter->callback();
  auto start = [this, &implementation, call, callback, round, messageId,
                access = run->memory.access, taskId = std::move(taskId)] {
    ToolContext context{self(), round, messageId, taskId, access};
    try {
      implementation.execute_tool(call, callback, context);
    } catch (...) {
      callback(textResult(call, currentError().message, true));
    }
  };
  if (const auto *asynchronous = std::get_if<AsyncTool>(
          &implementation.wrapped_object().tool_function)) {
    if (!asynchronous->schedule(*emitter, std::move(start)))
      callback(textResult(call, "Unable to schedule async tool", true));
  } else {
    start();
  }
}

ToolBatch *AgentImpl::currentBatch() noexcept {
  if (auto *waiting = std::get_if<AgentWaitingTools>(&machine))
    return &waiting->batch;
  if (auto *yielding = std::get_if<AgentYielding>(&machine))
    return &yielding->batch;
  return nullptr;
}

const ToolBatch *AgentImpl::currentBatchView() const noexcept {
  if (const auto *waiting = std::get_if<AgentWaitingTools>(&machine))
    return &waiting->batch;
  if (const auto *yielding = std::get_if<AgentYielding>(&machine))
    return &yielding->batch;
  return nullptr;
}

void AgentImpl::acceptTool(AgentToolFinished event) {
  if (auto *canceling = std::get_if<AgentCancelling>(&machine)) {
    if (canceling->round == event.round) {
      std::erase(canceling->foregroundCalls, event.result.callId);
      finishCancellationIfReady();
    }
    return;
  }
  auto *batch = currentBatch();
  if (!batch || batch->round != event.round)
    return;
  auto pending =
      std::ranges::find_if(batch->calls, [&](const PendingTool &call) {
        return call.call.id == event.result.callId;
      });
  if (pending == batch->calls.end() || pending->result ||
      isTaskControl(*pending))
    return;
  pending->result = std::move(event.result);
  advanceBatch();
}

void AgentImpl::acceptAsyncTool(AgentAsyncToolFinished event) {
  auto found = taskIndex.find(event.taskId);
  if (found == taskIndex.end())
    return;
  auto *task = &tasks[found->second.offset];
  if (task->origin != event.origin || task->result ||
      task->callId != event.result.callId)
    return;
  const auto *canceling = std::get_if<AgentCancelling>(&machine);
  if (canceling && canceling->round.runId == task->origin.runId) {
    eraseTask(found->second.offset);
    notify(&AgentNotifications::asyncTasksChanged);
    finishCancellationIfReady();
    return;
  }
  task->result = std::move(event.result);
  readyResults.push_back(task->taskId);
  found->second.ready = std::prev(readyResults.end());
  notify(&AgentNotifications::asyncTasksChanged);
  if (state() == AgentStateKind::Yielding)
    advanceBatch();
}

std::optional<ToolResult>
AgentImpl::takeReadyResult(const ToolCall &call,
                           const std::optional<std::string> &handle) {
  if (readyResults.empty())
    return std::nullopt;
  auto found = taskIndex.find(handle ? *handle : readyResults.front());
  if (found == taskIndex.end() || !found->second.ready)
    return std::nullopt;
  auto *task = &tasks[found->second.offset];
  auto result = std::move(*task->result);
  const auto status = task->interrupted ? "interrupted"
                      : result.isError  ? "failed"
                                        : "completed";
  const auto metadata =
      jsonText({{"status", status},
                {"task_id", QString::fromUtf8(task->taskId)},
                {"tool", QString::fromUtf8(task->toolName)},
                {"call_id", QString::fromUtf8(task->callId)}});
  result.content.insert(result.content.begin(),
                        ToolResultItem{metadata + "\n"});
  result.callId = call.id;
  result.name = call.name;
  eraseTask(found->second.offset);
  notify(&AgentNotifications::asyncTasksChanged);
  return result;
}

void AgentImpl::compactTasks() const noexcept {
  if (tasks.size() == taskIndex.size())
    return;
  std::erase_if(tasks,
                [](const AsyncToolTask &task) { return task.taskId.empty(); });
  for (std::size_t i = 0; i < tasks.size(); ++i)
    taskIndex.at(tasks[i].taskId).offset = i;
}

void AgentImpl::eraseTask(std::size_t offset) {
  auto found = taskIndex.find(tasks[offset].taskId);
  if (found->second.ready)
    readyResults.erase(*found->second.ready);
  taskIndex.erase(found);
  tasks[offset] = {};
  if (taskIndex.size() <= tasks.size() / 2)
    compactTasks();
}

void AgentImpl::advanceBatch() {
  auto *batch = currentBatch();
  if (!batch)
    return;
  bool waitingForTask = false;
  for (auto &pending : batch->calls) {
    if (!isTaskControl(pending) || pending.result)
      continue;
    std::optional<std::string> handle;
    if (pending.call.name == yieldName) {
      const auto args = QJsonDocument::fromJson(
          QByteArray::fromStdString(pending.call.arguments));
      if (!args.isObject() || !args.object().isEmpty()) {
        pending.result = textResult(
            pending.call, jsonText({{"status", "invalid_arguments"}}), true);
        continue;
      }
    } else {
      handle = waitHandle(pending.call);
      if (!handle) {
        pending.result = textResult(
            pending.call, jsonText({{"status", "invalid_arguments"}}), true);
        continue;
      }
      if (!taskIndex.contains(*handle)) {
        pending.result =
            textResult(pending.call,
                       jsonText({{"status", "unknown_task"},
                                 {"task_id", QString::fromUtf8(*handle)}}),
                       true);
        continue;
      }
    }
    if (auto result = takeReadyResult(pending.call, handle)) {
      pending.result = std::move(*result);
    } else if (handle || taskIndex.size() != readyResults.size()) {
      waitingForTask = true;
    } else {
      pending.result = statusResult(pending.call, "no_pending_tasks");
    }
  }

  if (std::ranges::all_of(batch->calls, [](const PendingTool &pending) {
        return pending.result.has_value();
      })) {
    commitBatch(*batch);
    startModelRound();
  } else if (waitingForTask && state() != AgentStateKind::Yielding) {
    setState(AgentYielding{std::move(*batch)});
  } else if (!waitingForTask && state() != AgentStateKind::WaitingTools) {
    setState(AgentWaitingTools{std::move(*batch)});
  }
}

RestoredMessage AgentImpl::storedBatch(const ToolBatch &batch) const {
  const auto &resources = ownerSession.global().resources;
  RestoredMessage message{Role::Tool, {}, batch.messageId};
  for (const auto &pending : batch.calls) {
    // One invalid attachment must not leave the other call IDs unanswered.
    try {
      message.items.push_back(
          {RestoredToolResult::fromLLMResult(*pending.result, resources)});
    } catch (const std::exception &error) {
      message.items.push_back({RestoredToolResult{
          pending.call.id,
          {{std::string("Unable to store tool result: ") + error.what()}},
          true,
          pending.call.name}});
    }
  }
  return message;
}

void AgentImpl::commitBatch(const ToolBatch &batch) {
  agentHistory.append(storedBatch(batch));
  if (batch.wakeInput)
    agentHistory.append(*batch.wakeInput);
  notify(&AgentNotifications::historyChanged);
}

void AgentImpl::beginCancellation() {
  if (!run)
    return;
  AgentCancelling canceling{{run->id, run->nextRound}, {}};
  if (auto *batch = currentBatch()) {
    for (auto &pending : batch->calls) {
      if (pending.result)
        continue;
      if (!isTaskControl(pending))
        canceling.foregroundCalls.push_back(pending.call.id);
      pending.result = textResult(
          pending.call, "Agent cancelled waiting for the tool result", true);
    }
    commitBatch(*batch);
  }
  setState(std::move(canceling));
  retireModel(true);
  for (auto it = readyResults.begin(); it != readyResults.end();) {
    const auto offset = taskIndex.at(*it++).offset;
    if (tasks[offset].origin.runId == run->id)
      eraseTask(offset);
  }
  notify(&AgentNotifications::asyncTasksChanged);
  finishCancellationIfReady();
}

void AgentImpl::finishCancellationIfReady() {
  const auto *canceling = std::get_if<AgentCancelling>(&machine);
  if (!canceling || !canceling->foregroundCalls.empty() ||
      std::ranges::any_of(tasks, [&](const AsyncToolTask &task) {
        return task.origin.runId == canceling->round.runId && isRunning(task);
      }))
    return;
  runHistoryStart.reset();
  run.reset();
  setState(AgentIdle{});
  notify(&AgentNotifications::canceled);
}

} // namespace lyra::desktop

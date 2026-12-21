#include "dream/recordQueue.hpp"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace lyra::desktop;

namespace {

void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

ToRecord makeRecord() {
  return {.sessionId = QUuid::createUuid(),
          .agentId = QUuid::createUuid(),
          .input = RestoredInput{
              {RestoredMessage{Role::User, {{std::string("ok")}}}}}};
}

void checkRejectedRecords(const QString &directory) {
  RecordQueue queue(RecordQueueImpl::Init{directory, 0});
  int wakeups = 0;
  QObject::connect(&queue.notifications(), &RecordNotifications::available,
                   [&] { ++wakeups; });
  QFile journal(QDir(directory).filePath("records.jsonl"));
  auto reject = [&](auto mutate) {
    auto record = makeRecord();
    mutate(record);
    try {
      queue.push(std::move(record));
    } catch (const std::invalid_argument &) {
      return;
    }
    throw std::runtime_error("Invalid record accepted");
  };
  reject([](ToRecord &r) { r.sessionId = {}; });
  reject([](ToRecord &r) { r.agentId = {}; });
  reject([](ToRecord &r) { r.input.messages.clear(); });
  reject([](ToRecord &r) { r.input.messages.front().messageId = {}; });
  reject([](ToRecord &r) {
    r.input.messages.push_back(r.input.messages.front());
  });
  check(wakeups == 0 && queue.acquire().empty() &&
            (directory.isEmpty() || journal.size() == 0),
        "Invalid record changed queue or journal");
  queue.push(makeRecord());
  check(wakeups == 1 && queue.acquire().front().sequence == 1,
        "Invalid record consumed a sequence");
  if (!directory.isEmpty()) {
    RecordQueue recovered(RecordQueueImpl::Init{directory, 0});
    check(recovered.acquire().size() == 1 &&
              recovered.acquire().front().sequence == 1,
          "Invalid record prevented recovery");
  }
}

void checkConcurrentBatches() {
  RecordQueue queue;
  queue.push(makeRecord());
  const auto &held = queue.acquire();
  const auto id = held.front().sessionId;
  std::atomic<int> wakeups{};
  QObject::connect(&queue.notifications(), &RecordNotifications::available,
                   [&] { ++wakeups; });

  std::vector<std::jthread> producers;
  for (int i = 0; i < 4; ++i) {
    producers.emplace_back([&] {
      for (int j = 0; j < 50; ++j)
        queue.push(makeRecord());
    });
  }
  producers.clear();
  check(wakeups == 1, "Expected one empty-to-nonempty notification");
  check(&queue.acquire() == &held, "Acquiring changed the batch");
  check(held.size() == 1 && held.front().sessionId == id,
        "Concurrent push changed the held batch");
  check(queue.commit(1), "Current batch could not commit");
  const auto &next = queue.acquire();
  check(next.size() == 200, "Concurrent entries were lost");
  check(!queue.commit(1), "A stale batch committed");
  for (std::size_t i = 0; i < next.size(); ++i)
    check(next[i].sequence == i + 2, "Sequence was not monotonic");
  check(queue.commit(next.back().sequence), "Second batch could not commit");
  check(queue.acquire().empty(), "Committed records remained in the queue");
}

void checkPersistence() {
  QTemporaryDir directory;
  check(directory.isValid(), "Temporary directory failed");
  const auto first = makeRecord();
  const auto second = makeRecord();
  {
    RecordQueue queue(RecordQueueImpl::Init{directory.path(), 0});
    queue.push(first);
    queue.push(second);
    check(queue.commit(queue.acquire().back().sequence),
          "Persistent batch could not commit");
  }
  {
    RecordQueue queue(RecordQueueImpl::Init{directory.path(), 1});
    const auto &recovered = queue.acquire();
    check(recovered.size() == 1, "Recovery ignored watermark");
    check(recovered.front().sequence == 2 &&
              recovered.front().sessionId == second.sessionId &&
              recovered.front().agentId == second.agentId,
          "Persistent record changed during recovery");
    queue.push(first);
    check(queue.commit(recovered.back().sequence),
          "Recovered batch could not commit");
    check(queue.acquire().front().sequence == 3, "Sequence reset on recovery");
  }
  {
    RecordQueue queue(RecordQueueImpl::Init{directory.path(), 10});
    check(queue.acquire().empty(), "Consumed records were recovered");
    queue.push(first);
    check(queue.acquire().front().sequence == 11,
          "Watermark was ignored when allocating a sequence");
  }
}

} // namespace

int main() {
  try {
    ProviderContext context{"gemini", "endpoint", "model", "PRIVATE"};
    RestoredMessage message{
        Role::Assistant,
        {{std::string("visible")},
         {ReasoningContent{.context = context}},
         {ToolCall{"id", "lookup", "PRIVATE", context}},
         {RestoredToolResult{"id", {{std::string(70000, 'x') + "PRIVATE"}}}}}};
    const auto data = QJsonDocument(dreamMessage(message)).toJson();
    check(data.contains("visible") && data.contains("lookup") &&
              !data.contains("PRIVATE") && data.size() < 5000 &&
              QJsonDocument(message.toJson()).toJson().contains("PRIVATE"),
          "Dream projection leaked private or oversized content");
    QTemporaryDir dir;
    {
      RecordQueue q(RecordQueueImpl::Init{dir.path(), 0});
      auto r = makeRecord();
      r.input.messages.push_back(message);
      q.push(r);
      q.push(r);
    }
    QFile journal(dir.filePath("records.jsonl"));
    check(journal.open(QIODevice::Append) && journal.write("broken") == 6,
          "Torn journal fixture");
    journal.close();
    RecordQueue recovered(RecordQueueImpl::Init{dir.path(), 1});
    check(recovered.acquire().size() == 1 &&
              recovered.acquire().front().sequence == 2,
          "Large pending record lost");
    checkRejectedRecords({});
    checkRejectedRecords(dir.filePath("validation"));
    checkConcurrentBatches();
    checkPersistence();
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

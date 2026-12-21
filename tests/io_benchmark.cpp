#include <LyraLab/transport.hpp>
#include <MaoTL/network/packet_header.hpp>
#include <algorithm>
#include <array>
#include <barrier>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace {
using ByteVector = std::vector<std::byte>;
using Clock = std::chrono::steady_clock;

// Independently owned payload with no needless zero-fill before a read.
struct OwnedPacket {
  std::unique_ptr<std::byte[]> storage;
  std::size_t size = 0;

  OwnedPacket() = default;
  explicit OwnedPacket(std::size_t length)
      : storage(std::make_unique_for_overwrite<std::byte[]>(length)),
        size(length) {}
  std::span<std::byte> bytes() { return {storage.get(), size}; }
  std::span<const std::byte> bytes() const { return {storage.get(), size}; }
};

using Manager = lyra::RpcBlockManager;

constexpr std::size_t blockSize = Manager::block_size;
constexpr std::size_t frameHeaderSize = lyra::frameHeaderSize;
constexpr std::size_t batchSize = 64;
constexpr std::size_t retainedPackets = 128;
constexpr std::size_t maxQueuedBatches = 8;
constexpr std::byte fill{0x5a};

enum class Mode { ContiguousCopy, DirectPacket, Pooled };
constexpr std::array names{"contiguous-copy", "direct-packet", "pooled-blocks"};

struct Counters {
  std::size_t reads = 0;
  std::size_t handoffBytes = 0;
  std::size_t compactBytes = 0;
  std::size_t packetAllocations = 0;
  std::size_t pools = 0;
};

struct Metrics {
  Counters io;
  double seconds;
  std::uint64_t checksum;
};

void require(bool condition) {
  if (!condition) {
    std::fputs("I/O benchmark check failed\n", stderr);
    std::abort();
  }
}

std::size_t readSome(int fd, std::span<std::byte> buffer, Counters &counters) {
  ssize_t count;
  do {
    ++counters.reads;
    count = ::read(fd, buffer.data(), buffer.size());
  } while (count < 0 && errno == EINTR);
  require(count >= 0);
  return static_cast<std::size_t>(count);
}

void readExact(int fd, std::span<std::byte> buffer, Counters &counters) {
  while (!buffer.empty()) {
    const auto count = readSome(fd, buffer, counters);
    require(count != 0);
    buffer = buffer.subspan(count);
  }
}

void writeAll(int fd, std::span<const std::byte> buffer) {
  while (!buffer.empty()) {
    ssize_t count;
    do {
      count = ::write(fd, buffer.data(), buffer.size());
    } while (count < 0 && errno == EINTR);
    require(count > 0);
    buffer = buffer.subspan(static_cast<std::size_t>(count));
  }
}

// The same bounded batch queue and retained-packet workload are used for all
// strategies. Only the receive/framing and packet ownership methods differ.
template <typename Packet> class Handoff {
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<std::vector<Packet>> batches;
  std::vector<Packet> staging;
  bool closed = false;

  void publish() {
    if (staging.empty())
      return;
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return batches.size() < maxQueuedBatches; });
    batches.push_back(std::move(staging));
    lock.unlock();
    changed.notify_all();
    staging.clear();
    staging.reserve(batchSize);
  }

public:
  Handoff() { staging.reserve(batchSize); }

  void push(Packet packet) {
    staging.push_back(std::move(packet));
    if (staging.size() == batchSize)
      publish();
  }

  void finish() {
    publish();
    {
      std::lock_guard lock(mutex);
      closed = true;
    }
    changed.notify_all();
  }

  std::optional<std::vector<Packet>> pop() {
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return closed || !batches.empty(); });
    if (batches.empty())
      return std::nullopt;
    std::vector<Packet> batch = std::move(batches.front());
    batches.pop_front();
    lock.unlock();
    changed.notify_all();
    return batch;
  }
};

std::uint64_t inspect(std::span<const std::byte> data, bool scan) {
  require(!data.empty() && data.front() == fill && data.back() == fill);
  if (!scan)
    return data.size();
  std::uint64_t sum = 0;
  for (auto byte : data)
    sum += std::to_integer<unsigned>(byte);
  return sum;
}

std::uint64_t inspectPacket(const OwnedPacket &packet, std::size_t payloadSize,
                            bool scan) {
  require(packet.size == payloadSize);
  return inspect(packet.bytes(), scan);
}

std::uint64_t inspectPacket(const lyra::RpcPacket &packet,
                            std::size_t payloadSize, bool scan) {
  require(packet.size_bytes() == payloadSize + frameHeaderSize);
  std::uint64_t sum = 0;
  std::size_t skip = frameHeaderSize;
  for (auto segment : packet) {
    const auto header = std::min(skip, segment.size());
    skip -= header;
    auto data = segment.subspan(header);
    if (!data.empty())
      sum += inspect(data, scan);
  }
  return sum;
}

template <typename Packet>
void consume(Handoff<Packet> &queue, std::size_t payloadSize, std::size_t count,
             bool scan, std::uint64_t &checksum) {
  std::array<Packet, retainedPackets> retained;
  std::size_t received = 0;
  while (std::optional<std::vector<Packet>> batch = queue.pop()) {
    for (Packet &packet : *batch) {
      checksum += inspectPacket(packet, payloadSize, scan);
      retained[received % retained.size()] = std::move(packet);
      ++received;
    }
  }
  require(received == count);
}

std::size_t frameLength(std::span<const std::byte> bytes) {
  const auto length =
      maotl::network::decode_packet_size(bytes.first<frameHeaderSize>());
  require(length >= frameHeaderSize && length <= lyra::maxFrameSize);
  return length;
}

void receiveContiguous(int fd, std::size_t expected,
                       Handoff<OwnedPacket> &queue, Counters &counters) {
  ByteVector buffer(lyra::maxFrameSize + blockSize);
  std::size_t size = 0;
  std::size_t offset = 0;
  std::size_t received = 0;
  std::size_t count;
  while (
      (count = readSome(fd, std::span(buffer).subspan(size, blockSize - offset),
                        counters)) != 0) {
    size += count;
    offset = (offset + count) % blockSize;
    std::size_t consumed = 0;
    std::size_t length;
    while (size - consumed >= frameHeaderSize &&
           (length = frameLength(std::span(buffer).subspan(
                consumed, size - consumed))) <= size - consumed) {
      const auto payload = std::span(buffer).subspan(consumed + frameHeaderSize,
                                                     length - frameHeaderSize);
      // Each queued packet owns its bytes, so the input buffer can be reused.
      OwnedPacket packet(payload.size());
      std::ranges::copy(payload, packet.bytes().begin());
      queue.push(std::move(packet));
      ++counters.packetAllocations;
      counters.handoffBytes += payload.size();
      consumed += length;
      ++received;
    }
    if (consumed) {
      size -= consumed;
      if (size) {
        std::memmove(buffer.data(), buffer.data() + consumed, size);
        counters.compactBytes += size;
      }
    }
  }
  require(size == 0 && received == expected);
}

void receiveDirect(int fd, std::size_t expected, Handoff<OwnedPacket> &queue,
                   Counters &counters) {
  alignas(maotl::network::packet_size_type)
      std::array<std::byte, frameHeaderSize>
          header;
  for (std::size_t i = 0; i < expected; ++i) {
    readExact(fd, header, counters);
    OwnedPacket packet(frameLength(header) - frameHeaderSize);
    ++counters.packetAllocations;
    readExact(fd, packet.bytes(), counters);
    queue.push(std::move(packet));
  }
  require(readSome(fd, header, counters) == 0);
}

void receivePooled(int fd, std::size_t expected,
                   Handoff<lyra::RpcPacket> &queue, Counters &counters,
                   lyra::RpcReader &reader, const Manager &manager) {
  std::size_t received = 0;
  std::size_t count;
  do {
    auto buffer = reader.prepare();
    count = readSome(fd, buffer, counters);
    reader.commit(count);
    while (auto packet = reader.pop_packet()) {
      // Moving this packet transfers ownership of its underlying blocks.
      queue.push(std::move(*packet));
      ++received;
    }
  } while (count != 0);
  require(reader.empty() && received == expected);
  counters.pools = manager.pool_count();
}

template <typename Packet, typename Receive>
Metrics run(std::size_t payloadSize, std::size_t count, bool scan,
            Receive receive) {
  const auto length = payloadSize + frameHeaderSize;
  ByteVector frame(length, fill);
  const auto header = maotl::network::encode_packet_size(length);
  std::ranges::copy(header, frame.begin());

  // The writer sends prebuilt frames in equal batches for each strategy.
  ByteVector wire;
  wire.reserve(length * batchSize);
  for (std::size_t i = 0; i < batchSize; ++i)
    wire.append_range(frame);

  int ends[2];
  require(::pipe(ends) == 0);
  Handoff<Packet> queue;
  Counters counters;
  std::uint64_t checksum = 0;
  std::barrier start(3);
  std::jthread writer([&] {
    start.arrive_and_wait();
    for (std::size_t remaining = count; remaining != 0;) {
      const auto batch = std::min(remaining, batchSize);
      writeAll(ends[1], std::span(wire).first(batch * length));
      remaining -= batch;
    }
    ::close(ends[1]);
  });
  std::jthread worker([&] {
    start.arrive_and_wait();
    consume(queue, payloadSize, count, scan, checksum);
  });

  const auto begin = Clock::now();
  start.arrive_and_wait();
  receive(ends[0], count, queue, counters);
  ::close(ends[0]);
  queue.finish();
  writer.join();
  worker.join();
  const auto seconds =
      std::chrono::duration<double>(Clock::now() - begin).count();
  const auto expected = std::uint64_t(count) * payloadSize *
                        (scan ? std::to_integer<unsigned>(fill) : 1);
  require(checksum == expected);
  return {counters, seconds, checksum};
}

Metrics measure(Mode mode, std::size_t payloadSize, std::size_t count,
                bool scan) {
  if (mode == Mode::Pooled) {
    auto manager = Manager::create();
    lyra::RpcReader reader(manager);
    return run<lyra::RpcPacket>(
        payloadSize, count, scan,
        [&](int fd, std::size_t n, Handoff<lyra::RpcPacket> &queue,
            Counters &counters) {
          receivePooled(fd, n, queue, counters, reader, *manager);
        });
  }
  if (mode == Mode::DirectPacket)
    return run<OwnedPacket>(payloadSize, count, scan, receiveDirect);
  return run<OwnedPacket>(payloadSize, count, scan, receiveContiguous);
}
} // namespace

int main(int argc, char **argv) {
  const bool scan = argc == 2 && std::string_view(argv[1]) == "--scan";
  if (argc != 1 && !scan)
    return 1;
  constexpr std::array sizes{std::size_t{256}, std::size_t{4096},
                             std::size_t{32768}};
  constexpr std::array counts{std::size_t{100000}, std::size_t{25000},
                              std::size_t{4096}};
  std::puts(
      "mode\tpayload\tcount\tround\tblock\tscan\tMops_s\tMiB_s\treads\thandoff_"
      "bytes\tcompact_bytes\tpacket_allocations\tpools");
  for (std::size_t i = 0; i < sizes.size(); ++i) {
    for (int round = 0; round < 5; ++round) {
      for (int j = 0; j < 3; ++j) {
        const auto modeIndex = (round + j) % 3;
        const auto result =
            measure(static_cast<Mode>(modeIndex), sizes[i], counts[i], scan);
        const auto &io = result.io;
        const auto ops = counts[i] / result.seconds;
        std::printf(
            "%s\t%zu\t%zu\t%d\t%zu\t%d\t%.6f\t%.2f\t%zu\t%zu\t%zu\t%zu\t%zu\n",
            names[modeIndex], sizes[i], counts[i], round + 1, blockSize, scan,
            ops / 1e6, ops * sizes[i] / (1024 * 1024), io.reads,
            io.handoffBytes, io.compactBytes, io.packetAllocations, io.pools);
        std::fflush(stdout);
      }
    }
  }
}

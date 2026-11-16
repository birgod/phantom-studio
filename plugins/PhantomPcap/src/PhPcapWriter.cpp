#include "PhPcapWriter.hpp"

#include <os/PhFilePath.hpp>
#include "PhPcapFrame.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <format>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <pcap/pcap.h>

namespace {

constexpr auto kFlushInterval = std::chrono::seconds(1);

// Before each frame in the queue.
struct QueuedHeader {
  int64_t timeNs;
  uint32_t captured;
  uint32_t wireLength;
};

} // namespace

struct PhPcapWriter::Impl {
  pcap_t *dead = nullptr;
  pcap_dumper_t *dumper = nullptr;
  int snapLength = kMaxSnapLength;
  size_t capacity = 0;

  std::jthread thread;
  mutable std::mutex mutex;
  std::condition_variable wake;
  std::vector<uint8_t> queued; // headers and frames, one after another
  bool open = false;
  bool closing = false;
  std::string error;

  std::atomic<uint64_t> packets{0};
  std::atomic<uint64_t> bytes{0};
  std::atomic<uint64_t> dropped{0};

  void fail(std::string why) {
    std::lock_guard lock(mutex);
    if (error.empty())
      error = std::move(why);
    queued.clear();
  }

  bool failed() const {
    std::lock_guard lock(mutex);
    return !error.empty();
  }

  void dump(const std::vector<uint8_t> &batch) {
    size_t at = 0;
    while (at < batch.size()) {
      QueuedHeader header;
      std::memcpy(&header, batch.data() + at, sizeof(header));
      at += sizeof(header);

      pcap_pkthdr pkthdr{};
      const int64_t timeNs = std::max<int64_t>(header.timeNs, 0);
      // This handle was opened for nanoseconds, so that is what tv_usec holds.
      pkthdr.ts.tv_sec =
          static_cast<decltype(pkthdr.ts.tv_sec)>(timeNs / 1000000000);
      pkthdr.ts.tv_usec =
          static_cast<decltype(pkthdr.ts.tv_usec)>(timeNs % 1000000000);
      pkthdr.caplen = header.captured;
      pkthdr.len = header.wireLength;
      pcap_dump(reinterpret_cast<u_char *>(dumper), &pkthdr, batch.data() + at);
      at += header.captured;
      ++packets;
      bytes += header.captured;
    }
  }

  // pcap_dump says nothing of a write that failed, so it is asked of the
  // stream.
  bool checkStream(bool flush) {
    if (flush && pcap_dump_flush(dumper) != 0) {
      fail("Could not write the capture: the disk may be full.");
      return false;
    }
    if (ferror(pcap_dump_file(dumper))) {
      fail("Could not write the capture: the disk may be full.");
      return false;
    }
    return true;
  }

  void run() {
    std::vector<uint8_t> batch;
    auto lastFlush = std::chrono::steady_clock::now();
    for (;;) {
      bool finishing = false;
      {
        std::unique_lock lock(mutex);
        wake.wait_for(lock, kFlushInterval,
                      [&] { return closing || !queued.empty(); });
        finishing = closing;
        batch.clear();
        batch.swap(queued);
      }
      const bool broken = failed();
      if (!broken && !batch.empty())
        dump(batch);
      const auto now = std::chrono::steady_clock::now();
      const bool flush = finishing || now - lastFlush >= kFlushInterval;
      if (flush)
        lastFlush = now;
      if (!broken)
        checkStream(flush);
      if (finishing)
        return;
    }
  }
};

PhPcapWriter::PhPcapWriter() : _impl(std::make_unique<Impl>()) {}
PhPcapWriter::~PhPcapWriter() { close(); }

bool PhPcapWriter::open(const std::filesystem::path &path, int linkType,
                        std::string &why, int snapLength, size_t queueBytes) {
  close();
  phPcapPrepareLibrary();

  // libpcap takes "-" as the standard output.
  if (path.empty() || path == "-") {
    why = "No file to write to.";
    return false;
  }
  std::error_code ignored;
  if (path.has_parent_path())
    std::filesystem::create_directories(path.parent_path(), ignored);

  Impl &impl = *_impl;
  impl.snapLength = std::clamp(snapLength, 1, int(kMaxSnapLength));
  impl.capacity = queueBytes;
  impl.dead = pcap_open_dead_with_tstamp_precision(linkType, impl.snapLength,
                                                   PCAP_TSTAMP_PRECISION_NANO);
  if (!impl.dead) {
    why = "libpcap could not start a capture file.";
    return false;
  }
  const std::string file = PhFilePath::toUtf8(path);
  impl.dumper = pcap_dump_open(impl.dead, file.c_str());
  if (!impl.dumper) {
    why = std::format("Could not write {}: {}", file, pcap_geterr(impl.dead));
    pcap_close(impl.dead);
    impl.dead = nullptr;
    return false;
  }
#ifdef _WIN32
  // On Windows libpcap turns the stream's buffering off, which makes every
  // frame two write calls: twelve times slower, measured. C only promises
  // setvbuf before a stream's first use; the UCRT flushes and takes the new
  // buffer at any time, and the test holds this to what it reads back.
  setvbuf(pcap_dump_file(impl.dumper), nullptr, _IOFBF, 1024 * 1024);
#endif

  impl.packets = 0;
  impl.bytes = 0;
  impl.dropped = 0;
  {
    std::lock_guard lock(impl.mutex);
    impl.queued.clear();
    impl.closing = false;
    impl.error.clear();
    impl.open = true;
  }
  impl.thread = std::jthread([&impl] { impl.run(); });
  return true;
}

void PhPcapWriter::close() {
  Impl &impl = *_impl;
  {
    std::lock_guard lock(impl.mutex);
    if (!impl.open)
      return;
    impl.open = false;
    impl.closing = true;
  }
  impl.wake.notify_all();
  if (impl.thread.joinable())
    impl.thread.join();
  pcap_dump_close(impl.dumper);
  impl.dumper = nullptr;
  pcap_close(impl.dead);
  impl.dead = nullptr;
}

bool PhPcapWriter::isOpen() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->open;
}

bool PhPcapWriter::write(int64_t timeNs, const void *frame, size_t captured,
                         size_t wireLength) {
  return writeParts(timeNs, frame, captured, nullptr, 0, wireLength);
}

bool PhPcapWriter::writeParts(int64_t timeNs, const void *head, size_t headSize,
                              const void *body, size_t bodySize,
                              size_t wireLength) {
  Impl &impl = *_impl;
  bool wasEmpty = false;
  {
    std::lock_guard lock(impl.mutex);
    if (!impl.open || !impl.error.empty()) {
      ++impl.dropped;
      return false;
    }
    const size_t kept = std::min(headSize + bodySize, size_t(impl.snapLength));
    const size_t need = sizeof(QueuedHeader) + kept;
    if (impl.queued.size() + need > impl.capacity) {
      ++impl.dropped;
      return false;
    }
    wasEmpty = impl.queued.empty();
    const QueuedHeader header{timeNs, static_cast<uint32_t>(kept),
                              static_cast<uint32_t>(wireLength)};
    const size_t at = impl.queued.size();
    impl.queued.resize(at + need);
    std::memcpy(impl.queued.data() + at, &header, sizeof(header));
    uint8_t *to = impl.queued.data() + at + sizeof(header);
    const size_t keptHead = std::min(headSize, kept);
    if (keptHead > 0)
      std::memcpy(to, head, keptHead);
    if (kept > keptHead)
      std::memcpy(to + keptHead, body, kept - keptHead);
  }
  if (wasEmpty)
    impl.wake.notify_one();
  return true;
}

uint64_t PhPcapWriter::packets() const { return _impl->packets; }
uint64_t PhPcapWriter::bytes() const { return _impl->bytes; }
uint64_t PhPcapWriter::dropped() const { return _impl->dropped; }

std::string PhPcapWriter::error() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->error;
}

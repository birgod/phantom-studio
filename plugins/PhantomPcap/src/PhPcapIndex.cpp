#include "PhPcapIndex.hpp"

#include <core/PhLog.hpp>
#include "PhPcapReader.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
// Whichever comes first bounds what a seek has to read forward.
constexpr int64_t kEntryEveryNs = 1'000'000'000;
constexpr int64_t kEntryEveryBytes = 32 * 1024 * 1024;
} // namespace

struct PhPcapIndex::Impl {
  std::jthread thread;

  mutable std::mutex mutex;
  std::vector<Entry> entries;
  std::atomic<bool> complete{false};
  std::atomic<int64_t> durationNs{0};

  void scan(std::stop_token stop, const std::filesystem::path &path) {
    PhPcapReader reader;
    std::string why;
    if (!reader.open(path, why)) {
      // Whoever is playing it reports the same failure.
      complete = true;
      return;
    }
    PhPcapFrame frame;
    bool any = false;
    int64_t firstNs = 0;
    int64_t latestNs = 0;
    int64_t lastEntryNs = 0;
    int64_t lastEntryAt = 0;
    int64_t position = reader.tell();
    while (!stop.stop_requested() && reader.next(frame)) {
      latestNs = any ? std::max(latestNs, frame.timeNs) : frame.timeNs;
      if (!any)
        firstNs = latestNs;
      if (position >= 0 && (!any || latestNs - lastEntryNs >= kEntryEveryNs ||
                            position - lastEntryAt >= kEntryEveryBytes)) {
        std::lock_guard lock(mutex);
        entries.push_back({latestNs, position});
        lastEntryNs = latestNs;
        lastEntryAt = position;
      }
      any = true;
      position = reader.tell();
    }
    if (stop.stop_requested())
      return;
    durationNs = any ? latestNs - firstNs : 0;
    complete = true;
  }
};

PhPcapIndex::PhPcapIndex() : _impl(std::make_unique<Impl>()) {}
PhPcapIndex::~PhPcapIndex() { stop(); }

void PhPcapIndex::start(const std::filesystem::path &path) {
  stop();
  _impl->thread =
      std::jthread([impl = _impl.get(), path](std::stop_token stop) {
        impl->scan(stop, path);
      });
}

void PhPcapIndex::stop() {
  if (_impl->thread.joinable()) {
    _impl->thread.request_stop();
    _impl->thread.join();
  }
  std::lock_guard lock(_impl->mutex);
  _impl->entries.clear();
  _impl->complete = false;
  _impl->durationNs = 0;
}

std::optional<PhPcapIndex::Entry> PhPcapIndex::find(int64_t timeNs) const {
  std::lock_guard lock(_impl->mutex);
  auto after = std::upper_bound(
      _impl->entries.begin(), _impl->entries.end(), timeNs,
      [](int64_t time, const Entry &entry) { return time < entry.timeNs; });
  if (after == _impl->entries.begin())
    return std::nullopt;
  return *std::prev(after);
}

bool PhPcapIndex::complete() const { return _impl->complete; }
int64_t PhPcapIndex::durationNs() const { return _impl->durationNs; }

#include "os/PhFileWatcher.hpp"

#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

namespace fs = std::filesystem;

namespace {

// Stat-polling backend. Portable, needs no per-platform code, and is quiet
// enough for the handful of files a project's scripts amount to. A native
// backend (inotify / ReadDirectoryChangesW / FSEvents) can replace the polling
// loop without changing anything above it.
constexpr auto kPollInterval = std::chrono::milliseconds(400);

using FileTime = fs::file_time_type;

std::optional<FileTime> timestampOf(const fs::path &path) {
  std::error_code ec;
  const auto time = fs::last_write_time(path, ec);
  if (ec)
    return std::nullopt;
  return time;
}

} // namespace

struct PhFileWatcher::Impl {
  mutable std::mutex mutex;
  // Watched path -> last seen timestamp. A missing entry means "not seen yet",
  // which is how a file appearing later reports Created.
  std::map<std::string, std::optional<FileTime>> watched;
  std::map<std::string, PhFileEvent> pending;
  std::jthread thread;

  void scan() {
    std::lock_guard lock(mutex);
    for (auto &[path, previous] : watched) {
      const auto current = timestampOf(PhFilePath::resolve(path));
      if (current == previous)
        continue;

      PhFileChange change = PhFileChange::Modified;
      if (!previous.has_value())
        change = PhFileChange::Created;
      else if (!current.has_value())
        change = PhFileChange::Removed;

      previous = current;
      // Keyed by path: a burst of writes collapses into one event.
      pending[path] = PhFileEvent{path, change};
    }
  }
};

PhFileWatcher::PhFileWatcher() : _impl(std::make_unique<Impl>()) {
  _impl->thread = std::jthread([this](std::stop_token stop) {
    PhThread::setCurrentThreadName("PhFileWatcher");
    // Polling the disk for edits: it can always wait a moment.
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
    while (!stop.stop_requested()) {
      _impl->scan();
      std::this_thread::sleep_for(kPollInterval);
    }
  });
}

// The thread stops first: it reaches the watched files through _impl, which
// libc++'s unique_ptr empties before it destroys what it held.
PhFileWatcher::~PhFileWatcher() { _impl->thread = {}; }

bool PhFileWatcher::watch(const std::string &path) {
  if (path.empty())
    return false;
  std::lock_guard lock(_impl->mutex);
  // The first timestamp is the baseline, so merely starting to watch a file
  // never reports it as changed.
  _impl->watched.try_emplace(path, timestampOf(PhFilePath::resolve(path)));
  return true;
}

void PhFileWatcher::unwatch(const std::string &path) {
  std::lock_guard lock(_impl->mutex);
  _impl->watched.erase(path);
  _impl->pending.erase(path);
}

void PhFileWatcher::clear() {
  std::lock_guard lock(_impl->mutex);
  _impl->watched.clear();
  _impl->pending.clear();
}

bool PhFileWatcher::isWatching(const std::string &path) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->watched.contains(path);
}

size_t PhFileWatcher::watchCount() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->watched.size();
}

std::vector<PhFileEvent> PhFileWatcher::poll() {
  std::map<std::string, PhFileEvent> taken;
  {
    std::lock_guard lock(_impl->mutex);
    taken.swap(_impl->pending);
  }

  std::vector<PhFileEvent> events;
  events.reserve(taken.size());
  for (auto &[path, event] : taken)
    events.push_back(std::move(event));
  return events;
}

#include "os/PhFolderWatch.hpp"

#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <stop_token>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kInterval = 400ms;
// How long a file has to be left alone to be whole. An empty one is most often
// one whose writer has only just begun.
constexpr auto kQuiet = 350ms;
constexpr auto kQuietEmpty = 3s;
// One last written before this is not being written when we first look.
constexpr auto kOld = 3s;

char lower(char c) {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}
bool isDigit(char c) { return c >= '0' && c <= '9'; }

// The next letter's bytes, in UTF-8.
size_t nextLetter(std::string_view text, size_t at) {
  ++at;
  while (at < text.size() &&
         (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80)
    ++at;
  return at;
}

struct Stamp {
  std::uintmax_t size = 0;
  fs::file_time_type changed{};
  bool operator==(const Stamp &) const = default;
};

struct Entry {
  Stamp stamp;
  Clock::time_point since; // the stamp is as it is
  bool isWhole = false;
  bool isListed = false; // it was whole once
  bool wasThere = false; // when the folder was first read
};

} // namespace

struct PhFolderWatch::Impl {
  Settings settings;

  mutable std::mutex mutex;
  std::shared_ptr<const Listing> listing = std::make_shared<Listing>();
  std::vector<PhFileEvent> events;

  // The thread's own.
  std::map<std::string, Entry> entries; // by path
  bool wasRead = false;

  std::condition_variable_any wake;
  std::jthread thread;

  bool isWanted(const std::string &name) const {
    if (name.empty() || name.front() == '.' || name.starts_with("~$"))
      return false;
    const size_t dot = name.rfind('.');
    std::string extension =
        dot == std::string::npos ? std::string() : name.substr(dot + 1);
    std::ranges::transform(extension, extension.begin(), lower);
    for (const char *partial :
         {"part", "partial", "crdownload", "download", "tmp"})
      if (extension == partial)
        return false;
    if (!settings.extensions.empty() &&
        std::ranges::find(settings.extensions, extension) ==
            settings.extensions.end())
      return false;
    return settings.patterns.empty() ||
           std::ranges::any_of(settings.patterns, [&](const auto &pattern) {
             return matches(name, pattern);
           });
  }

  // What is in the folder now. False when it cannot be read to its end.
  template <typename Iterator>
  bool read(const fs::path &root, const std::stop_token &stop,
            std::map<std::string, std::pair<fs::path, Stamp>> &found,
            bool &isTooMany, std::error_code &error) const {
    // ⚠️ Asked by itself: the one below takes a folder it may not look into for
    // an empty one, which is right only of those inside.
    fs::directory_iterator(root, error);
    if (error)
      return false;
    Iterator it(root, fs::directory_options::skip_permission_denied, error);
    if (error)
      return false;
    for (const Iterator end; it != end; it.increment(error)) {
      if (error || stop.stop_requested())
        return false;
      const std::string name = PhFilePath::toUtf8(it->path().filename());
      // What cannot be asked is gone again, or a link to nowhere.
      std::error_code gone;
      if constexpr (std::is_same_v<Iterator, fs::recursive_directory_iterator>)
        if (name.starts_with('.') && it->is_directory(gone))
          it.disable_recursion_pending();
      if (!isWanted(name) || !it->is_regular_file(gone) || gone)
        continue;
      Stamp stamp;
      stamp.size = it->file_size(gone);
      if (!gone)
        stamp.changed = it->last_write_time(gone);
      if (gone)
        continue;
      if (found.size() >= MostFiles) {
        isTooMany = true;
        return true;
      }
      found.emplace(PhFilePath::shorten(PhFilePath::toUtf8(it->path())),
                    std::pair(it->path(), stamp));
    }
    return !error;
  }

  void scan(const std::stop_token &stop) {
    const fs::path root = PhFilePath::resolve(settings.path);
    std::map<std::string, std::pair<fs::path, Stamp>> found;
    bool isTooMany = false;
    std::error_code error;
    const bool isRead =
        settings.subfolders
            ? read<fs::recursive_directory_iterator>(root, stop, found,
                                                     isTooMany, error)
            : read<fs::directory_iterator>(root, stop, found, isTooMany, error);
    if (stop.stop_requested())
      return;
    if (!isRead) {
      say(error ? error.message() : std::string("It cannot be read."));
      return;
    }

    const auto now = Clock::now();
    const auto written = fs::file_time_type::clock::now();
    std::vector<std::pair<fs::file_time_type, PhFileEvent>> happened;
    bool isOther = !wasRead;
    for (auto it = entries.begin(); it != entries.end();) {
      // Of too many, another part may have been read this time.
      std::error_code gone;
      if (found.contains(it->first) ||
          (isTooMany && fs::exists(PhFilePath::resolve(it->first), gone))) {
        ++it;
        continue;
      }
      if (it->second.isListed) {
        happened.push_back(
            {fs::file_time_type::min(), {it->first, PhFileChange::Removed}});
        isOther = true;
      }
      it = entries.erase(it);
    }
    for (const auto &[path, file] : found) {
      const Stamp &stamp = file.second;
      const auto [it, isNew] = entries.try_emplace(path);
      Entry &entry = it->second;
      if (isNew) {
        entry.wasThere = !wasRead;
        entry.stamp = stamp;
        entry.since = now;
      } else if (entry.stamp != stamp) {
        entry.stamp = stamp;
        entry.since = now;
        entry.isWhole = false;
      }
      if (entry.isWhole)
        continue;
      const bool isLeftAlone =
          (isNew && entry.wasThere && written - stamp.changed > kOld) ||
          now - entry.since >= (stamp.size == 0 ? Clock::duration(kQuietEmpty)
                                                : Clock::duration(kQuiet));
      // Windows gives a file its whole size before it is copied, and nobody
      // may read it until then.
      if (!isLeftAlone || !std::ifstream(file.first, std::ios::binary))
        continue;
      entry.isWhole = true;
      isOther = true;
      const bool isKnown = std::exchange(entry.isListed, true);
      if (isKnown || !entry.wasThere || settings.tellExisting)
        happened.push_back(
            {stamp.changed,
             {path, isKnown ? PhFileChange::Modified : PhFileChange::Created}});
    }
    wasRead = true;

    std::ranges::stable_sort(happened, [](const auto &a, const auto &b) {
      return a.first != b.first ? a.first < b.first
                                : comesBefore(a.second.path, b.second.path);
    });
    std::shared_ptr<Listing> made;
    if (isOther) {
      made = std::make_shared<Listing>();
      for (const auto &[path, entry] : entries)
        if (entry.isListed)
          made->files.push_back({path, entry.stamp.size, entry.stamp.changed});
      std::ranges::sort(made->files, [](const File &a, const File &b) {
        return comesBefore(a.path, b.path);
      });
    }
    std::lock_guard lock(mutex);
    if (!made && (!listing->error.empty() || listing->isTooMany != isTooMany))
      made = std::make_shared<Listing>(*listing);
    if (made) {
      made->wasRead = true;
      made->error.clear();
      made->isTooMany = isTooMany;
      listing = std::move(made);
    }
    for (auto &[when, event] : happened)
      events.push_back(std::move(event));
  }

  void say(std::string error) {
    std::lock_guard lock(mutex);
    if (listing->error == error)
      return;
    auto made = std::make_shared<Listing>(*listing);
    made->error = std::move(error);
    listing = std::move(made);
  }
};

PhFolderWatch::PhFolderWatch(Settings settings)
    : _impl(std::make_unique<Impl>()) {
  _impl->settings = std::move(settings);
  _impl->thread = std::jthread([this](const std::stop_token &stop) {
    PhThread::setCurrentThreadName("PhFolderWatch");
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
    std::mutex waiting;
    std::unique_lock lock(waiting);
    while (!stop.stop_requested()) {
      _impl->scan(stop);
      _impl->wake.wait_for(lock, stop, kInterval, [] { return false; });
    }
  });
}

// The thread stops first: it reaches what it found through _impl, which
// libc++'s unique_ptr empties before it destroys what it held.
PhFolderWatch::~PhFolderWatch() { _impl->thread = {}; }

std::shared_ptr<const PhFolderWatch::Listing> PhFolderWatch::listing() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->listing;
}

std::vector<PhFileEvent> PhFolderWatch::poll() {
  std::lock_guard lock(_impl->mutex);
  return std::exchange(_impl->events, {});
}

bool PhFolderWatch::matches(std::string_view name, std::string_view pattern) {
  size_t n = 0, p = 0;
  // Where to go on from when it fits no longer: the last star, and one letter
  // more for it to stand for.
  size_t star = std::string_view::npos, from = 0;
  while (n < name.size()) {
    if (p < pattern.size() && pattern[p] == '*') {
      star = p++;
      from = n;
    } else if (p < pattern.size() && pattern[p] == '?') {
      n = nextLetter(name, n);
      ++p;
    } else if (p < pattern.size() && lower(pattern[p]) == lower(name[n])) {
      ++n;
      ++p;
    } else if (star != std::string_view::npos) {
      p = star + 1;
      n = ++from;
    } else {
      return false;
    }
  }
  while (p < pattern.size() && pattern[p] == '*')
    ++p;
  return p == pattern.size();
}

bool PhFolderWatch::comesBefore(std::string_view a, std::string_view b) {
  size_t i = 0, j = 0;
  while (i < a.size() && j < b.size()) {
    if (isDigit(a[i]) && isDigit(b[j])) {
      const auto number = [](std::string_view text, size_t &at) {
        while (at < text.size() && text[at] == '0')
          ++at;
        const size_t first = at;
        while (at < text.size() && isDigit(text[at]))
          ++at;
        return text.substr(first, at - first);
      };
      const std::string_view x = number(a, i), y = number(b, j);
      if (x.size() != y.size())
        return x.size() < y.size();
      if (x != y)
        return x < y;
      continue;
    }
    const auto x = static_cast<unsigned char>(lower(a[i++]));
    const auto y = static_cast<unsigned char>(lower(b[j++]));
    if (x != y)
      return x < y;
  }
  if (a.size() - i != b.size() - j)
    return a.size() - i < b.size() - j;
  return a < b; // they differ in their case, or in zeros
}

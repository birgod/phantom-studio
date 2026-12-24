#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

// Which things are there, picture after picture, by what tells them apart (a
// marker's id, a code's text). One missed in a picture or two has not gone: it
// goes once it has not been seen for a while. Times are the host clock's
// (PhHostClock), in nanoseconds.
template <typename Key> class PhCvPresence {
private:
  struct Seen {
    bool now = true;
    int64_t lastNs = 0;
  };
  std::map<Key, Seen> _things;
  std::deque<std::pair<Key, bool>> _news;

public:
  // What a picture shows, all of it.
  void see(const std::set<Key> &keys, int64_t timeNs) {
    for (auto &[key, seen] : _things)
      seen.now = keys.contains(key);
    for (const Key &key : keys) {
      const auto [at, isNew] = _things.try_emplace(key);
      at->second = {true, timeNs};
      if (isNew)
        _news.emplace_back(key, true);
    }
  }

  // Lets go of those not seen for longer than `graceNs`, and says which. One
  // the last picture showed stays for as long as there is no other picture.
  std::vector<Key> expire(int64_t timeNs, int64_t graceNs) {
    std::vector<Key> gone;
    for (const auto &[key, seen] : _things)
      if (!seen.now && timeNs - seen.lastNs > graceNs)
        gone.push_back(key);
    for (const Key &key : gone) {
      _things.erase(key);
      _news.emplace_back(key, false);
    }
    return gone;
  }

  // The next that came (true) or went (false), in the order they did.
  std::optional<std::pair<Key, bool>> takeNews() {
    if (_news.empty())
      return std::nullopt;
    auto news = std::move(_news.front());
    _news.pop_front();
    return news;
  }

  // Whether there is news to take, or something may yet go.
  bool isBusy() const {
    if (!_news.empty())
      return true;
    for (const auto &[key, seen] : _things)
      if (!seen.now)
        return true;
    return false;
  }

  void clear() {
    _things.clear();
    _news.clear();
  }
};

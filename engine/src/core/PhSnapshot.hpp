#pragma once

#include <memory>
#include <mutex>
#include <utility>

// A value one thread replaces whole and others read whole: a reader keeps the
// version it took for as long as it holds it, however often it is replaced
// meanwhile, so nothing it reads changes or goes away under it. What a
// resource hands to the threads that draw or play it.
//
// A mutex rather than std::atomic<std::shared_ptr>: not every standard library
// this builds with has the latter.
template <class T> class PhSnapshot {
public:
  PhSnapshot() = default;
  explicit PhSnapshot(std::shared_ptr<const T> value)
      : _value(std::move(value)) {}

  PhSnapshot(const PhSnapshot &) = delete;
  PhSnapshot &operator=(const PhSnapshot &) = delete;

  std::shared_ptr<const T> get() const {
    std::lock_guard lock(_mutex);
    return _value;
  }

  // The one replaced is let go after the lock: it may be the last owner of
  // something heavy to free (a GPU texture, a model session).
  void set(std::shared_ptr<const T> value) {
    {
      std::lock_guard lock(_mutex);
      _value.swap(value);
    }
  }

  // Only while it is `expected`; false when it is another by now.
  bool replace(const std::shared_ptr<const T> &expected,
               std::shared_ptr<const T> value) {
    {
      std::lock_guard lock(_mutex);
      if (_value != expected)
        return false;
      _value.swap(value);
    }
    return true;
  }

private:
  mutable std::mutex _mutex;
  std::shared_ptr<const T> _value;
};

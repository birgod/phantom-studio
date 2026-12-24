#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

// Work done one after another on a thread of its own, so that whoever asks for
// it never waits.
class PhWorkLine {
public:
  using Work = std::function<void(std::stop_token)>;

  PhWorkLine()
      : _thread([this](std::stop_token stop) { run(std::move(stop)); }) {}

  void add(Work work) {
    {
      std::lock_guard lock(_mutex);
      _waiting.push_back(std::move(work));
    }
    _wake.notify_one();
  }
  // In place of what waits and has not begun.
  void addInstead(Work work) {
    clear();
    add(std::move(work));
  }
  void clear() {
    std::deque<Work> dropped;
    std::lock_guard lock(_mutex);
    dropped.swap(_waiting);
  }

private:
  void run(std::stop_token stop) {
    while (true) {
      Work work;
      {
        std::unique_lock lock(_mutex);
        if (!_wake.wait(lock, stop, [this] { return !_waiting.empty(); }) ||
            stop.stop_requested())
          return;
        work = std::move(_waiting.front());
        _waiting.pop_front();
      }
      work(stop);
    }
  }

  std::mutex _mutex;
  std::condition_variable_any _wake;
  std::deque<Work> _waiting;
  std::jthread _thread; // last: it uses the others
};

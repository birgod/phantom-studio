#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

// A few threads for what takes longer than the time between two samples: a
// large picture's file is made in some 35 ms and read in 45, thirty a second.
// Whoever asks keeps the order, by waiting for the futures in it.
//
// They start with the first task, so a take without pictures has none. What
// has not begun when this goes is never done, and its future says so.
class PhSensorWorkers {
public:
  PhSensorWorkers();
  ~PhSensorWorkers();
  PhSensorWorkers(const PhSensorWorkers &) = delete;
  PhSensorWorkers &operator=(const PhSensorWorkers &) = delete;

  // As many tasks as keep all of them at work: each holds a whole picture, so
  // more is only memory.
  size_t most() const { return _count * 2; }

  template <typename Task>
  std::future<std::invoke_result_t<Task &>> start(Task task) {
    auto packaged =
        std::make_shared<std::packaged_task<std::invoke_result_t<Task &>()>>(
            std::move(task));
    auto future = packaged->get_future();
    add([packaged] { (*packaged)(); });
    return future;
  }

private:
  void add(std::function<void()> task);
  void run();

  size_t _count;
  std::mutex _mutex;
  std::condition_variable _wake;
  std::deque<std::function<void()>> _tasks;
  bool _isStopping = false;
  std::vector<std::thread> _threads;
};

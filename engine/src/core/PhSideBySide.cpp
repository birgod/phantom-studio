#include "core/PhSideBySide.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace {

// Threads taken now, of all callers.
std::atomic<int> &taken() {
  static std::atomic<int> count{0};
  return count;
}

bool takeOne() {
  static const int most =
      std::max(1, static_cast<int>(std::thread::hardware_concurrency()) / 2);
  if (taken().fetch_add(1) < most)
    return true;
  --taken();
  return false;
}

} // namespace

void phSideBySide(size_t count, const std::function<void(size_t)> &each) {
  std::atomic<size_t> next{0};
  std::mutex failing;
  std::exception_ptr failure;
  const auto work = [&] {
    for (size_t i = next++; i < count; i = next++) {
      try {
        each(i);
      } catch (...) {
        const std::lock_guard lock(failing);
        if (!failure)
          failure = std::current_exception();
      }
    }
  };
  {
    std::vector<std::jthread> others;
    while (others.size() + 1 < count && takeOne()) {
      try {
        others.emplace_back([&work] {
          work();
          --taken();
        });
      } catch (const std::system_error &) {
        // The system has none to give.
        --taken();
        break;
      }
    }
    work();
  }
  if (failure)
    std::rethrow_exception(failure);
}

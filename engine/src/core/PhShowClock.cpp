#include "core/PhShowClock.hpp"

#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace {
constexpr int64_t kNotDriven = -1;

struct Driven {
  std::atomic<int64_t> timeNs{kNotDriven};
  std::atomic<int64_t> patienceMs{30'000};
  std::mutex mutex;
  std::set<std::string> givenUp;
  std::vector<std::string> late;
};

Driven &driven() {
  static Driven instance;
  return instance;
}
} // namespace

int64_t PhShowClock::now() {
  const int64_t time = driven().timeNs.load(std::memory_order_acquire);
  return time == kNotDriven ? PhHostClock::now() : time;
}

bool PhShowClock::isDriven() {
  return driven().timeNs.load(std::memory_order_acquire) != kNotDriven;
}

void PhShowClock::drive(int64_t timeNs) {
  driven().timeNs.store(std::max<int64_t>(0, timeNs),
                        std::memory_order_release);
}

std::chrono::milliseconds PhShowClock::patience() {
  return std::chrono::milliseconds(driven().patienceMs.load());
}

void PhShowClock::setPatience(std::chrono::milliseconds patience) {
  driven().patienceMs.store(std::max<int64_t>(0, patience.count()));
}

bool PhShowClock::waitUntil(const std::string &what,
                            const std::function<bool()> &ready) {
  if (!isDriven())
    return true;
  auto &state = driven();
  bool patient = true;
  {
    std::lock_guard lock(state.mutex);
    patient = !state.givenUp.contains(what);
  }
  const auto until = std::chrono::steady_clock::now() + patience();
  while (!ready()) {
    if (!patient)
      return false;
    if (std::chrono::steady_clock::now() >= until) {
      PH_LOG_WARN("PhShowClock: {} was not ready for its frame after {} s",
                  what, patience().count() / 1000.0);
      std::lock_guard lock(state.mutex);
      state.givenUp.insert(what);
      state.late.push_back(what);
      return false;
    }
    std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  if (!patient) {
    std::lock_guard lock(state.mutex);
    state.givenUp.erase(what);
  }
  return true;
}

std::vector<std::string> PhShowClock::takeLate() {
  std::lock_guard lock(driven().mutex);
  return std::exchange(driven().late, {});
}

#include "core/PhShowClock.hpp"

#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"

#include <algorithm>
#include <atomic>
#include <memory>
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

// Both kept to the end of the process, as PhGpuServer::renderMutex() is and for
// its reason: the engine goes at exit after what was first reached while it
// ran, and unloads its scenes with a last step that asks for the time.
Driven &driven() {
  static auto *instance = new Driven;
  return *instance;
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

namespace {
struct Shared {
  std::mutex mutex;
  std::shared_ptr<const PhShowClock::Content> content;
};
Shared &shared() {
  static auto *instance = new Shared;
  return *instance;
}
} // namespace

int64_t PhShowClock::contentOrigin() {
  static const int64_t first = now();
  return first;
}

double PhShowClock::contentSeconds(int64_t showNs) {
  const int64_t origin = contentOrigin();
  if (!isDriven()) {
    std::shared_ptr<const Content> content;
    {
      std::lock_guard lock(shared().mutex);
      content = shared().content;
    }
    if (content)
      if (const auto seconds = (*content)(showNs))
        return *seconds;
  }
  return static_cast<double>(showNs - origin) * 1e-9;
}

void PhShowClock::shareContent(Content content) {
  auto given =
      content ? std::make_shared<const Content>(std::move(content)) : nullptr;
  std::lock_guard lock(shared().mutex);
  shared().content.swap(given);
}

namespace {
thread_local double tHeadStart = 0.0;
} // namespace

double PhShowClock::headStart() { return tHeadStart; }
PhShowClock::HeadStart::HeadStart(double seconds)
    : _before(std::exchange(tHeadStart, seconds)) {}
PhShowClock::HeadStart::~HeadStart() { tHeadStart = _before; }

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

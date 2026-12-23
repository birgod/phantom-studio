#include "gpu/PhGpuMeter.hpp"

#include "core/PhHostClock.hpp"
#include "core/PhStepProfile.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_timer.h>

namespace {

constexpr int64_t kSecond = 1'000'000'000;

struct Submission {
  std::shared_ptr<SDL_GPUDevice> device;
  SDL_GPUFence *fence = nullptr;
  int64_t submittedNs = 0;
  PhStepProfile::GpuShare share;
};

// Until the GPU has got to the fence.
//
// ⚠️ On Direct3D 12 not by SDL's wait: that holds the lock every submission
// takes for as long as it waits, and all scenes would stand still while the
// GPU works. It is asked instead, now and then, which takes none.
void waitFor(const Submission &submission) {
  SDL_GPUDevice *device = submission.device.get();
  if (std::string_view(SDL_GetGPUDeviceDriver(device)) == "direct3d12") {
    // No longer than that: a device that was lost never says it is done.
    const int64_t untilNs = PhHostClock::now() + 2 * kSecond;
    while (!SDL_QueryGPUFence(device, submission.fence) &&
           PhHostClock::now() < untilNs)
      SDL_DelayNS(250'000);
  }
  // Before it is given back in any case: see PhGpuFence.
  SDL_WaitForGPUFences(device, true, &submission.fence, 1);
}

struct Busy {
  int64_t fromNs = 0;
  int64_t toNs = 0;
};

class Meter {
public:
  std::atomic<int> watches{0};

  void begin() {
    std::lock_guard lock(_threadMutex);
    if (watches.fetch_add(1) > 0)
      return;
    {
      std::lock_guard state(_mutex);
      _busy.clear();
      _beganNs = PhHostClock::now();
    }
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }

  void end() {
    std::lock_guard lock(_threadMutex);
    if (watches.fetch_sub(1) > 1)
      return;
    // What was submitted by now is still waited for.
    _thread = {};
  }

  void add(Submission submission) {
    {
      std::lock_guard lock(_mutex);
      _waiting.push_back(std::move(submission));
    }
    _changed.notify_all();
  }

  void drain() {
    std::unique_lock lock(_mutex);
    while (!_waiting.empty() || _isWaiting) {
      // Submitted just as the last watch went: no thread is there for it.
      if (!_isRunning) {
        waitForFirst(lock);
        continue;
      }
      _changed.wait(lock);
    }
  }

  float load() {
    std::lock_guard lock(_mutex);
    const int64_t now = PhHostClock::now();
    const int64_t from = std::max(now - kSecond, _beganNs);
    if (now <= from)
      return 0.0f;
    int64_t busyNs = 0;
    for (const Busy &busy : _busy)
      busyNs += std::max<int64_t>(0, busy.toNs - std::max(busy.fromNs, from));
    return std::clamp(static_cast<float>(static_cast<double>(busyNs) /
                                         static_cast<double>(now - from)),
                      0.0f, 1.0f);
  }

private:
  std::mutex _threadMutex;
  std::jthread _thread;

  std::mutex _mutex;
  std::condition_variable_any _changed;
  std::deque<Submission> _waiting;
  bool _isWaiting = false; // for one no longer in the queue
  bool _isRunning = false;
  std::deque<Busy> _busy; // of the last second
  int64_t _beganNs = 0;
  int64_t _lastEndNs = 0;

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("PhGpuMeter");
    std::unique_lock lock(_mutex);
    _isRunning = true;
    while (_changed.wait(lock, stop, [this] { return !_waiting.empty(); }))
      waitForFirst(lock);
    while (!_waiting.empty())
      waitForFirst(lock);
    _isRunning = false;
    _changed.notify_all();
  }

  void waitForFirst(std::unique_lock<std::mutex> &lock) {
    Submission first = std::move(_waiting.front());
    _waiting.pop_front();
    _isWaiting = true;
    lock.unlock();
    waitFor(first);
    const int64_t now = PhHostClock::now();
    SDL_ReleaseGPUFence(first.device.get(), first.fence);
    first.device.reset();
    lock.lock();
    const Busy busy{std::max(_lastEndNs, first.submittedNs), now};
    _lastEndNs = now;
    _busy.push_back(busy);
    while (_busy.front().toNs < now - kSecond)
      _busy.pop_front();
    _isWaiting = false;
    lock.unlock();
    first.share.add(busy.toNs - busy.fromNs);
    _changed.notify_all();
    lock.lock();
  }
};

Meter &meter() {
  static Meter it;
  return it;
}

} // namespace

PhGpuMeter::Watch::Watch() { meter().begin(); }
PhGpuMeter::Watch::~Watch() { meter().end(); }

bool PhGpuMeter::isWatched() {
  return meter().watches.load(std::memory_order_relaxed) > 0;
}

float PhGpuMeter::load() { return isWatched() ? meter().load() : -1.0f; }

bool PhGpuMeter::submit(const std::shared_ptr<SDL_GPUDevice> &device,
                        SDL_GPUCommandBuffer *commands) {
  if (!device || !isWatched())
    return SDL_SubmitGPUCommandBuffer(commands);
  const int64_t now = PhHostClock::now();
  SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
  if (!fence)
    return false;
  meter().add({device, fence, now, PhStepProfile::gpuShare()});
  return true;
}

SDL_GPUFence *
PhGpuMeter::submitWithFence(const std::shared_ptr<SDL_GPUDevice> &device,
                            SDL_GPUCommandBuffer *commands) {
  const int64_t now = PhHostClock::now();
  SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
  // The caller's fence is the caller's to wait for: two threads on one may
  // leave one of them waiting for good (Direct3D 12 wakes one). An empty
  // submission right behind ends as this one does.
  if (fence && device && isWatched())
    if (SDL_GPUCommandBuffer *marker =
            SDL_AcquireGPUCommandBuffer(device.get()))
      if (SDL_GPUFence *behind =
              SDL_SubmitGPUCommandBufferAndAcquireFence(marker))
        meter().add({device, behind, now, PhStepProfile::gpuShare()});
  return fence;
}

void PhGpuMeter::drain() { meter().drain(); }

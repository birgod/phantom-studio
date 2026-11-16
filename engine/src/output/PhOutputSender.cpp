#include "output/PhOutputSender.hpp"

#include "os/PhThread.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace {

// How often the thread wakes with no frame to send. Sound is drained on these,
// so it is short enough not to starve a tap and long enough to cost nothing.
constexpr auto kIdleTick = std::chrono::milliseconds(5);

} // namespace

struct PhOutputSender::Impl {
  // A frame the GPU wrote, borrowed from whatever read it back.
  struct Frame {
    const uint8_t *pixels = nullptr;
    int width = 0;
    int height = 0;
    uint32_t slot = 0;
  };

  std::jthread thread;
  FrameFn onFrame;
  TickFn onTick;

  mutable std::mutex mutex; // frame bookkeeping; held briefly
  std::condition_variable wake;
  // Held around the callbacks rather than `mutex`: a send blocks for a frame
  // period, and holding the bookkeeping lock across it would put the producer
  // right back where it started.
  std::mutex callbackMutex;

  std::optional<Frame> queued; // ready to send (newest wins)
  std::optional<Frame> taken;  // handed to a puller, still being read
  std::vector<uint32_t> released;
  uint64_t dropped = 0;

  // Caller holds `mutex`.
  void retire(std::optional<Frame> &frame) {
    if (frame)
      released.push_back(frame->slot);
    frame.reset();
  }

  void run(std::stop_token stop) {
    for (;;) {
      std::optional<Frame> frame;
      {
        std::unique_lock lock(mutex);
        wake.wait_for(lock, kIdleTick, [&] {
          return queued.has_value() || stop.stop_requested();
        });
        if (stop.stop_requested())
          break;
        frame.swap(queued);
      }

      {
        std::lock_guard callbackLock(callbackMutex);
        if (frame && onFrame)
          onFrame(frame->pixels, frame->width, frame->height);
        if (onTick)
          onTick();
      }

      if (frame) {
        std::lock_guard lock(mutex);
        retire(frame);
      }
    }
  }
};

PhOutputSender::PhOutputSender() : _impl(std::make_unique<Impl>()) {}

PhOutputSender::~PhOutputSender() { stop(); }

void PhOutputSender::start(const std::string &name, FrameFn onFrame,
                           TickFn onTick) {
  if (_impl->thread.joinable())
    return;
  _impl->onFrame = std::move(onFrame);
  _impl->onTick = std::move(onTick);
  _impl->thread = std::jthread([this, name](std::stop_token stop) {
    PhThread::setCurrentThreadName(name);
    // This thread has a deadline it does not set: a device period. It spends
    // almost all of it blocked, and the work between two blocks is small, so
    // being scheduled late is the only way it misses.
    //
    // ⚠️ Asking is all this is: a desktop Linux refuses to raise a thread's
    // priority (see PhThread). What keeps this thread on time there is that the
    // background workers are lowered, and that it has nothing else to do.
    PhThread::setCurrentThreadPriority(PhThread::Priority::High);
    _impl->run(std::move(stop));
  });
}

void PhOutputSender::stop() {
  if (!_impl)
    return;
  if (_impl->thread.joinable()) {
    _impl->thread.request_stop();
    _impl->wake.notify_all();
    _impl->thread.join();
  }

  std::lock_guard lock(_impl->mutex);
  _impl->retire(_impl->taken);
  _impl->retire(_impl->queued);
}

bool PhOutputSender::isRunning() const { return _impl->thread.joinable(); }

void PhOutputSender::submit(const uint8_t *pixels, int width, int height,
                            uint32_t slot) {
  if (!pixels)
    return;
  std::lock_guard lock(_impl->mutex);
  if (_impl->queued) {
    ++_impl->dropped; // newest wins: the device is behind the scene
    _impl->retire(_impl->queued);
  }
  _impl->queued = Impl::Frame{pixels, width, height, slot};
  _impl->wake.notify_one();
}

void PhOutputSender::collectReleased(
    const std::function<void(uint32_t)> &release) {
  std::vector<uint32_t> slots;
  {
    std::lock_guard lock(_impl->mutex);
    slots.swap(_impl->released);
  }
  if (!release)
    return;
  for (const uint32_t slot : slots)
    release(slot);
}

const uint8_t *PhOutputSender::takeLatest(int &width, int &height,
                                          bool *changed) {
  std::lock_guard lock(_impl->mutex);
  if (changed)
    *changed = false;
  if (_impl->queued) {
    // The one handed out before is finished the moment a newer one replaces it:
    // the contract is "valid until the next call".
    _impl->retire(_impl->taken);
    _impl->taken.swap(_impl->queued);
    _impl->queued.reset();
    if (changed)
      *changed = true;
  }
  if (!_impl->taken)
    return nullptr;
  width = _impl->taken->width;
  height = _impl->taken->height;
  return _impl->taken->pixels;
}

void PhOutputSender::withSenderParked(const std::function<void()> &fn) {
  if (!fn)
    return;
  std::lock_guard callbackLock(_impl->callbackMutex);
  fn();
}

uint64_t PhOutputSender::droppedFrames() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->dropped;
}

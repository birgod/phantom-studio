#include "PhOutputSender.hpp"
#include "PhThread.hpp"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace {

// One picture each: the one the GPU will write next, the one it is writing now,
// the one waiting to be sent, and the one being sent. A fifth would only let
// the producer run further ahead of a device that is already behind, and these
// are whole frames -- 8 MB apiece at 1080p.
constexpr size_t kMaxBuffers = 4;

// How often the thread wakes with no frame to send. Sound is drained on these,
// so it is short enough not to starve a tap and long enough to cost nothing.
constexpr auto kIdleTick = std::chrono::milliseconds(5);

} // namespace

struct PhOutputSender::Impl {
  struct Buffer {
    std::vector<uint8_t> pixels;
    int width = 0;
    int height = 0;
  };

  std::jthread thread;
  FrameFn onFrame;
  TickFn onTick;

  mutable std::mutex mutex; // buffer bookkeeping; held briefly
  std::condition_variable wake;
  // Held around the callbacks rather than `mutex`: a send blocks for a frame
  // period, and holding the bookkeeping lock across it would put the main
  // thread's acquire right back where it started.
  std::mutex callbackMutex;

  std::vector<std::unique_ptr<Buffer>> free;
  size_t created = 0;
  std::unique_ptr<Buffer> readback;   // the GPU's next destination
  std::unique_ptr<Buffer> completing; // being filled by the read-back now
  std::unique_ptr<Buffer> queued;     // ready to send (newest wins)
  // The fourth buffer when a consumer pulls: what takeLatest() handed out and
  // the caller may still be reading.
  std::unique_ptr<Buffer> taken;
  uint64_t dropped = 0;

  // Caller holds `mutex`.
  std::unique_ptr<Buffer> takeFree(size_t bytes) {
    std::unique_ptr<Buffer> buffer;
    if (!free.empty()) {
      buffer = std::move(free.back());
      free.pop_back();
    } else if (created < kMaxBuffers) {
      buffer = std::make_unique<Buffer>();
      ++created;
    } else {
      return nullptr;
    }
    if (buffer->pixels.size() != bytes)
      buffer->pixels.assign(bytes, 0);
    return buffer;
  }

  void recycle(std::unique_ptr<Buffer> buffer) {
    if (buffer)
      free.push_back(std::move(buffer));
  }

  void run(std::stop_token stop) {
    for (;;) {
      std::unique_ptr<Buffer> frame;
      {
        std::unique_lock lock(mutex);
        wake.wait_for(lock, kIdleTick, [&] {
          return queued != nullptr || stop.stop_requested();
        });
        if (stop.stop_requested())
          break;
        frame = std::move(queued); // the fourth buffer: the thread holds it
      }

      {
        std::lock_guard callbackLock(callbackMutex);
        if (frame && onFrame)
          onFrame(frame->pixels.data(), frame->width, frame->height);
        if (onTick)
          onTick();
      }

      if (frame) {
        std::lock_guard lock(mutex);
        recycle(std::move(frame));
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
    // almost all of it blocked, and the work between two blocks is a memcpy and
    // an API call, so being scheduled late is the only way it misses.
    //
    // ⚠️ Asking is all this is: a desktop Linux refuses to raise a thread's
    // priority (see PhThread). What keeps this thread on time there is that the
    // background workers are lowered, and that it has nothing else to do.
    PhThread::setCurrentThreadPriority(PhThread::Priority::High);
    _impl->run(std::move(stop));
  });
}

void PhOutputSender::stop() {
  if (!_impl || !_impl->thread.joinable())
    return;
  _impl->thread.request_stop();
  _impl->wake.notify_all();
  _impl->thread.join();

  std::lock_guard lock(_impl->mutex);
  _impl->recycle(std::move(_impl->taken));
  _impl->recycle(std::move(_impl->queued));
  _impl->recycle(std::move(_impl->completing));
  _impl->recycle(std::move(_impl->readback));
}

bool PhOutputSender::isRunning() const { return _impl->thread.joinable(); }

uint8_t *PhOutputSender::acquireReadbackBuffer(size_t bytes) {
  std::lock_guard lock(_impl->mutex);
  // Taken before anything is rotated: with nothing free the sender is behind,
  // and the honest answer is to skip this frame rather than to disturb the one
  // the GPU is already filling.
  auto next = _impl->takeFree(bytes);
  if (!next)
    return nullptr;

  // Whatever was still `completing` was never published -- the read-back had
  // not primed yet -- so it holds nothing worth keeping.
  _impl->recycle(std::move(_impl->completing));
  _impl->completing = std::move(_impl->readback);
  _impl->readback = std::move(next);
  return _impl->readback->pixels.data();
}

void PhOutputSender::publishReadback(int width, int height) {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->completing)
    return;
  _impl->completing->width = width;
  _impl->completing->height = height;
  if (_impl->queued) {
    ++_impl->dropped; // newest wins: the device is behind the scene
    _impl->recycle(std::move(_impl->queued));
  }
  _impl->queued = std::move(_impl->completing);
  _impl->wake.notify_one();
}

const uint8_t *PhOutputSender::takeLatest(int &width, int &height) {
  std::lock_guard lock(_impl->mutex);
  if (_impl->queued) {
    // The one handed out before is free the moment a newer one replaces it:
    // the contract is "valid until the next call".
    _impl->recycle(std::move(_impl->taken));
    _impl->taken = std::move(_impl->queued);
  }
  if (!_impl->taken)
    return nullptr;
  width = _impl->taken->width;
  height = _impl->taken->height;
  return _impl->taken->pixels.data();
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

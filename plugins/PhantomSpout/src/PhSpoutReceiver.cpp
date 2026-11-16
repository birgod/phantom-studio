#include "PhSpoutReceiver.hpp"

#include <core/PhLog.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <os/PhThread.hpp>
#include "PhSpoutBridge.hpp"

#include <array>
#include <mutex>
#include <thread>

#include <SpoutDX.h>

namespace {

// Three: the one being shown, the one queued behind it, and the one being
// written.
constexpr size_t kRingSize = 3;

// How often a connected sender is asked for a frame. Spout signals a new frame
// by a semaphore count, not an event, so it is polled; asking costs a shared
// memory read and a mutex, and a millisecond keeps the latency under one.
constexpr LONGLONG kConnectedPollMs = 1;
// A sender that does not count frames cannot say whether it has drawn a new
// one, so every poll copies: paced to about twice a display's rate instead.
constexpr LONGLONG kUncountedPollMs = 8;
// Nothing connected: look for the sender now and then.
constexpr LONGLONG kIdlePollMs = 100;

// Sleeps of a millisecond, which Sleep() only gives with the system timer
// raised for everyone. A high-resolution waitable timer gives them to this
// thread alone (Windows 10 1803 and later).
class Waiter {
public:
  Waiter() {
    _timer = CreateWaitableTimerExW(nullptr, nullptr,
                                    CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                    TIMER_ALL_ACCESS);
  }
  ~Waiter() {
    if (_timer)
      CloseHandle(_timer);
  }
  void wait(LONGLONG ms) {
    if (!_timer) {
      Sleep(static_cast<DWORD>(ms));
      return;
    }
    LARGE_INTEGER due;
    due.QuadPart = -ms * 10000; // relative, in 100 ns units
    if (SetWaitableTimer(_timer, &due, 0, nullptr, nullptr, FALSE))
      WaitForSingleObject(_timer, INFINITE);
  }

private:
  HANDLE _timer = nullptr;
};

} // namespace

struct PhSpoutReceiver::Impl {
  std::string senderName;
  std::jthread thread;

  // The bridges one sender's frames go through. Replaced whole when the sender
  // changes size or format.
  struct Ring {
    std::array<std::unique_ptr<PhSpoutBridge>, kRingSize> slots;
  };

  mutable std::mutex mutex;
  Frame latest;
  bool connected = false;
  std::string connectedName;

  static std::shared_ptr<Ring> createRing(ID3D11Device *device,
                                          spoutDX &spout) {
    const uint32_t width = spout.GetSenderWidth();
    const uint32_t height = spout.GetSenderHeight();
    const DXGI_FORMAT format = spout.GetSenderFormat();
    if (PhSpoutD3D11::engineFormat(format) == PhGpuTextureFormat::Unknown) {
      PH_LOG_WARN("PhantomSpout: '{}' sends DXGI format {}, which is not "
                  "received here",
                  spout.GetSenderName(), static_cast<int>(format));
      return nullptr;
    }
    auto ring = std::make_shared<Ring>();
    for (auto &slot : ring->slots) {
      slot = PhSpoutBridge::create(device, width, height, format,
                                   PhGpuTextureUsage::Sampler);
      if (!slot)
        return nullptr;
    }
    PH_LOG_INFO("PhantomSpout: receiving '{}' ({}x{})", spout.GetSenderName(),
                width, height);
    return ring;
  }

  void setConnected(bool isConnected, const char *name) {
    std::lock_guard lock(mutex);
    connected = isConnected;
    connectedName = isConnected && name ? name : "";
  }

  void receiveLoop(std::stop_token stop) {
    PhThread::setCurrentThreadName("PhSpoutReceiver");
    auto device = PhSpoutD3D11::createDevice();
    if (!device)
      return;

    spoutDX spout;
    // Our device, so SpoutDX never makes one of its own on an adapter of its
    // choosing -- and never switches adapter behind our back.
    spout.OpenDirectX11(device.Get());
    spout.SetReceiverName(senderName.empty() ? nullptr : senderName.c_str());

    Waiter waiter;
    std::shared_ptr<Ring> ring;
    size_t next = 0;
    uint64_t count = 0;
    long lastFrameNumber = 0;

    while (!stop.stop_requested()) {
      PhSpoutBridge *target = ring ? ring->slots[next].get() : nullptr;
      // SpoutDX copies into the texture inside ReceiveTexture, so the bridge
      // is ours from before the call until after it.
      if (target && !target->lock()) {
        waiter.wait(kConnectedPollMs);
        continue;
      }
      ID3D11Texture2D *texture = target ? target->d3d11() : nullptr;
      const bool received = spout.ReceiveTexture(&texture);
      // Read even when nothing was received: it is also what clears the flag
      // ReceiveTexture raised, and until it is cleared nothing is copied.
      const bool updated = spout.IsUpdated();
      // Whether a copy happened is told by the sender's frame number moving,
      // not by IsFrameNew(): that keeps its last value when the sender's
      // texture could not be locked this time, and publishing the slot then
      // would show a frame three behind. A sender that counts nothing (zero
      // throughout) is copied on every call, so every call is new.
      const long frameNumber = spout.GetSenderFrame();
      const bool counted = spout.IsFrameCountEnabled() && frameNumber > 0;
      const bool copied = received && !updated && target &&
                          (!counted || frameNumber != lastFrameNumber);
      if (copied)
        lastFrameNumber = frameNumber;
      if (target)
        target->unlock();

      if (updated) {
        // A new sender, or this one at a new size or format. Its first frame
        // is copied on the next poll, into the new ring.
        ring = createRing(device.Get(), spout);
        next = 0;
        lastFrameNumber = 0;
      } else if (copied) {
        std::lock_guard lock(mutex);
        // Aliased to the ring, so a frame being shown keeps every bridge -- and
        // the Direct3D 11 textures under them -- alive with it.
        latest.texture = std::shared_ptr<PhGpuTexture>(ring, &target->engine());
        latest.count = ++count;
        next = (next + 1) % kRingSize;
      }

      setConnected(received || updated, spout.GetSenderName());
      if (!received && !updated)
        waiter.wait(kIdlePollMs);
      else
        waiter.wait(counted ? kConnectedPollMs : kUncountedPollMs);
    }

    spout.ReleaseReceiver();
    spout.CloseDirectX11();
    setConnected(false, nullptr);
  }
};

PhSpoutReceiver::PhSpoutReceiver(std::string senderName)
    : _impl(std::make_unique<Impl>()) {
  _impl->senderName = std::move(senderName);
  auto *impl = _impl.get();
  _impl->thread =
      std::jthread([impl](std::stop_token stop) { impl->receiveLoop(stop); });
}

PhSpoutReceiver::~PhSpoutReceiver() {
  // The thread drives the device the ring was made on; it stops first.
  if (_impl->thread.joinable()) {
    _impl->thread.request_stop();
    _impl->thread.join();
  }
}

PhSpoutReceiver::Frame PhSpoutReceiver::latest() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->latest;
}

bool PhSpoutReceiver::isConnected() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->connected;
}

std::string PhSpoutReceiver::connectedName() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->connectedName;
}

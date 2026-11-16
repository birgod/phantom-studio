#include "PhSyphonReceiver.hpp"

#include <core/PhLog.hpp>
#include <os/PhThread.hpp>
#include "PhSyphonServers.hpp"
#include "PhSyphonSurface.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

#import <Syphon/SyphonClientBase.h>
#import <Syphon/SyphonServerDirectory.h>
#import <Syphon/SyphonSubclassing.h>

namespace {

// How often the connection is looked after when no frame wakes the thread: a
// server looked for, or a lost one noticed.
constexpr auto kWatchInterval = std::chrono::milliseconds(100);

} // namespace

struct PhSyphonReceiver::Impl {
  std::string selection;
  std::jthread thread;

  // Raised by Syphon's frame handler, taken by the thread. The handler does
  // nothing more: asking the client for its surface there could deadlock
  // against stopping it, which holds the client's lock while it waits for the
  // handler to return.
  std::mutex wakeMutex;
  std::condition_variable_any wake;
  bool frameArrived = false;

  // Written on the thread, read by the render side.
  mutable std::mutex mutex;
  Frame latest;
  uint64_t count = 0;
  bool connected = false;
  std::string connectedName;

  // The surface `latest` is over, to tell a new one by. Held, so that its ID
  // cannot be given to another surface while it is compared against. The
  // thread's alone.
  IOSurfaceRef surface = nullptr;

  ~Impl() {
    if (surface)
      CFRelease(surface);
  }

  void notifyFrame() {
    {
      std::lock_guard lock(wakeMutex);
      frameArrived = true;
    }
    wake.notify_one();
  }

  bool takeFrame() {
    std::lock_guard lock(wakeMutex);
    return std::exchange(frameArrived, false);
  }

  void receiveFrame(SyphonClientBase *client) {
    // Retained for us, and the server's current one: it may have published
    // several frames since the message that brought us here.
    IOSurfaceRef next = [client newSurface];
    if (!next)
      return;
    std::shared_ptr<PhGpuTexture> texture;
    if (surface && IOSurfaceGetID(surface) == IOSurfaceGetID(next)) {
      CFRelease(next);
    } else {
      texture = PhSyphonSurface::open(next, PhGpuTextureUsage::Sampler);
      if (!texture) {
        CFRelease(next);
        return;
      }
      if (surface)
        CFRelease(surface);
      surface = next;
    }
    std::lock_guard lock(mutex);
    if (texture) {
      latest.texture = std::move(texture);
      PH_LOG_INFO("PhantomSyphon: receiving '{}' ({}x{})", connectedName,
                  IOSurfaceGetWidth(surface), IOSurfaceGetHeight(surface));
    }
    latest.count = ++count;
  }

  void setConnected(bool isConnected, std::string name) {
    std::lock_guard lock(mutex);
    connected = isConnected;
    connectedName = std::move(name);
  }

  // The first server the selection matches, as the directory describes it.
  NSDictionary *findServer(std::string &displayName) const {
    for (NSDictionary *description in
         [[SyphonServerDirectory sharedDirectory] servers]) {
      const auto server = PhSyphonServers::fromDescription(description);
      if (server.matches(selection)) {
        displayName = server.displayName();
        return description;
      }
    }
    return nil;
  }

  SyphonClientBase *connect() {
    std::string name;
    NSDictionary *description = findServer(name);
    if (!description)
      return nil;
    setConnected(true, name);
    Impl *impl = this;
    SyphonClientBase *client =
        [[SyphonClientBase alloc] initWithServerDescription:description
                                                    options:nil
                                            newFrameHandler:^(id) {
                                              impl->notifyFrame();
                                            }];
    if (!client) {
      setConnected(false, {});
      return nil;
    }
    // A server that is not drawing sends no message; what it drew last is
    // there all the same.
    receiveFrame(client);
    return client;
  }

  void receiveLoop(std::stop_token stop) {
    PhThread::setCurrentThreadName("PhSyphonReceiver");
    SyphonClientBase *client = nil;

    while (!stop.stop_requested()) {
      @autoreleasepool {
        if (client && !client.isValid) {
          // The server went away. Its last frame stays shown.
          [client stop];
          client = nil;
          setConnected(false, {});
        }
        if (!client)
          client = connect();
        if (client && takeFrame())
          receiveFrame(client);
      }
      // Woken by a frame; otherwise now and then, to look after the
      // connection.
      std::unique_lock lock(wakeMutex);
      wake.wait_for(lock, stop, kWatchInterval,
                    [this] { return frameArrived; });
    }

    @autoreleasepool {
      // Waits out a frame message being handled: none arrives after this.
      [client stop];
      client = nil;
    }
    setConnected(false, {});
  }
};

PhSyphonReceiver::PhSyphonReceiver(std::string selection)
    : _impl(std::make_unique<Impl>()) {
  _impl->selection = std::move(selection);
  auto *impl = _impl.get();
  _impl->thread =
      std::jthread([impl](std::stop_token stop) { impl->receiveLoop(stop); });
}

PhSyphonReceiver::~PhSyphonReceiver() {
  // The client's handler calls into Impl; the thread lets it go before Impl
  // goes.
  if (_impl->thread.joinable()) {
    _impl->thread.request_stop();
    _impl->thread.join();
  }
}

PhSyphonReceiver::Frame PhSyphonReceiver::latest() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->latest;
}

bool PhSyphonReceiver::isConnected() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->connected;
}

std::string PhSyphonReceiver::connectedName() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->connectedName;
}

#include "resource/device/PhRfidReaderResource.hpp"

#include "core/PhLog.hpp"
#include "device/rfid/PhRfidAccess.hpp"
#include "device/rfid/PhRfidReader.hpp"
#include "reflection/PhReflection.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// How long one poll blocks before the loop looks at its mailbox again.
//
// It is the upper bound on how long a memory request waits before it starts,
// so it cannot be long; it is also how often an idle reader is asked, so it
// cannot be tiny. A card write that occasionally takes an extra tenth of a
// second is the kind of fault nobody traces back to a constant, which is why
// this is the only place the number appears.
constexpr auto kPollTimeout = std::chrono::milliseconds(100);

// Arrivals and departures kept on the Tag sensor: a graph that steps slower
// than cards are tapped still sees each one.
constexpr size_t kTagHistory = 64;

} // namespace

struct PhRfidReaderResource::Impl {
  // One in-flight call to run(). Shared with the loop so that abandoning it
  // (the reader closed first) and completing it look the same to the waiter.
  struct Request {
    std::function<void(PhRfidReader &)> fn;
    bool done = false;
    bool ran = false;
  };

  // The service. Holds the reader state weakly: a consumer may keep the
  // service after the device is gone, and then simply gets "not open".
  class Access : public PhRfidAccess {
  public:
    explicit Access(std::weak_ptr<Impl> impl)
        : PhRfidAccess("Access"), _impl(std::move(impl)) {}

    bool currentTag(PhRfidTag &tag) const override {
      auto impl = _impl.lock();
      if (!impl)
        return false;
      std::lock_guard<std::mutex> lock(impl->mutex);
      if (!impl->present)
        return false;
      tag = impl->current;
      return true;
    }

    bool run(const std::function<void(PhRfidReader &)> &request) override {
      auto impl = _impl.lock();
      return impl && impl->run(request);
    }

  private:
    std::weak_ptr<Impl> _impl;
  };

  PhRfidReaderResource *owner = nullptr;
  std::shared_ptr<PhTagSensor> tag =
      std::make_shared<PhTagSensor>("Tag", kTagHistory);

  std::mutex mutex;
  std::condition_variable_any wake; // a request was asked for
  std::condition_variable finished; // a request completed or was abandoned
  std::vector<std::shared_ptr<Request>> requests;
  PhRfidReader *handle = nullptr; // the open reader, for run() on the loop
  std::thread::id loopThread;
  PhRfidTag current;
  bool present = false;

  bool run(const std::function<void(PhRfidReader &)> &request) {
    if (!request)
      return false;
    std::unique_lock<std::mutex> lock(mutex);
    if (!handle)
      return false;
    // Called from the loop's own thread (a tag consumer that answers at once):
    // queueing would wait for a loop that is waiting for us.
    if (loopThread == std::this_thread::get_id()) {
      PhRfidReader *reader = handle;
      lock.unlock();
      request(*reader);
      return true;
    }
    auto pending = std::make_shared<Request>();
    pending->fn = request;
    requests.push_back(pending);
    wake.notify_all();
    finished.wait(lock, [&] { return pending->done; });
    return pending->ran;
  }

  void publish(bool arrived, const PhRfidTag &which) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      present = arrived;
      if (arrived)
        current = which;
    }
    PhTagFrame frame;
    frame.present = arrived;
    frame.tag = which;
    tag->publish(std::move(frame));
  }

  // Release whoever waits on a request that will now not run.
  void abandonRequests() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      for (auto &request : requests)
        request->done = true; // `ran` stays false: the caller sees failure
      requests.clear();
    }
    finished.notify_all();
  }

  // Drop the handle. A tag still in the field is reported gone: nobody is
  // watching it any more, and a consumer must not keep thinking it is there.
  void close(std::unique_ptr<PhRfidReader> &reader) {
    PhRfidTag last;
    bool wasPresent;
    {
      std::lock_guard<std::mutex> lock(mutex);
      handle = nullptr;
      wasPresent = present;
      last = current;
    }
    abandonRequests();
    reader.reset();
    if (wasPresent)
      publish(false, last);
  }
};

namespace {

// The open reader, on its thread: the mailbox first, then one poll of the
// field. The order is PhSceneRuntime's -- work handed in from outside must not
// wait behind the step.
class ReaderDriver final : public PhDeviceResource::Driver {
public:
  using Impl = PhRfidReaderResource::Impl;

  ReaderDriver(Impl &impl, std::unique_ptr<PhRfidReader> reader)
      : _impl(impl), _reader(std::move(reader)) {
    std::lock_guard<std::mutex> lock(_impl.mutex);
    _impl.loopThread = std::this_thread::get_id();
    _impl.handle = _reader.get();
  }
  ~ReaderDriver() override { _impl.close(_reader); }

  bool pump(std::chrono::milliseconds) override {
    for (;;) {
      std::shared_ptr<Impl::Request> request;
      {
        std::lock_guard<std::mutex> lock(_impl.mutex);
        if (_impl.requests.empty())
          break;
        request = _impl.requests.front();
        _impl.requests.erase(_impl.requests.begin());
      }
      request->fn(*_reader);
      {
        std::lock_guard<std::mutex> lock(_impl.mutex);
        request->done = true;
        request->ran = true;
      }
      _impl.finished.notify_all();
    }

    bool wasPresent;
    PhRfidTag last;
    {
      std::lock_guard<std::mutex> lock(_impl.mutex);
      wasPresent = _impl.present;
      last = _impl.current;
    }
    const auto pollStart = Clock::now();
    bool changed = false;
    if (!wasPresent) {
      PhRfidTag arrived;
      if ((changed = _reader->waitInsertion(kPollTimeout, arrived)))
        _impl.publish(true, arrived);
    } else if ((changed = _reader->waitRemoval(kPollTimeout))) {
      _impl.publish(false, last);
    }
    // ⚠️ A poll that came back early with nothing still takes its full time.
    // A reader that fails at once -- a card it sees but cannot identify, an
    // exception on every call -- otherwise turns this into a spin: 744 tries
    // and as many log lines in a quarter of a second on an RC-S300. A request
    // still ends the wait.
    if (!changed) {
      std::unique_lock<std::mutex> lock(_impl.mutex);
      _impl.wake.wait_until(lock, pollStart + kPollTimeout,
                            [&] { return !_impl.requests.empty(); });
    }
    return true;
  }

private:
  Impl &_impl;
  std::unique_ptr<PhRfidReader> _reader;
};

} // namespace

PhRfidReaderResource::PhRfidReaderResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->tag});
  setServices({std::make_shared<Impl::Access>(_impl)});
}

PhRfidReaderResource::~PhRfidReaderResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhRfidReaderResource::openDriver(std::string &why) {
  auto reader = openReader();
  if (!reader) {
    why = "The reader would not open: unplugged, or in use by another "
          "program.";
    return nullptr;
  }
  return std::make_unique<ReaderDriver>(*_impl, std::move(reader));
}

PH_REGISTRATION {
  // No constructor: what can be created is a plugin's reader type.
  PhType<PhRfidReaderResource>("RfidReaderResource")
      .module("Resource")
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device");
}

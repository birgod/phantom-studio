#include "PhRfidReaderResource.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhRfidAccess.hpp"
#include "PhRfidReader.hpp"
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

// How long a reader that would not open waits before it is tried again.
constexpr auto kRetryInterval = std::chrono::seconds(1);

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
  std::condition_variable_any wake; // a request or a reopen was asked for
  std::condition_variable finished; // a request completed or was abandoned
  std::vector<std::shared_ptr<Request>> requests;
  PhRfidReader *handle = nullptr; // the open reader, for run() on the loop
  std::thread::id loopThread;
  PhRfidTag current;
  bool present = false;
  uint64_t revision = 0; // bumped by readerChanged()

  std::jthread loop;

  void start() {
    if (loop.joinable())
      return;
    loop = std::jthread([this](std::stop_token stop) { runLoop(stop); });
  }

  void stop() {
    if (!loop.joinable())
      return;
    loop.request_stop();
    wake.notify_all();
    loop.join();
    loop = {};
  }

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

  // The reader thread: open as asked, then mailbox first, then one poll of
  // the field. The order is PhSceneRuntime's -- work handed in from outside
  // must not wait behind the step.
  void runLoop(std::stop_token stop) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      loopThread = std::this_thread::get_id();
    }
    std::unique_ptr<PhRfidReader> reader;
    uint64_t openedRevision = 0;
    bool failing = false;
    auto nextAttempt = Clock::time_point{};

    while (!stop.stop_requested()) {
      uint64_t wanted;
      {
        std::lock_guard<std::mutex> lock(mutex);
        wanted = revision;
      }
      if (reader && wanted != openedRevision) {
        close(reader);
        owner->setStreaming(false);
      }

      if (!reader) {
        if (Clock::now() < nextAttempt) {
          std::unique_lock<std::mutex> lock(mutex);
          wake.wait_for(lock, stop, kPollTimeout,
                        [&] { return revision != wanted; });
          continue;
        }
        reader = owner->openReader();
        if (!reader) {
          if (!failing)
            PH_LOG_WARN("rfid: reader could not be opened -- retrying every "
                        "second");
          failing = true;
          nextAttempt = Clock::now() + kRetryInterval;
          continue;
        }
        if (failing)
          PH_LOG_INFO("rfid: reader opened");
        failing = false;
        openedRevision = wanted;
        {
          std::lock_guard<std::mutex> lock(mutex);
          handle = reader.get();
        }
        owner->setStreaming(true);
      }

      for (;;) {
        std::shared_ptr<Request> request;
        {
          std::lock_guard<std::mutex> lock(mutex);
          if (requests.empty())
            break;
          request = requests.front();
          requests.erase(requests.begin());
        }
        request->fn(*reader);
        {
          std::lock_guard<std::mutex> lock(mutex);
          request->done = true;
          request->ran = true;
        }
        finished.notify_all();
      }
      if (stop.stop_requested())
        break;

      bool wasPresent;
      PhRfidTag last;
      {
        std::lock_guard<std::mutex> lock(mutex);
        wasPresent = present;
        last = current;
      }
      const auto pollStart = Clock::now();
      bool changed = false;
      if (!wasPresent) {
        PhRfidTag arrived;
        if ((changed = reader->waitInsertion(kPollTimeout, arrived)))
          publish(true, arrived);
      } else if ((changed = reader->waitRemoval(kPollTimeout))) {
        publish(false, last);
      }
      // ⚠️ A poll that came back early with nothing still takes its full
      // time. A reader that fails at once -- a card it sees but cannot
      // identify, an exception on every call -- otherwise turns this loop into
      // a spin: 744 tries and as many log lines in a quarter of a second on an
      // RC-S300. A request, a reopen or a stop still ends the wait.
      if (!changed) {
        std::unique_lock<std::mutex> lock(mutex);
        wake.wait_until(lock, stop, pollStart + kPollTimeout, [&] {
          return !requests.empty() || revision != wanted;
        });
      }
    }

    if (reader)
      close(reader);
    abandonRequests();
    owner->setStreaming(false);
  }
};

namespace {

// Every resource whose reader thread may be running, for stopAll().
std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhRfidReaderResource::Impl>> g_live;

} // namespace

PhRfidReaderResource::PhRfidReaderResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->tag});
  setServices({std::make_shared<Impl::Access>(_impl)});
  std::lock_guard<std::mutex> lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhRfidReaderResource::~PhRfidReaderResource() { _impl->stop(); }

void PhRfidReaderResource::stopAll(
    const std::function<bool(PhRfidReaderResource &)> &which) {
  std::vector<std::shared_ptr<Impl>> live;
  {
    std::lock_guard<std::mutex> lock(g_liveMutex);
    for (const auto &weak : g_live)
      if (auto impl = weak.lock())
        live.push_back(std::move(impl));
  }
  for (auto &impl : live)
    if (which(*impl->owner))
      impl->stop();
}

void PhRfidReaderResource::readerChanged() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    ++_impl->revision;
  }
  _impl->wake.notify_all();
}

void PhRfidReaderResource::stopReader() { _impl->stop(); }

void PhRfidReaderResource::onEnable() { _impl->start(); }

void PhRfidReaderResource::onDisable() { _impl->stop(); }

PH_REGISTRATION {
  // No constructor: what can be created is a plugin's reader type.
  PhType<PhRfidReaderResource>("RfidReaderResource")
      .module("Resource")
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device");
}

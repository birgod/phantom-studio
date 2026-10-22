#include "PhSensorServer.hpp"
#include "PhFrameStamp.hpp"
#include "PhLog.hpp"
#include "PhMockSensorProvider.hpp"
#include "PhReflection.hpp"
#include "PhSensorProvider.hpp"
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

namespace {

// How long one frame pull blocks before the loop looks at its mailbox again.
//
// The upper bound on how long a settings change or a reconfiguration waits
// before it starts, so it cannot be long; every stream any sensor here runs is
// faster than this, so a pull that times out means the device has stalled, not
// that it is slow.
constexpr auto kPollTimeout = std::chrono::milliseconds(100);

// How long a device that would not start waits before it is tried again. Long
// enough not to hammer a USB stack that is still enumerating it, short enough
// that plugging the camera back in looks immediate.
constexpr auto kRetryInterval = std::chrono::seconds(1);

// Split "provider:local" at the first colon. Provider names carry no colon;
// device ids may.
std::pair<std::string, std::string> splitDeviceId(const std::string &id) {
  const size_t colon = id.find(':');
  if (colon == std::string::npos)
    return {};
  return {id.substr(0, colon), id.substr(colon + 1)};
}

} // namespace

struct PhSensorServer::Impl {
  // One in-flight call to runOnDevice. Shared with the loop so that abandoning
  // it (the device closed first) and completing it look the same to the waiter.
  struct Request {
    std::function<void(PhSensorDevice &)> fn;
    bool done = false;
    bool ran = false;
  };

  struct Subscriber {
    PhSensorConfig config;
    FrameCallback callback; // null = a hold
  };

  // An open device and the thread that owns it. Held by shared_ptr so a thread
  // waiting in runOnDevice keeps the mutex and condition variables it is
  // waiting on alive even if the device is closed underneath it.
  struct Device {
    std::unique_ptr<PhSensorDevice> device;
    std::string id; // qualified
    std::string providerName;

    mutable std::mutex mutex;
    std::condition_variable wake;     // a request or a new config arrived
    std::condition_variable finished; // a request completed or was abandoned
    // Ordered by subscription id, so the merged config gives the first
    // subscriber's profile precedence -- see PhSensorConfig::merge.
    std::map<Subscription, Subscriber> subscribers;
    std::vector<std::shared_ptr<Request>> requests;
    PhSensorConfig wanted; // the union of the subscribers' configs
    PhSensorConfig active; // what the device was last started with
    bool streaming = false;
    FrameSetPtr latest;
    uint64_t sequence = 0;
    bool closing = false;
    std::thread::id loopThread;

    // Declared last: ~Device stops and joins the loop before the state it
    // touches is destroyed.
    std::jthread loop;

    // Under `mutex`.
    void recomputeWanted() {
      PhSensorConfig merged;
      for (const auto &[id, subscriber] : subscribers)
        merged.merge(subscriber.config);
      wanted = std::move(merged);
    }

    // Called before the entry is dropped from the map. Stops the loop (which
    // stops the device on its own thread), then releases anyone waiting on a
    // request that will now never run.
    void shutdown() {
      loop.request_stop();
      wake.notify_all();
      if (loop.joinable())
        loop.join();
      {
        std::lock_guard<std::mutex> lock(mutex);
        closing = true;
        for (auto &request : requests)
          request->done = true; // `ran` stays false: the caller sees failure
        requests.clear();
      }
      finished.notify_all();
    }

    ~Device() { shutdown(); }
  };

  mutable std::mutex mutex; // guards providers, devices, subscriptions, nextId
  std::unordered_map<std::string, std::shared_ptr<PhSensorProvider>> providers;
  std::unordered_map<std::string, std::shared_ptr<Device>> devices; // full id
  std::unordered_map<Subscription, std::string> subscriptions; // -> device id
  Subscription nextId = 1;

  std::shared_ptr<Device> findDevice(const std::string &deviceId) const {
    auto it = devices.find(deviceId);
    return it != devices.end() ? it->second : nullptr;
  }

  // Detach every device belonging to `providerName`. The caller shuts them
  // down after releasing the lock, because shutdown() joins a loop that may be
  // inside a callback that calls back into the server.
  std::vector<std::shared_ptr<Device>>
  detachDevicesOf(const std::string &providerName) {
    std::vector<std::shared_ptr<Device>> detached;
    for (auto it = devices.begin(); it != devices.end();) {
      if (it->second->providerName != providerName) {
        ++it;
        continue;
      }
      std::erase_if(subscriptions, [&](const auto &entry) {
        return entry.second == it->first;
      });
      detached.push_back(std::move(it->second));
      it = devices.erase(it);
    }
    return detached;
  }

  static void drainRequests(Device *entry) {
    for (;;) {
      std::shared_ptr<Request> request;
      {
        std::lock_guard<std::mutex> lock(entry->mutex);
        if (entry->requests.empty())
          return;
        request = entry->requests.front();
        entry->requests.erase(entry->requests.begin());
      }
      request->fn(*entry->device);
      {
        std::lock_guard<std::mutex> lock(entry->mutex);
        request->done = true;
        request->ran = true;
      }
      entry->finished.notify_all();
    }
  }

  // The device thread: mailbox first, then (re)configuration, then one frame
  // pull. The order is PhRfidServer's and PhSceneRuntime's -- work handed in
  // from outside must not wait behind the pull.
  static void runLoop(std::stop_token stop, Device *entry) {
    {
      std::lock_guard<std::mutex> lock(entry->mutex);
      entry->loopThread = std::this_thread::get_id();
    }

    bool started = false;
    bool failing = false; // logged once per run of failures, not per retry
    PhSensorConfig running;
    auto nextAttempt = std::chrono::steady_clock::time_point{};

    while (!stop.stop_requested()) {
      drainRequests(entry);
      if (stop.stop_requested())
        break;

      PhSensorConfig wanted;
      {
        std::lock_guard<std::mutex> lock(entry->mutex);
        wanted = entry->wanted;
      }

      if (!started || wanted != running) {
        if (started) {
          entry->device->stop();
          started = false;
          std::lock_guard<std::mutex> lock(entry->mutex);
          entry->streaming = false;
          entry->active = {};
        }
        // Nothing asked for, or too soon to try again: sleep until something
        // changes rather than spinning.
        const auto now = std::chrono::steady_clock::now();
        if (wanted.streams.empty() || now < nextAttempt) {
          std::unique_lock<std::mutex> lock(entry->mutex);
          entry->wake.wait_for(lock, kPollTimeout, [&] {
            return stop.stop_requested() || !entry->requests.empty() ||
                   entry->wanted != wanted;
          });
          continue;
        }
        if (!entry->device->start(wanted)) {
          if (!failing)
            PH_LOG_WARN("sensor: '{}' could not start -- retrying every {}s",
                        entry->id,
                        std::chrono::duration_cast<std::chrono::seconds>(
                            kRetryInterval)
                            .count());
          failing = true;
          nextAttempt = std::chrono::steady_clock::now() + kRetryInterval;
          continue;
        }
        if (failing)
          PH_LOG_INFO("sensor: '{}' started", entry->id);
        failing = false;
        started = true;
        running = wanted;
        std::lock_guard<std::mutex> lock(entry->mutex);
        entry->streaming = true;
        entry->active = wanted;
      }

      PhSensorFrameSet frames;
      if (!entry->device->waitFrames(kPollTimeout, frames))
        continue;

      const int64_t now = PhFrameStamp::now();
      frames.deviceId = entry->id;
      if (frames.hostTimeNs == 0)
        frames.hostTimeNs = now;
      for (auto &frame : frames.frames)
        if (frame.hostTimeNs == 0)
          frame.hostTimeNs = frames.hostTimeNs;

      std::vector<FrameCallback> callbacks;
      FrameSetPtr published;
      {
        std::lock_guard<std::mutex> lock(entry->mutex);
        frames.sequence = ++entry->sequence;
        published = std::make_shared<const PhSensorFrameSet>(std::move(frames));
        entry->latest = published;
        callbacks.reserve(entry->subscribers.size());
        for (auto &[id, subscriber] : entry->subscribers)
          if (subscriber.callback)
            callbacks.push_back(subscriber.callback);
      }
      // Outside the lock: a callback may call back into the server.
      for (auto &callback : callbacks)
        callback(published);
    }

    if (started)
      entry->device->stop();
    std::lock_guard<std::mutex> lock(entry->mutex);
    entry->streaming = false;
  }
};

PhSensorServer::PhSensorServer() : _impl(std::make_unique<Impl>()) {}
PhSensorServer::~PhSensorServer() { finalize(); }

bool PhSensorServer::initialize() {
  // Always have a working backend so graphs that read sensors run on a desktop
  // with nothing attached (and so the whole path is testable headless).
  registerProvider(std::make_shared<PhMockSensorProvider>());
  return true;
}

void PhSensorServer::finalize() {
  std::unordered_map<std::string, std::shared_ptr<Impl::Device>> dying;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    dying.swap(_impl->devices);
    _impl->subscriptions.clear();
    _impl->providers.clear();
  }
  // Outside the lock: shutdown() joins each loop, which may be in a callback.
  for (auto &[id, device] : dying)
    device->shutdown();
}

void PhSensorServer::registerProvider(
    const std::shared_ptr<PhSensorProvider> &provider) {
  if (!provider)
    return;
  std::vector<std::shared_ptr<Impl::Device>> dying;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    const std::string name = provider->name();
    // Registering over a name replaces the backend, so anything the previous
    // one had open belongs to nobody: close it here rather than leaving handles
    // whose provider has been dropped.
    if (_impl->providers.contains(name))
      dying = _impl->detachDevicesOf(name);
    _impl->providers[name] = provider;
  }
  for (auto &device : dying)
    device->shutdown();
}

void PhSensorServer::unregisterProvider(const std::string &name) {
  std::vector<std::shared_ptr<Impl::Device>> dying;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->providers.erase(name);
    // The handles and their threads are this provider's code. A plugin calls
    // this from finalize() and is unmapped immediately after, so nothing of
    // its may still be running when this returns.
    dying = _impl->detachDevicesOf(name);
  }
  for (auto &device : dying)
    device->shutdown();
}

bool PhSensorServer::hasProvider(const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->providers.contains(name);
}

std::vector<std::string> PhSensorServer::getProviderNames() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  std::vector<std::string> names;
  names.reserve(_impl->providers.size());
  for (const auto &[name, provider] : _impl->providers)
    names.push_back(name);
  return names;
}

std::vector<PhSensorDeviceInfo> PhSensorServer::listDevices() const {
  std::vector<std::shared_ptr<PhSensorProvider>> providers;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    providers.reserve(_impl->providers.size());
    for (const auto &[name, provider] : _impl->providers)
      providers.push_back(provider);
  }
  // Outside the lock: enumerating touches hardware.
  std::vector<PhSensorDeviceInfo> devices;
  for (const auto &provider : providers) {
    const std::string providerName = provider->name();
    for (PhSensorDeviceInfo info : provider->listDevices()) {
      info.provider = providerName;
      info.id = providerName + ":" + info.id;
      devices.push_back(std::move(info));
    }
  }
  return devices;
}

std::vector<std::string> PhSensorServer::getDeviceIds() const {
  std::vector<std::string> ids;
  for (const PhSensorDeviceInfo &device : listDevices())
    ids.push_back(device.id);
  return ids;
}

PhSensorServer::Subscription
PhSensorServer::subscribe(const std::string &deviceId,
                          const PhSensorConfig &config,
                          FrameCallback callback) {
  const auto [providerName, localId] = splitDeviceId(deviceId);
  if (providerName.empty())
    return 0;

  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto entry = _impl->findDevice(deviceId);
  if (!entry) {
    auto it = _impl->providers.find(providerName);
    if (it == _impl->providers.end())
      return 0;
    auto handle = it->second->openDevice(localId);
    if (!handle)
      return 0;
    entry = std::make_shared<Impl::Device>();
    entry->device = std::move(handle);
    entry->id = deviceId;
    entry->providerName = providerName;
    _impl->devices.emplace(deviceId, entry);
    entry->loop = std::jthread(Impl::runLoop, entry.get());
  }

  const Subscription id = _impl->nextId++;
  {
    std::lock_guard<std::mutex> deviceLock(entry->mutex);
    entry->subscribers.emplace(id,
                               Impl::Subscriber{config, std::move(callback)});
    entry->recomputeWanted();
  }
  entry->wake.notify_all();
  _impl->subscriptions.emplace(id, deviceId);
  return id;
}

void PhSensorServer::unsubscribe(Subscription subscription) {
  if (subscription == 0)
    return;
  std::shared_ptr<Impl::Device> dying;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    auto it = _impl->subscriptions.find(subscription);
    if (it == _impl->subscriptions.end())
      return;
    const std::string deviceId = it->second;
    _impl->subscriptions.erase(it);

    auto entry = _impl->findDevice(deviceId);
    if (!entry)
      return;
    bool last;
    {
      std::lock_guard<std::mutex> deviceLock(entry->mutex);
      entry->subscribers.erase(subscription);
      last = entry->subscribers.empty();
      if (!last)
        entry->recomputeWanted();
    }
    if (last) {
      dying = std::move(entry);
      _impl->devices.erase(deviceId);
    } else {
      entry->wake.notify_all();
    }
  }
  // Outside the lock: shutdown() joins the loop, which may be in a callback
  // that calls back into the server.
  if (dying)
    dying->shutdown();
}

bool PhSensorServer::reconfigure(Subscription subscription,
                                 const PhSensorConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->subscriptions.find(subscription);
  if (it == _impl->subscriptions.end())
    return false;
  auto entry = _impl->findDevice(it->second);
  if (!entry)
    return false;
  {
    std::lock_guard<std::mutex> deviceLock(entry->mutex);
    auto subscriber = entry->subscribers.find(subscription);
    if (subscriber == entry->subscribers.end())
      return false;
    subscriber->second.config = config;
    entry->recomputeWanted();
  }
  entry->wake.notify_all();
  return true;
}

PhSensorServer::FrameSetPtr
PhSensorServer::latestFrames(const std::string &deviceId) const {
  std::shared_ptr<Impl::Device> entry;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    entry = _impl->findDevice(deviceId);
  }
  if (!entry)
    return nullptr;
  std::lock_guard<std::mutex> deviceLock(entry->mutex);
  return entry->latest;
}

PhSensorConfig PhSensorServer::activeConfig(const std::string &deviceId) const {
  std::shared_ptr<Impl::Device> entry;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    entry = _impl->findDevice(deviceId);
  }
  if (!entry)
    return {};
  std::lock_guard<std::mutex> deviceLock(entry->mutex);
  return entry->active;
}

bool PhSensorServer::isStreaming(const std::string &deviceId) const {
  std::shared_ptr<Impl::Device> entry;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    entry = _impl->findDevice(deviceId);
  }
  if (!entry)
    return false;
  std::lock_guard<std::mutex> deviceLock(entry->mutex);
  return entry->streaming;
}

std::vector<PhSensorOption>
PhSensorServer::getOptions(const std::string &deviceId) {
  std::vector<PhSensorOption> options;
  runOnDevice(deviceId,
              [&](PhSensorDevice &device) { options = device.options(); });
  return options;
}

bool PhSensorServer::setOption(const std::string &deviceId,
                               const std::string &name, float value) {
  bool applied = false;
  runOnDevice(deviceId, [&](PhSensorDevice &device) {
    applied = device.setOption(name, value);
  });
  return applied;
}

bool PhSensorServer::runOnDevice(
    const std::string &deviceId,
    const std::function<void(PhSensorDevice &)> &request) {
  if (!request)
    return false;
  std::shared_ptr<Impl::Device> entry;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    entry = _impl->findDevice(deviceId);
  }
  if (!entry)
    return false;

  // Called from a frame callback, which already runs on this device's thread:
  // queueing would wait for a loop that is waiting for us.
  bool onLoopThread;
  {
    std::lock_guard<std::mutex> deviceLock(entry->mutex);
    if (entry->closing)
      return false;
    onLoopThread = entry->loopThread == std::this_thread::get_id();
  }
  if (onLoopThread) {
    request(*entry->device);
    return true;
  }

  auto pending = std::make_shared<Impl::Request>();
  pending->fn = request;
  std::unique_lock<std::mutex> deviceLock(entry->mutex);
  if (entry->closing)
    return false;
  entry->requests.push_back(pending);
  entry->wake.notify_all();
  entry->finished.wait(deviceLock, [&] { return pending->done; });
  return pending->ran;
}

// Shared sensor enums, reflected once for every sensor node's editor.
PH_REGISTRATION {
  PhEnum<PhSensorStreamKind>("SensorStreamKind")
      .module("Sensor")
      .value("Unknown", PhSensorStreamKind::Unknown)
      .value("Color", PhSensorStreamKind::Color)
      .value("Depth", PhSensorStreamKind::Depth)
      .value("Infrared", PhSensorStreamKind::Infrared)
      .value("Accel", PhSensorStreamKind::Accel)
      .value("Gyro", PhSensorStreamKind::Gyro)
      .value("Range", PhSensorStreamKind::Range)
      .value("Scan", PhSensorStreamKind::Scan);
  PhEnum<PhSensorAxes>("SensorAxes")
      .module("Sensor")
      .value("Optical", PhSensorAxes::Optical)
      .value("Scene", PhSensorAxes::Scene);
  PhEnum<PhSensorDistortion>("SensorDistortion")
      .module("Sensor")
      .value("None", PhSensorDistortion::None)
      .value("BrownConrady", PhSensorDistortion::BrownConrady)
      .value("InverseBrownConrady", PhSensorDistortion::InverseBrownConrady)
      .value("KannalaBrandt4", PhSensorDistortion::KannalaBrandt4);
}

PH_REGISTRATION {
  PhType<PhSensorServer>("SensorServer")
      .module("Sensor")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("hasProvider", &PhSensorServer::hasProvider)
      .params({"name"})
      .method("getProviderNames", &PhSensorServer::getProviderNames)
      .method("getDeviceIds", &PhSensorServer::getDeviceIds)
      .method("isStreaming", &PhSensorServer::isStreaming)
      .params({"deviceId"})
      .method("setOption", &PhSensorServer::setOption)
      .params({"deviceId", "name", "value"});
}

#include "resource/device/PhSensorSourceResource.hpp"

#include "core/PhLog.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"

#include <atomic>
#include <cctype>
#include <condition_variable>
#include <format>
#include <limits>
#include <mutex>
#include <thread>

struct PhSensorSourceResource::Impl {
  PhSensorSourceResource *owner = nullptr;
  mutable std::mutex mutex;
  std::vector<std::shared_ptr<PhSensor>> sensors;
  std::vector<std::shared_ptr<PhActuator>> actuators;
  std::vector<std::shared_ptr<PhDeviceService>> services;
  uint64_t version = 0;
  std::atomic<bool> streaming{false};
  mutable PhStatus status;

  // The worker. Its own lock: a body takes `mutex` (sensors) as it goes.
  std::mutex workerMutex;
  std::jthread worker;
  std::shared_ptr<std::atomic<bool>> workerBusy; // false once its body returned
  std::mutex wakeMutex;
  std::condition_variable_any wake;
  uint64_t wakes = 0;

  // The driver: bumped to open it again, and to apply live settings.
  std::atomic<uint64_t> revision{0};
  std::atomic<uint64_t> liveRevision{0};
  std::atomic<bool> noDriver{false};
  // refuseUntilChanged's reason, until restartDriver.
  mutable std::mutex refusalMutex;
  std::string refusal;
};

namespace {

// Every source alive, for stopWorkersOf().
std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhSensorSourceResource::Impl>> g_live;

} // namespace

PhSensorSourceResource::PhSensorSourceResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->status.setOwner(this);
  std::lock_guard lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhSensorSourceResource::~PhSensorSourceResource() { stopWorker(); }

PhDiagnostic PhSensorSourceResource::getStatus() const {
  return _impl->status.get();
}

PhStatus &PhSensorSourceResource::status() const { return _impl->status; }

void PhSensorSourceResource::startWorker(
    std::string name, std::function<void(std::stop_token)> body,
    PhThread::Priority priority) {
  std::lock_guard lock(_impl->workerMutex);
  if (_impl->worker.joinable()) {
    if (*_impl->workerBusy)
      return;
    _impl->worker.join(); // one that had nothing to do and is done
  }
  auto busy = std::make_shared<std::atomic<bool>>(true);
  _impl->workerBusy = busy;
  _impl->worker = std::jthread([name = std::move(name), body = std::move(body),
                                priority, busy](std::stop_token stop) {
    PhThread::setCurrentThreadName(name);
    PhThread::setCurrentThreadPriority(priority);
    body(stop);
    *busy = false;
  });
}

void PhSensorSourceResource::stopWorker() {
  std::jthread worker;
  {
    std::lock_guard lock(_impl->workerMutex);
    worker = std::move(_impl->worker);
  }
  if (!worker.joinable())
    return;
  worker.request_stop();
  wakeWorker();
  worker.join();
  _impl->streaming = false;
  // A source that runs no driver of its own says what it says.
  if (!_impl->noDriver)
    _impl->status.notInUse();
}

bool PhSensorSourceResource::isWorkerRunning() const {
  std::lock_guard lock(_impl->workerMutex);
  return _impl->worker.joinable() && *_impl->workerBusy;
}

void PhSensorSourceResource::wakeWorker() {
  {
    std::lock_guard lock(_impl->wakeMutex);
    ++_impl->wakes;
  }
  _impl->wake.notify_all();
}

void PhSensorSourceResource::waitWorker(std::stop_token stop,
                                        std::chrono::milliseconds timeout) {
  std::unique_lock lock(_impl->wakeMutex);
  const uint64_t woken = _impl->wakes;
  _impl->wake.wait_for(lock, stop, timeout,
                       [&] { return _impl->wakes != woken; });
}

void PhSensorSourceResource::stopWorkersOf(
    const std::function<bool(const PhTypeInfo *)> &which) {
  std::vector<std::shared_ptr<Impl>> live;
  {
    std::lock_guard lock(g_liveMutex);
    for (const auto &weak : g_live)
      if (auto impl = weak.lock())
        live.push_back(std::move(impl));
  }
  for (auto &impl : live)
    if (which(impl->owner->getTypeInfo()))
      impl->owner->stopWorker();
}

std::vector<std::shared_ptr<PhSensor>>
PhSensorSourceResource::getSensors() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->sensors;
}

std::shared_ptr<PhSensor>
PhSensorSourceResource::findSensor(const std::string &kind,
                                   const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &sensor : _impl->sensors)
    if (sensor->kind() == kind && (name.empty() || sensor->name() == name))
      return sensor;
  return nullptr;
}

std::string
PhSensorSourceResource::getSensorListStr(const std::string &kind) const {
  std::string list;
  for (const auto &sensor : getSensors()) {
    if (sensor->kind() != kind)
      continue;
    if (!list.empty())
      list += '\n';
    list += sensor->name();
  }
  return list;
}

std::vector<std::string> PhSensorSourceResource::getSensorNames() const {
  std::vector<std::string> names;
  for (const auto &sensor : getSensors())
    names.push_back(sensor->kind() + "/" + sensor->name());
  return names;
}

std::vector<std::shared_ptr<PhActuator>>
PhSensorSourceResource::getActuators() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->actuators;
}

std::shared_ptr<PhActuator>
PhSensorSourceResource::findActuator(const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &actuator : _impl->actuators)
    if (name.empty() || actuator->name() == name)
      return actuator;
  return nullptr;
}

std::string PhSensorSourceResource::getActuatorListStr() const {
  std::string list;
  for (const auto &actuator : getActuators()) {
    if (!list.empty())
      list += '\n';
    list += actuator->name();
  }
  return list;
}

std::vector<std::string> PhSensorSourceResource::getActuatorNames() const {
  std::vector<std::string> names;
  for (const auto &actuator : getActuators())
    names.push_back(std::string(phActuatorTypeName(actuator->type())) + "/" +
                    actuator->name());
  return names;
}

bool PhSensorSourceResource::commandActuator(const std::string &name,
                                             float value) {
  const auto actuator = findActuator(name);
  if (!actuator || name.empty())
    return false;
  actuator->command(value);
  return true;
}

float PhSensorSourceResource::actuatorFeedback(const std::string &name) const {
  const auto actuator = name.empty() ? nullptr : findActuator(name);
  return actuator && actuator->hasFeedback()
             ? actuator->feedback()
             : std::numeric_limits<float>::quiet_NaN();
}

bool PhSensorSourceResource::releaseActuator(const std::string &name) {
  const auto actuator = findActuator(name);
  if (!actuator || name.empty())
    return false;
  actuator->release();
  return true;
}

std::vector<std::shared_ptr<PhDeviceService>>
PhSensorSourceResource::getServices() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->services;
}

std::shared_ptr<PhDeviceService>
PhSensorSourceResource::findService(const std::string &kind,
                                    const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &service : _impl->services)
    if (service->kind() == kind && (name.empty() || service->name() == name))
      return service;
  return nullptr;
}

std::vector<std::string> PhSensorSourceResource::getServiceNames() const {
  std::vector<std::string> names;
  for (const auto &service : getServices())
    names.push_back(service->kind() + "/" + service->name());
  return names;
}

bool PhSensorSourceResource::isStreaming() const { return _impl->streaming; }

uint64_t PhSensorSourceResource::getSensorsVersion() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->version;
}

void PhSensorSourceResource::setSensors(
    std::vector<std::shared_ptr<PhSensor>> sensors) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->sensors = std::move(sensors);
    ++_impl->version;
  }
  notifyPropertyChanged("sensorNames");
}

void PhSensorSourceResource::setActuators(
    std::vector<std::shared_ptr<PhActuator>> actuators) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->actuators = std::move(actuators);
    ++_impl->version;
  }
  notifyPropertyChanged("actuatorNames");
}

void PhSensorSourceResource::setServices(
    std::vector<std::shared_ptr<PhDeviceService>> services) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->services = std::move(services);
    ++_impl->version;
  }
  notifyPropertyChanged("serviceNames");
}

void PhSensorSourceResource::setStreaming(bool streaming) {
  // Not notified: this is set from the driver's thread, and change callbacks
  // run on the caller's. The property panel reads it when it refreshes.
  _impl->streaming = streaming;
}

namespace {

// How long a turn waits at most, so an edit or a stop is seen soon.
constexpr auto kTurn = std::chrono::milliseconds(100);

// "RS16 at :6699: nothing heard yet." -- or the sentence alone when the device
// does not say what it is.
std::string about(const std::string &what, const std::string &text) {
  if (what.empty()) {
    std::string sentence = text;
    if (!sentence.empty())
      sentence[0] = static_cast<char>(
          std::toupper(static_cast<unsigned char>(sentence[0])));
    return sentence;
  }
  return what + ": " + text;
}

} // namespace

PhSensorSourceResource::Driver::~Driver() = default;

std::unique_ptr<PhSensorSourceResource::Driver>
PhSensorSourceResource::openDriver(std::string &) {
  _impl->noDriver = true;
  return nullptr;
}

void PhSensorSourceResource::restartDriver() {
  {
    std::lock_guard lock(_impl->refusalMutex);
    _impl->refusal.clear();
  }
  ++_impl->revision;
  wakeWorker();
}

void PhSensorSourceResource::refuseUntilChanged(
    const std::string &why, std::vector<std::string> actions) {
  bool said;
  {
    std::lock_guard lock(_impl->refusalMutex);
    said = _impl->refusal == why;
    _impl->refusal = why;
  }
  status().error(why, std::move(actions));
  if (!said)
    PH_LOG_ERROR("{}: {}",
                 getName().empty()
                     ? (getTypeInfo() ? getTypeInfo()->getName() : "")
                     : getName(),
                 why);
}

std::string PhSensorSourceResource::refusedUntilChanged() const {
  std::lock_guard lock(_impl->refusalMutex);
  return _impl->refusal;
}

void PhSensorSourceResource::applyLiveSettingsSoon() {
  ++_impl->liveRevision;
  wakeWorker();
}

void PhSensorSourceResource::stopDriver() { stopWorker(); }

void PhSensorSourceResource::onEnable() {
  startWorker(getTypeInfo() ? getTypeInfo()->getName() : "Source",
              [this](std::stop_token stop) { runDriver(stop); });
}

void PhSensorSourceResource::onDisable() { stopDriver(); }

void PhSensorSourceResource::runDriver(std::stop_token stop) {
  std::unique_ptr<Driver> driver;
  uint64_t openedRevision = 0;
  uint64_t appliedLive = 0;
  std::string failure; // the reason last logged, so each is logged once
  auto nextAttempt = Clock::time_point{};
  auto openedAt = Clock::now();
  // Of a device with a silence: not heard from yet, heard, or gone quiet.
  enum class Heard { Waiting, Yes, Quiet } heard = Heard::Waiting;
  const std::string name = getName().empty()
                               ? (getTypeInfo() ? getTypeInfo()->getName() : "")
                               : getName();

  const auto close = [&] {
    driver.reset();
    setStreaming(false);
  };
  const auto fail = [&](const std::string &why) {
    if (why != failure)
      PH_LOG_WARN("{}: {} -- trying again", name, why);
    failure = why;
    status().error(why);
    nextAttempt = Clock::now() + retryInterval();
  };

  while (!stop.stop_requested()) {
    // An edit is tried at once, even while waiting out a failure.
    if (const uint64_t wanted = _impl->revision; wanted != openedRevision) {
      close();
      openedRevision = wanted;
      nextAttempt = {};
    }

    if (driver && driver->ended()) {
      const std::string what = driver->describe();
      close();
      if (!repeatsWhenEnded()) {
        PH_LOG_INFO("{}: {} played to the end", name, what);
        status().info(what.empty()
                          ? "Played to the end."
                          : std::format("{} played to the end.", what));
        // Nothing to do until the settings change.
        while (!stop.stop_requested() && _impl->revision == openedRevision)
          waitWorker(stop, kTurn);
        continue;
      }
    }

    if (!driver) {
      if (const auto now = Clock::now(); now < nextAttempt) {
        waitWorker(
            stop,
            std::min<std::chrono::milliseconds>(
                kTurn, std::chrono::duration_cast<std::chrono::milliseconds>(
                           nextAttempt - now) +
                           std::chrono::milliseconds(1)));
        continue;
      }
      std::string why;
      try {
        driver = openDriver(why);
      } catch (const std::exception &e) {
        why = e.what();
      }
      if (!driver && _impl->noDriver)
        return; // nothing of its own to run
      if (!driver) {
        if (!refusedUntilChanged().empty())
          nextAttempt = Clock::time_point::max(); // until restartDriver
        else if (!why.empty())
          fail(why);
        else // it said for itself what it is waiting for
          nextAttempt = Clock::now() + retryInterval();
        continue;
      }
      const std::string what = driver->describe();
      PH_LOG_INFO("{}: opened {}", name, what);
      failure.clear();
      heard = Heard::Waiting;
      appliedLive = 0;
      openedAt = Clock::now();
      if (silenceTimeout().count() == 0) {
        status().ok(what.empty() ? "Running." : what);
        setStreaming(driver->streams());
      } else {
        status().info(about(what, "waiting to hear from it."));
      }
    }

    if (const uint64_t live = _impl->liveRevision + 1; live != appliedLive) {
      try {
        applyLiveSettings(*driver);
      } catch (const std::exception &e) {
        PH_LOG_WARN("{}: {}", name, e.what());
      }
      appliedLive = live; // 0 is "not yet applied to this driver"
    }

    bool healthy = false;
    std::string why;
    try {
      healthy = driver->pump(kTurn);
    } catch (const std::exception &e) {
      why = e.what();
    }
    if (!healthy) {
      // A reason the driver reported as it failed stands.
      const std::string what = driver->describe();
      close();
      if (!refusedUntilChanged().empty()) {
        nextAttempt = Clock::time_point::max(); // until restartDriver
        continue;
      }
      if (why.empty())
        why = status().severity() == PhSeverity::Error
                  ? status().message()
                  : (what.empty() ? std::string("It stopped.")
                                  : std::format("{} stopped.", what));
      fail(why);
      continue;
    }

    const auto timeout = silenceTimeout();
    if (timeout.count() == 0) {
      setStreaming(driver->streams());
      continue;
    }
    const auto now = Clock::now();
    const auto last = driver->lastHeard();
    const bool recent = last != Clock::time_point{} && now - last < timeout;
    setStreaming(recent);
    const std::string what = driver->describe();
    if (recent) {
      if (heard != Heard::Yes)
        status().ok(what.empty() ? "Running." : what);
      heard = Heard::Yes;
      continue;
    }
    // Not heard from yet, or no longer.
    const auto since = last == Clock::time_point{} ? openedAt : last;
    if (heard == Heard::Quiet || now - since < timeout || driver->ended())
      continue;
    if (restartsWhenSilent()) {
      PH_LOG_WARN("{}: {} went quiet -- opening it again", name, what);
      status().warning(about(what, "went quiet; opening it again."));
      close();
      nextAttempt = {};
      continue;
    }
    if (heard == Heard::Waiting) {
      PH_LOG_WARN("{}: nothing from {} -- is it sending here?", name, what);
      status().warning(about(what, "nothing heard yet. Is it sending here?"));
    } else {
      PH_LOG_WARN("{}: {} went quiet", name, what);
      status().warning(about(what, "gone quiet."));
    }
    heard = Heard::Quiet;
  }
  close();
}

PH_REGISTRATION {
  // No constructor: what can be created is a plugin's device type.
  PhType<PhSensorSourceResource>("SensorSourceResource")
      .module("Resource")
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .readonly_property("status", &PhSensorSourceResource::getStatus)
      .meta(PhMeta::Description,
            "How it is doing, and what to press when it is not.")
      .meta(PhMeta::Transient, true)
      .readonly_property("isStreaming", &PhSensorSourceResource::isStreaming)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("isSimulated", &PhSensorSourceResource::isSimulated)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("sensorNames", &PhSensorSourceResource::getSensorNames)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .readonly_property("actuatorNames",
                         &PhSensorSourceResource::getActuatorNames)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .method("commandActuator", &PhSensorSourceResource::commandActuator)
      .params({"name", "value"})
      .method("releaseActuator", &PhSensorSourceResource::releaseActuator)
      .params({"name"})
      .method("actuatorFeedback", &PhSensorSourceResource::actuatorFeedback)
      .params({"name"})
      .meta(PhMeta::ReadOnly, true)
      .readonly_property("serviceNames",
                         &PhSensorSourceResource::getServiceNames)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true);
}

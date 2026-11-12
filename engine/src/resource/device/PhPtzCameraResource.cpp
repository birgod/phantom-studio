#include "PhPtzCameraResource.hpp"
#include "PhActuator.hpp"
#include "PhFrameStamp.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSensors.hpp"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <format>
#include <mutex>
#include <numbers>
#include <stop_token>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kDegree = 180.0 / std::numbers::pi;
constexpr auto kRetry = std::chrono::seconds(1);
// A head that misses this many rounds in a row is opened again.
constexpr int kMissesBeforeReopening = 3;
// A speed not commanded again in this long stops.
constexpr int64_t kSpeedLapseNs = 500'000'000;
constexpr size_t kHistory = 256;

} // namespace

struct PhPtzCameraResource::Impl {
  PhPtzCameraResource *owner = nullptr;

  std::shared_ptr<PhPoseSensor> pose =
      std::make_shared<PhPoseSensor>("Pose", kHistory);
  std::shared_ptr<PhLensEncoderSensor> lens =
      std::make_shared<PhLensEncoderSensor>("Lens", kHistory);
  std::shared_ptr<PhActuator> pan =
      std::make_shared<PhActuator>(PhActuatorType::Position, "Pan");
  std::shared_ptr<PhActuator> tilt =
      std::make_shared<PhActuator>(PhActuatorType::Position, "Tilt");
  std::shared_ptr<PhActuator> panSpeed =
      std::make_shared<PhActuator>(PhActuatorType::Velocity, "Pan Speed");
  std::shared_ptr<PhActuator> tiltSpeed =
      std::make_shared<PhActuator>(PhActuatorType::Velocity, "Tilt Speed");
  std::shared_ptr<PhActuator> zoom =
      std::make_shared<PhActuator>(PhActuatorType::Level, "Zoom");
  std::shared_ptr<PhActuator> focus =
      std::make_shared<PhActuator>(PhActuatorType::Level, "Focus");
  std::shared_ptr<PhActuator> iris =
      std::make_shared<PhActuator>(PhActuatorType::Level, "Iris");
  std::shared_ptr<PhActuator> autoFocus =
      std::make_shared<PhActuator>(PhActuatorType::Switch, "Auto Focus");

  mutable std::mutex mutex;
  std::condition_variable_any wake;
  PhPtzCommand pending;
  // When a non-zero speed was last commanded: it lapses.
  int64_t speedCommandedNs = 0;
  bool turning = false;
  uint64_t revision = 1;
  std::string status = "Not in use";
  std::jthread driver;

  void setStatus(std::string text) {
    std::lock_guard lock(mutex);
    status = std::move(text);
  }

  void command(const std::function<void(PhPtzCommand &)> &change) {
    {
      std::lock_guard lock(mutex);
      change(pending);
    }
    wake.notify_all();
  }

  void commandSpeed() {
    const double panDegrees =
        panSpeed->hasTarget() ? panSpeed->target() * kDegree : 0.0;
    const double tiltDegrees =
        tiltSpeed->hasTarget() ? tiltSpeed->target() * kDegree : 0.0;
    {
      std::lock_guard lock(mutex);
      pending.panSpeed = panDegrees;
      pending.tiltSpeed = tiltDegrees;
      turning = panDegrees != 0.0 || tiltDegrees != 0.0;
      speedCommandedNs = PhFrameStamp::now();
    }
    wake.notify_all();
  }

  void connectActuators() {
    pan->setHandler([this](float radians) {
      command([&](PhPtzCommand &c) { c.pan = radians * kDegree; });
    });
    tilt->setHandler([this](float radians) {
      command([&](PhPtzCommand &c) { c.tilt = radians * kDegree; });
    });
    panSpeed->setHandler([this](float) { commandSpeed(); });
    tiltSpeed->setHandler([this](float) { commandSpeed(); });
    zoom->setHandler([this](float level) {
      command([&](PhPtzCommand &c) { c.zoom = level; });
    });
    focus->setHandler([this](float level) {
      command([&](PhPtzCommand &c) { c.focus = level; });
    });
    iris->setHandler([this](float level) {
      command([&](PhPtzCommand &c) { c.iris = level; });
    });
    autoFocus->setHandler([this](float on) {
      command([&](PhPtzCommand &c) { c.autoFocus = on > 0.5f; });
    });
  }

  // What was commanded since the last round, and a stop for a speed that was
  // not commanded again.
  PhPtzCommand take() {
    std::lock_guard lock(mutex);
    if (turning && PhFrameStamp::now() - speedCommandedNs > kSpeedLapseNs) {
      pending.panSpeed = 0.0;
      pending.tiltSpeed = 0.0;
      turning = false;
      panSpeed->reset();
      tiltSpeed->reset();
    }
    PhPtzCommand taken = pending;
    pending = {};
    return taken;
  }

  void publish(const PhPtzReading &reading, PhPtzReading &known) {
    // A protocol may answer one part per round: what it said last stands.
    if (reading.pan)
      known.pan = reading.pan;
    if (reading.tilt)
      known.tilt = reading.tilt;
    if (reading.zoom)
      known.zoom = reading.zoom;
    if (reading.focus)
      known.focus = reading.focus;
    if (reading.iris)
      known.iris = reading.iris;
    if (reading.autoFocus)
      known.autoFocus = reading.autoFocus;

    PhSensorStamp stamp;
    stamp.hostTimeNs = PhFrameStamp::now();
    if ((reading.pan || reading.tilt) && known.pan && known.tilt) {
      PhPoseFrame where;
      where.stamp = stamp;
      where.rotation = phPtzRotation(*known.pan, *known.tilt);
      pose->publish(std::move(where));
      pan->setFeedback(static_cast<float>(*known.pan / kDegree));
      tilt->setFeedback(static_cast<float>(*known.tilt / kDegree));
    }
    if (reading.zoom || reading.focus || reading.iris) {
      PhLensEncoderFrame rings;
      rings.stamp = stamp;
      rings.zoom = known.zoom.value_or(0.0f);
      rings.focus = known.focus.value_or(0.0f);
      rings.hasIris = known.iris.has_value();
      rings.iris = known.iris.value_or(0.0f);
      lens->publish(std::move(rings));
      if (known.zoom)
        zoom->setFeedback(*known.zoom);
      if (known.focus)
        focus->setFeedback(*known.focus);
      if (known.iris)
        iris->setFeedback(*known.iris);
    }
    if (known.autoFocus)
      autoFocus->setFeedback(*known.autoFocus ? 1.0f : 0.0f);
  }

  void run(std::stop_token stop) {
    std::unique_ptr<PhPtzCamera> camera;
    uint64_t runningRevision = 0;
    std::string failure;
    auto nextAttempt = Clock::time_point{};
    int misses = 0;
    PhPtzReading known;
    int answers = 0;
    auto windowStart = Clock::now();
    double rateHz = 0.0;

    auto wait = [&](Clock::duration duration) {
      std::unique_lock lock(mutex);
      wake.wait_for(lock, stop, duration, [] { return false; });
    };
    auto close = [&] {
      camera.reset();
      owner->setStreaming(false);
      misses = 0;
    };

    while (!stop.stop_requested()) {
      uint64_t wanted;
      {
        std::lock_guard lock(mutex);
        wanted = revision;
      }
      if (wanted != runningRevision) {
        close();
        nextAttempt = {};
      }
      if (!camera) {
        if (Clock::now() < nextAttempt) {
          wait(std::chrono::milliseconds(100));
          continue;
        }
        std::string why;
        try {
          camera = owner->openCamera(why);
        } catch (const std::exception &e) {
          why = e.what();
        }
        runningRevision = wanted;
        if (!camera) {
          if (why != failure)
            PH_LOG_WARN("PTZ: {} -- retrying", why);
          failure = why;
          setStatus(why);
          nextAttempt = Clock::now() + kRetry;
          continue;
        }
        failure.clear();
        known = {};
        answers = 0;
        rateHz = 0.0;
        windowStart = Clock::now();
        setStatus(std::format("Asking {}", camera->source()));
      }

      const auto roundStart = Clock::now();
      std::string error;
      bool fine = true;
      try {
        if (PhPtzCommand command = take(); !command.empty())
          fine = camera->apply(command, error);
        PhPtzReading reading;
        if (fine && camera->read(reading, error)) {
          misses = 0;
          ++answers;
          owner->setStreaming(true);
          publish(reading, known);
        } else {
          fine = ++misses < kMissesBeforeReopening;
          owner->setStreaming(false);
        }
      } catch (const std::exception &e) {
        error = e.what();
        fine = false;
      }
      if (!fine) {
        const std::string why =
            std::format("{}: {}", camera->source(),
                        error.empty() ? "no answer" : error);
        if (why != failure)
          PH_LOG_WARN("PTZ: {}", why);
        failure = why;
        setStatus(why);
        close();
        nextAttempt = Clock::now() + kRetry;
        continue;
      }

      const auto now = Clock::now();
      if (now - windowStart >= std::chrono::seconds(1)) {
        rateHz = answers / std::chrono::duration<double>(now - windowStart)
                               .count();
        answers = 0;
        windowStart = now;
        setStatus(
            std::format("{} answers at {:.1f} Hz", camera->source(), rateHz));
      }
      // The protocol's own pace; a command cuts the wait short.
      const auto due = roundStart + camera->interval();
      std::unique_lock lock(mutex);
      wake.wait_until(lock, stop, due, [&] { return !pending.empty(); });
    }
    close();
  }

  void start() {
    if (driver.joinable())
      return;
    driver = std::jthread([this](std::stop_token stop) { run(stop); });
  }

  void stop() {
    if (!driver.joinable())
      return;
    driver.request_stop();
    wake.notify_all();
    driver.join();
    driver = {};
    setStatus("Not in use");
  }
};

namespace {

std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhPtzCameraResource::Impl>> g_live;

} // namespace

PhPtzCameraResource::PhPtzCameraResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  // The head is the device, seen as the scene sees it.
  _impl->pose->setToDevice(phSensorOpticalToScene());
  setSensors({_impl->pose, _impl->lens});
  setActuators({_impl->pan, _impl->tilt, _impl->panSpeed, _impl->tiltSpeed,
                _impl->zoom, _impl->focus, _impl->iris, _impl->autoFocus});
  _impl->connectActuators();
  std::lock_guard lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhPtzCameraResource::~PhPtzCameraResource() { _impl->stop(); }

std::string PhPtzCameraResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

void PhPtzCameraResource::stopAll(
    const std::function<bool(PhPtzCameraResource &)> &which) {
  std::vector<std::shared_ptr<Impl>> live;
  {
    std::lock_guard lock(g_liveMutex);
    for (const auto &weak : g_live)
      if (auto impl = weak.lock())
        live.push_back(std::move(impl));
  }
  for (const auto &impl : live)
    if (impl->owner && which(*impl->owner))
      impl->stop();
}

void PhPtzCameraResource::restartCamera() {
  {
    std::lock_guard lock(_impl->mutex);
    ++_impl->revision;
  }
  _impl->wake.notify_all();
}

void PhPtzCameraResource::stopCamera() { _impl->stop(); }

void PhPtzCameraResource::onEnable() { _impl->start(); }

void PhPtzCameraResource::onDisable() {
  _impl->stop();
  // What it was told is not what it is doing when it next starts.
  for (const auto &actuator : getActuators())
    actuator->reset();
}

PH_REGISTRATION {
  PhType<PhPtzCameraResource>("PtzCameraResource")
      .module("Resource")
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .readonly_property("status", &PhPtzCameraResource::getStatus)
      .meta(PhMeta::Transient, true);
}

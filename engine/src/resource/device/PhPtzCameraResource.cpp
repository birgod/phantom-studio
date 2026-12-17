#include "resource/device/PhPtzCameraResource.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "device/actuator/PhActuator.hpp"
#include "device/sensor/PhSensors.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <format>
#include <mutex>
#include <numbers>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kDegree = 180.0 / std::numbers::pi;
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
};

namespace {

// The head as the device's thread runs it: a round sends what was commanded
// and reads where it got to, at the protocol's pace.
class PtzDriver final : public PhDeviceResource::Driver {
public:
  PtzDriver(PhPtzCameraResource::Impl &impl, PhStatus &status,
            std::unique_ptr<PhPtzCamera> camera)
      : _impl(impl), _status(status), _camera(std::move(camera)) {}

  bool pump(std::chrono::milliseconds) override {
    const auto roundStart = Clock::now();
    std::string error;
    bool fine = true;
    try {
      if (PhPtzCommand command = _impl.take(); !command.empty())
        fine = _camera->apply(command, error);
      PhPtzReading reading;
      if (fine && _camera->read(reading, error)) {
        _misses = 0;
        ++_answers;
        _heard = Clock::now();
        _impl.publish(reading, _known);
      } else {
        fine = ++_misses < kMissesBeforeReopening;
      }
    } catch (const std::exception &e) {
      error = e.what();
      fine = false;
    }
    if (!fine) {
      _status.error(std::format("{}: {}", _camera->source(),
                                error.empty() ? "no answer" : error));
      return false;
    }

    const auto now = Clock::now();
    if (now - _windowStart >= std::chrono::seconds(1)) {
      const double rate =
          _answers / std::chrono::duration<double>(now - _windowStart).count();
      _answers = 0;
      _windowStart = now;
      _status.ok(
          std::format("{} answers at {:.1f} Hz", _camera->source(), rate));
    }
    // The protocol's own pace; a command cuts the wait short.
    const auto due = roundStart + _camera->interval();
    std::unique_lock lock(_impl.mutex);
    _impl.wake.wait_until(lock, due, [&] { return !_impl.pending.empty(); });
    return true;
  }
  Clock::time_point lastHeard() const override { return _heard; }
  std::string describe() const override {
    return std::format("Asking {}", _camera->source());
  }

private:
  PhPtzCameraResource::Impl &_impl;
  PhStatus &_status;
  std::unique_ptr<PhPtzCamera> _camera;
  PhPtzReading _known;
  int _misses = 0;
  int _answers = 0;
  Clock::time_point _heard{};
  Clock::time_point _windowStart = Clock::now();
};

} // namespace

PhPtzCameraResource::PhPtzCameraResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  // The head is the device, seen as the scene sees it.
  _impl->pose->setToDevice(phSensorOpticalToScene());
  setSensors({_impl->pose, _impl->lens});
  setActuators({_impl->pan, _impl->tilt, _impl->panSpeed, _impl->tiltSpeed,
                _impl->zoom, _impl->focus, _impl->iris, _impl->autoFocus});
  _impl->connectActuators();
}

PhPtzCameraResource::~PhPtzCameraResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhPtzCameraResource::openDriver(std::string &why) {
  auto camera = openCamera(why);
  if (!camera)
    return nullptr;
  return std::make_unique<PtzDriver>(*_impl, statusReporter(),
                                     std::move(camera));
}

void PhPtzCameraResource::onDisable() {
  PhDeviceResource::onDisable();
  // What it was told is not what it is doing when it next starts.
  for (const auto &actuator : actuators())
    actuator->reset();
}

PH_REGISTRATION {
  PhType<PhPtzCameraResource>("PtzCameraResource")
      .module("Resource")
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device");
}

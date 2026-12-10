#include "resource/device/PhRobotSupervisorResource.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "device/actuator/PhActuator.hpp"
#include "device/actuator/PhJointStates.hpp"
#include "device/sensor/PhGravityEstimate.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
#include <sstream>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

// How often it watches and moves the hold pose.
constexpr auto kPeriod = std::chrono::milliseconds(10);
// Hold then Damp: limp once there, or after this long trying.
constexpr double kHoldBeforeDamp = 3.0;
// Close enough to a hold pose to count as there, rad (or m).
constexpr float kThere = 0.02f;

// What a trip leaves the robot doing.
enum class After { Hold, HoldThenDamp, Damp };

struct Coupled {
  std::string joint; // the one whose angle sets the interval
  std::string other; // the one kept inside it
  std::vector<std::array<float, 3>> rows; // at, min, max; sorted by at
};

std::vector<Coupled> parseCoupled(const std::string &text) {
  std::map<std::pair<std::string, std::string>, Coupled> pairs;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    std::istringstream in(line.substr(0, line.find('#')));
    std::string joint, other;
    std::array<float, 3> row{};
    if (!(in >> joint >> other >> row[0] >> row[1] >> row[2]))
      continue;
    auto &entry = pairs[{joint, other}];
    entry.joint = joint;
    entry.other = other;
    entry.rows.push_back(row);
  }
  std::vector<Coupled> out;
  for (auto &[key, entry] : pairs) {
    std::ranges::sort(entry.rows, {}, [](const auto &r) { return r[0]; });
    out.push_back(std::move(entry));
  }
  return out;
}

std::map<std::string, float> parsePose(const std::string &text) {
  std::map<std::string, float> pose;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    std::istringstream in(line.substr(0, line.find('#')));
    std::string name;
    float value = 0.0f;
    if (in >> name >> value)
      pose[name] = value;
  }
  return pose;
}

// The interval a coupled row set gives at `at`, held flat outside the rows.
std::pair<float, float> interval(const Coupled &c, float at) {
  const auto &rows = c.rows;
  if (at <= rows.front()[0])
    return {rows.front()[1], rows.front()[2]};
  if (at >= rows.back()[0])
    return {rows.back()[1], rows.back()[2]};
  for (size_t i = 1; i < rows.size(); ++i)
    if (at <= rows[i][0]) {
      const auto &a = rows[i - 1];
      const auto &b = rows[i];
      const float t = (at - a[0]) / std::max(b[0] - a[0], 1e-9f);
      return {a[1] + t * (b[1] - a[1]), a[2] + t * (b[2] - a[2])};
    }
  return {rows.back()[1], rows.back()[2]};
}

// Where an actuator is meant to be: its command, else what it measured.
std::optional<float> whereIs(const PhActuator &actuator) {
  if (actuator.hasTarget())
    return actuator.target();
  if (actuator.hasFeedback())
    return actuator.feedback();
  return std::nullopt;
}

} // namespace

struct PhRobotSupervisorResource::Impl {
  PhRobotSupervisorResource *owner = nullptr;

  mutable std::mutex mutex;
  std::vector<std::shared_ptr<PhSensorSourceResource>> devices;
  PhRef<PhSensorSourceResource> imu;
  PhRobotSupervisorMode mode = PhRobotSupervisorMode::Damp;
  std::string holdPoseText;
  std::map<std::string, float> holdPose;
  float holdSpeed = 0.5f;
  std::string coupledText;
  std::vector<Coupled> coupled;
  float commandTimeout = 0.5f;
  float staleTimeout = 0.1f;
  int missedFrames = 3;
  float warnTemperature = 55.0f;
  float maxTemperature = 65.0f;
  int cells = 3;
  float warnCellVoltage = 3.5f;
  float minCellVoltage = 3.3f;
  float maxVoltage = 13.0f;
  float maxTilt = 60.0f;
  bool standingUp = false;

  std::string trip;
  std::string warnings; // what is warned of now, ", " between
  After after = After::Damp;
  bool estopped = false;
  // What a trip was for, as last seen: clearTrip() refuses while it holds.
  std::string cause;
  // The mode's work begins again when it is entered.
  bool entered = false;
  Clock::time_point enteredAt;
  // Commands pass only once every watched device has reported.
  bool ready = false;

  std::atomic<int64_t> lastCommandNs{0};
  std::shared_ptr<PhJointStateSensor> joints =
      std::make_shared<PhJointStateSensor>("Joints", 64);

  PhStatus &status() const { return owner->status(); }

  // The actuator of `name` on one of the devices.
  std::shared_ptr<PhActuator> inner(const std::string &name) const {
    for (const auto &device : devices)
      if (device)
        if (auto actuator = device->findActuator(name))
          return actuator;
    return nullptr;
  }

  // A command from whoever drives the robot, on their thread.
  void command(const std::string &name, float value) {
    lastCommandNs = PhFrameStamp::now();
    std::shared_ptr<PhActuator> target;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (mode != PhRobotSupervisorMode::Active || !trip.empty() || !ready)
        return;
      target = inner(name);
      if (!target)
        return;
      for (const Coupled &c : coupled)
        if (c.other == name)
          if (const auto at = inner(c.joint))
            if (const auto where = whereIs(*at)) {
              const auto [lo, hi] = interval(c, *where);
              value = std::clamp(value, lo, std::max(lo, hi));
            }
    }
    target->command(value);
  }

  // Trip: why, and what the robot does now. The first reason stands.
  void tripFor(std::string why, After then) {
    if (!trip.empty())
      return;
    PH_LOG_ERROR("Robot supervisor: {}", why);
    trip = std::move(why);
    after = then;
    mode = then == After::Damp ? PhRobotSupervisorMode::Damp
                               : PhRobotSupervisorMode::Hold;
    entered = false;
  }
};

namespace {

class SupervisorDriver final : public PhSensorSourceResource::Driver {
public:
  using Impl = PhRobotSupervisorResource::Impl;
  explicit SupervisorDriver(Impl &impl) : _impl(impl) {}

  std::string describe() const override { return "Supervisor"; }

  bool pump(std::chrono::milliseconds) override {
    const auto began = Clock::now();
    const float dt = std::chrono::duration<float>(began - _last).count();
    _last = began;
    turn(std::clamp(dt, 0.0f, 0.1f));
    std::this_thread::sleep_until(began + kPeriod);
    return true;
  }

private:
  void turn(float dt) {
    Impl &impl = _impl;
    std::vector<std::shared_ptr<PhSensorSourceResource>> devices;
    PhRef<PhSensorSourceResource> imuRef;
    {
      std::lock_guard<std::mutex> lock(impl.mutex);
      devices = impl.devices;
      imuRef = impl.imu;
    }
    const int64_t now = PhFrameStamp::now();

    // ── What the devices report ─────────────────────────────────────────
    PhJointStateFrame merged;
    merged.stamp.hostTimeNs = now;
    std::vector<std::string> waiting, stale, faults;
    float hottest = -1e9f, lowest = 1e9f, highest = -1e9f;
    std::string hottestName;
    for (const auto &device : devices) {
      if (!device)
        continue;
      const auto sensor = device->find<PhJointStateSensor>();
      if (!sensor)
        continue; // one that does not report (a simulation) is not watched
      const auto frame = sensor->latest();
      const std::string name = device->getName();
      if (!frame) {
        waiting.push_back(name);
        continue;
      }
      const float age = (now - frame->stamp.hostTimeNs) * 1e-9f;
      float timeout;
      int allowed;
      {
        std::lock_guard<std::mutex> lock(impl.mutex);
        timeout = impl.staleTimeout;
        allowed = std::max(0, impl.missedFrames);
      }
      if (age > timeout)
        stale.push_back(std::format("{} ({:.0f} ms)", name, age * 1000.0f));
      size_t offered = 0;
      for (const auto &actuator : device->getActuators())
        offered += actuator ? 1 : 0;
      // A frame short of a joint is a servo that did not answer that cycle;
      // the bus is gone when it keeps on. Every frame is counted, also those
      // published between two turns.
      Missing &missing = _missing[device.get()];
      const uint64_t count = sensor->frameCount();
      if (count < missing.seen)
        missing = {};
      auto fresh = sensor->since(missing.seen);
      fresh.resize(std::min<size_t>(fresh.size(), count - missing.seen));
      int worst = missing.inARow;
      for (const auto &one : fresh) {
        missing.inARow = one->joints.size() < offered ? missing.inARow + 1 : 0;
        worst = std::max(worst, missing.inARow);
      }
      missing.seen = count;
      if (worst > allowed)
        stale.push_back(std::format("{} (a joint missing {} frames in a row)",
                                    name, worst));
      for (const PhJointState &joint : frame->joints) {
        merged.joints.push_back(joint);
        if (joint.fault)
          faults.push_back(joint.name);
        if (!std::isnan(joint.temperature) && joint.temperature > hottest) {
          hottest = joint.temperature;
          hottestName = joint.name;
        }
        if (!std::isnan(joint.voltage)) {
          lowest = std::min(lowest, joint.voltage);
          highest = std::max(highest, joint.voltage);
        }
      }
    }
    impl.joints->publish(merged);

    // The tilt from the body's attitude, gyro and accelerometer together: an
    // accelerometer alone reads a drop, an impact or a hard step as a tilt.
    // Each new sample turns it by the time since the previous one.
    if (auto *imu = imuRef.get())
      if (const auto sensor = imu->find<PhImuSensor>())
        if (const auto frame = sensor->latest();
            frame && frame->hasAccel && frame->stamp.hostTimeNs != _imuNs) {
          const float since =
              _imuNs ? (frame->stamp.hostTimeNs - _imuNs) * 1e-9f : 0.0f;
          _imuNs = frame->stamp.hostTimeNs;
          _attitude.update(frame->hasGyro ? frame->gyro : PhVector3f::Zero(),
                           frame->accel, std::clamp(since, 0.0f, 0.1f));
        }
    const bool hasTilt = _attitude.valid();
    const float tilt = hasTilt ? _attitude.tiltDegrees() : 0.0f;

    // ── Trips ────────────────────────────────────────────────────────────
    std::vector<std::string> warnings;
    PhRobotSupervisorMode mode;
    After after;
    Clock::time_point enteredAt;
    std::map<std::string, float> pose;
    float speed;
    {
      std::lock_guard<std::mutex> lock(impl.mutex);
      impl.ready = waiting.empty();
      std::string cause;
      const auto trip = [&](std::string why, After then) {
        if (cause.empty())
          cause = why;
        impl.tripFor(std::move(why), then);
      };
      if (impl.estopped)
        trip("e-stop", After::Damp);
      if (!stale.empty())
        trip("not hearing from " + join(stale), After::Damp);
      if (hasTilt && tilt > impl.maxTilt && !impl.standingUp)
        trip(std::format("tilted {:.0f} deg: fallen", tilt), After::Damp);
      if (!faults.empty())
        trip("servo fault: " + join(faults), After::HoldThenDamp);
      if (hottest > impl.maxTemperature)
        trip(std::format("{} at {:.0f} C", hottestName, hottest),
             After::HoldThenDamp);
      else if (hottest > impl.warnTemperature)
        warnings.push_back(std::format("{} at {:.0f} C", hottestName, hottest));
      if (impl.cells > 0 && lowest < 1e8f) {
        const float cell = lowest / impl.cells;
        if (cell < impl.minCellVoltage)
          trip(std::format("supply at {:.2f} V a cell", cell),
               After::HoldThenDamp);
        else if (cell < impl.warnCellVoltage)
          warnings.push_back(std::format("supply {:.2f} V a cell", cell));
        if (highest > impl.maxVoltage)
          warnings.push_back(
              std::format("supply at {:.1f} V: the wrong pack?", highest));
      }
      if (impl.mode == PhRobotSupervisorMode::Active && impl.trip.empty() &&
          impl.commandTimeout > 0.0f &&
          (now - impl.lastCommandNs.load()) * 1e-9f > impl.commandTimeout)
        // Not a cause: it holds only in Active, which the trip leaves. As one,
        // clearTrip() would refuse until the next turn noticed it was gone.
        impl.tripFor(std::format("no command for {} s", impl.commandTimeout),
                     After::Hold);
      impl.cause = cause;
      if (!impl.entered) {
        impl.entered = true;
        impl.enteredAt = Clock::now();
        _holding.clear();
        _released = false;
      }
      mode = impl.mode;
      after = impl.after;
      enteredAt = impl.enteredAt;
      pose = impl.holdPose;
      speed = impl.holdSpeed;
    }

    // ── The mode's work ──────────────────────────────────────────────────
    std::vector<std::shared_ptr<PhActuator>> all;
    for (const auto &device : devices)
      if (device)
        for (const auto &actuator : device->getActuators())
          if (actuator)
            all.push_back(actuator);

    if (mode == PhRobotSupervisorMode::Damp && !_released) {
      for (const auto &actuator : all)
        actuator->release();
      _released = true;
    }
    if (mode == PhRobotSupervisorMode::Hold && waiting.empty()) {
      bool there = true;
      for (const auto &actuator : all) {
        const std::string &name = actuator->name();
        auto held = _holding.find(name);
        if (held == _holding.end()) {
          const auto where = whereIs(*actuator);
          if (!where)
            continue;
          held = _holding.emplace(name, *where).first;
        }
        const auto goal = pose.find(name);
        if (goal != pose.end()) {
          const float step = speed * dt;
          held->second += std::clamp(goal->second - held->second, -step, step);
          there = there && std::abs(goal->second - held->second) < kThere;
        }
        actuator->command(held->second);
      }
      const double held =
          std::chrono::duration<double>(Clock::now() - enteredAt).count();
      if (after == After::HoldThenDamp && (there || held > kHoldBeforeDamp)) {
        bool damp = false;
        {
          std::lock_guard<std::mutex> lock(_impl.mutex);
          if (_impl.mode == PhRobotSupervisorMode::Hold) {
            _impl.mode = PhRobotSupervisorMode::Damp;
            _impl.entered = false;
            damp = true;
          }
        }
        // Limp in the same turn it is there, not one later.
        if (damp)
          for (const auto &actuator : all)
            actuator->release();
      }
    }

    // The offered actuators show what the devices' measured.
    for (const auto &proxy : _impl.owner->getActuators()) {
      const auto actuator = _impl.inner(proxy->name());
      if (!actuator)
        continue;
      if (actuator->hasFeedback())
        proxy->setFeedback(actuator->feedback());
      if (actuator->hasPosition())
        proxy->setPosition(actuator->position());
    }

    // ── Status ───────────────────────────────────────────────────────────
    std::string tripText;
    {
      std::lock_guard<std::mutex> lock(_impl.mutex);
      tripText = _impl.trip;
      mode = _impl.mode;
      _impl.warnings = join(warnings);
    }
    const char *modeName = mode == PhRobotSupervisorMode::Active ? "Active"
                           : mode == PhRobotSupervisorMode::Hold ? "Hold"
                                                                 : "Damp";
    std::string text =
        std::format("{}, {} joints", modeName, merged.joints.size());
    if (!waiting.empty())
      text += "; waiting for " + join(waiting);
    if (!warnings.empty())
      text += "; " + join(warnings);
    auto &status = _impl.status();
    if (!tripText.empty())
      status.error(text + "; tripped: " + tripText, {"clearTrip"});
    else if (!warnings.empty() || !waiting.empty())
      status.warning(std::move(text));
    else
      status.ok(std::move(text));
  }

  static std::string join(const std::vector<std::string> &parts) {
    std::string out;
    for (const auto &part : parts)
      out += (out.empty() ? "" : ", ") + part;
    return out;
  }

  Impl &_impl;
  Clock::time_point _last = Clock::now();
  std::map<std::string, float> _holding;
  bool _released = false;
  PhGravityEstimate _attitude;
  int64_t _imuNs = 0; // the IMU sample it last took
  // Per device: the joint-state frames looked at, and how many of the last
  // ones in a row were short of a joint.
  struct Missing {
    uint64_t seen = 0;
    int inARow = 0;
  };
  std::map<const PhSensorSourceResource *, Missing> _missing;
};

} // namespace

PhRobotSupervisorResource::PhRobotSupervisorResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->joints});
  status().info("Choose the devices that move the robot.");
}

PhRobotSupervisorResource::~PhRobotSupervisorResource() { stopDriver(); }

std::unique_ptr<PhSensorSourceResource::Driver>
PhRobotSupervisorResource::openDriver(std::string &) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->devices.empty()) {
      status().info("Choose the devices that move the robot.");
      return nullptr;
    }
    // Opened (or opened again), it starts with the robot limp.
    _impl->mode = PhRobotSupervisorMode::Damp;
    _impl->entered = false;
    _impl->ready = false;
  }
  return std::make_unique<SupervisorDriver>(*_impl);
}

void PhRobotSupervisorResource::onEnable() {
  rebuild();
  PhProcessorResource::onEnable();
}

std::chrono::milliseconds PhRobotSupervisorResource::silenceTimeout() const {
  return std::chrono::milliseconds(0);
}

void PhRobotSupervisorResource::rebuild() {
  std::vector<std::shared_ptr<PhSensorSourceResource>> devices;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    devices = _impl->devices;
  }
  // An actuator still offered keeps its object, for whoever holds it.
  const auto previous = getActuators();
  std::vector<std::shared_ptr<PhActuator>> proxies;
  std::weak_ptr<Impl> weak = _impl;
  for (const auto &device : devices) {
    if (!device)
      continue;
    for (const auto &actuator : device->getActuators()) {
      if (!actuator)
        continue;
      std::shared_ptr<PhActuator> proxy;
      for (const auto &old : previous)
        if (old->name() == actuator->name() && old->type() == actuator->type())
          proxy = old;
      if (!proxy)
        proxy = std::make_shared<PhActuator>(actuator->type(), actuator->name(),
                                             actuator->range());
      proxy->setRange(actuator->range());
      proxy->setMotion(actuator->motion());
      proxy->setToDevice(actuator->toDevice());
      proxy->setHandler([weak, name = actuator->name()](float value) {
        if (const auto impl = weak.lock())
          impl->command(name, value);
      });
      proxies.push_back(std::move(proxy));
    }
  }
  setActuators(std::move(proxies));
}

std::vector<std::shared_ptr<PhSensorSourceResource>>
PhRobotSupervisorResource::getDevices() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->devices;
}

void PhRobotSupervisorResource::setDevices(
    const std::vector<std::shared_ptr<PhSensorSourceResource>> &devices) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->devices.clear();
    for (const auto &device : devices) // it does not supervise itself
      _impl->devices.push_back(device.get() == this ? nullptr : device);
  }
  rebuild();
  restartDriver();
  notifyPropertyChanged("devices");
}

PhRef<PhSensorSourceResource> PhRobotSupervisorResource::getImu() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->imu.shared();
}

void PhRobotSupervisorResource::setImu(PhRef<PhSensorSourceResource> imu) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->imu.shared() == imu.shared())
      return;
    _impl->imu = imu.shared();
  }
  notifyPropertyChanged("imu");
}

PhRobotSupervisorMode PhRobotSupervisorResource::getMode() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->mode;
}

void PhRobotSupervisorResource::setMode(PhRobotSupervisorMode mode) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->mode == mode)
      return;
    if (mode != PhRobotSupervisorMode::Damp && !_impl->trip.empty()) {
      PH_LOG_WARN("Robot supervisor: tripped ({}); clear the trip first",
                  _impl->trip);
      return;
    }
    _impl->mode = mode;
    _impl->entered = false;
    // The watchdog counts from now, not from whenever the last command was.
    _impl->lastCommandNs = PhFrameStamp::now();
  }
  notifyPropertyChanged("mode");
}

std::string PhRobotSupervisorResource::getHoldPose() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->holdPoseText;
}

void PhRobotSupervisorResource::setHoldPose(const std::string &pose) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->holdPoseText == pose)
      return;
    _impl->holdPoseText = pose;
    _impl->holdPose = parsePose(pose);
  }
  notifyPropertyChanged("holdPose");
}

std::string PhRobotSupervisorResource::getCoupledLimits() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->coupledText;
}

void PhRobotSupervisorResource::setCoupledLimits(const std::string &limits) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->coupledText == limits)
      return;
    _impl->coupledText = limits;
    _impl->coupled = parseCoupled(limits);
  }
  notifyPropertyChanged("coupledLimits");
}

#define PH_SUPERVISOR_VALUE(Type, Name, field)                                 \
  Type PhRobotSupervisorResource::get##Name() const {                          \
    std::lock_guard<std::mutex> lock(_impl->mutex);                            \
    return _impl->field;                                                       \
  }                                                                            \
  void PhRobotSupervisorResource::set##Name(Type value) {                      \
    {                                                                          \
      std::lock_guard<std::mutex> lock(_impl->mutex);                          \
      if (_impl->field == value)                                               \
        return;                                                                \
      _impl->field = value;                                                    \
    }                                                                          \
    notifyPropertyChanged(#field);                                             \
  }

PH_SUPERVISOR_VALUE(float, HoldSpeed, holdSpeed)
PH_SUPERVISOR_VALUE(float, CommandTimeout, commandTimeout)
PH_SUPERVISOR_VALUE(float, StaleTimeout, staleTimeout)
PH_SUPERVISOR_VALUE(int, MissedFrames, missedFrames)
PH_SUPERVISOR_VALUE(float, WarnTemperature, warnTemperature)
PH_SUPERVISOR_VALUE(float, MaxTemperature, maxTemperature)
PH_SUPERVISOR_VALUE(int, Cells, cells)
PH_SUPERVISOR_VALUE(float, WarnCellVoltage, warnCellVoltage)
PH_SUPERVISOR_VALUE(float, MinCellVoltage, minCellVoltage)
PH_SUPERVISOR_VALUE(float, MaxVoltage, maxVoltage)
PH_SUPERVISOR_VALUE(float, MaxTilt, maxTilt)
PH_SUPERVISOR_VALUE(bool, StandingUp, standingUp)

#undef PH_SUPERVISOR_VALUE

std::string PhRobotSupervisorResource::getTrip() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->trip;
}

std::string PhRobotSupervisorResource::getWarnings() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->warnings;
}

void PhRobotSupervisorResource::estop() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->estopped = true;
    _impl->tripFor("e-stop", After::Damp);
  }
  notifyPropertyChanged("mode");
}

bool PhRobotSupervisorResource::clearTrip() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->estopped = false;
    if (!_impl->cause.empty() && _impl->cause != "e-stop") {
      PH_LOG_WARN("Robot supervisor: not cleared, still {}", _impl->cause);
      return false;
    }
    if (!_impl->trip.empty())
      PH_LOG_INFO("Robot supervisor: trip cleared ({})", _impl->trip);
    _impl->trip.clear();
    _impl->cause.clear();
    _impl->mode = PhRobotSupervisorMode::Hold;
    _impl->after = After::Hold;
    _impl->entered = false;
  }
  notifyPropertyChanged("mode");
  return true;
}

PH_REGISTRATION {
  PhEnum<PhRobotSupervisorMode>("RobotSupervisorMode")
      .module("Resource")
      .value("Damp", PhRobotSupervisorMode::Damp)
      .value("Active", PhRobotSupervisorMode::Active)
      .value("Hold", PhRobotSupervisorMode::Hold);

  PhType<PhRobotSupervisorResource>("RobotSupervisorResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "robot")
      .type_meta("label", std::string("Robot Supervisor"))
      .property("devices", &PhRobotSupervisorResource::getDevices,
                &PhRobotSupervisorResource::setDevices)
      .meta(PhMeta::RefElement, "SensorSourceResource")
      .meta(PhMeta::Description,
            "The devices that move the robot (a servo bus each, or its "
            "simulation). Their actuators are offered here, passed on while "
            "Active.")
      .property("imu", &PhRobotSupervisorResource::getImu,
                &PhRobotSupervisorResource::setImu)
      .meta(PhMeta::Description,
            "A source with an IMU on the robot's body, z up, for the tilt. "
            "Empty: no fall detection.")
      .property("mode", &PhRobotSupervisorResource::getMode,
                &PhRobotSupervisorResource::setMode)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Damp: every actuator let go. Active: commands pass, clamped. "
            "Hold: commands refused, the joints go to the hold pose. Not "
            "Active or Hold while tripped.")
      .property("holdPose", &PhRobotSupervisorResource::getHoldPose,
                &PhRobotSupervisorResource::setHoldPose)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "Where Hold takes the joints, one a line: <name> <value>. A joint "
            "not listed holds where it is.")
      .property("holdSpeed", &PhRobotSupervisorResource::getHoldSpeed,
                &PhRobotSupervisorResource::setHoldSpeed)
      .meta(PhMeta::Description,
            "How fast Hold moves each joint, rad/s (m/s for a slider).")
      .property("coupledLimits", &PhRobotSupervisorResource::getCoupledLimits,
                &PhRobotSupervisorResource::setCoupledLimits)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "One row a line: <joint> <other> <at> <min> <max>. With <joint> "
            "at <at>, <other> is kept in [<min>, <max>]; rows of a pair are "
            "interpolated, flat past the ends.")
      .property("commandTimeout", &PhRobotSupervisorResource::getCommandTimeout,
                &PhRobotSupervisorResource::setCommandTimeout)
      .meta(PhMeta::Description,
            "Seconds Active waits for a command before it trips to Hold. 0: "
            "no watchdog.")
      .property("staleTimeout", &PhRobotSupervisorResource::getStaleTimeout,
                &PhRobotSupervisorResource::setStaleTimeout)
      .meta(PhMeta::Description,
            "Seconds a device's joint states may be old before it counts as "
            "gone, which damps the robot.")
      .property("missedFrames", &PhRobotSupervisorResource::getMissedFrames,
                &PhRobotSupervisorResource::setMissedFrames)
      .meta(PhMeta::Description,
            "Joint-state frames in a row a device may send short of a joint "
            "(a servo that did not answer) before it counts as gone, which "
            "damps the robot. 0: the first one does.")
      .property("warnTemperature",
                &PhRobotSupervisorResource::getWarnTemperature,
                &PhRobotSupervisorResource::setWarnTemperature)
      .meta(PhMeta::Description, "A joint this hot (C) is warned of.")
      .property("maxTemperature", &PhRobotSupervisorResource::getMaxTemperature,
                &PhRobotSupervisorResource::setMaxTemperature)
      .meta(PhMeta::Description,
            "A joint this hot (C) trips: Hold, then Damp. Below the servos' "
            "own cut-off, so the robot sits before it drops.")
      .property("cells", &PhRobotSupervisorResource::getCells,
                &PhRobotSupervisorResource::setCells)
      .meta(PhMeta::Description,
            "Cells in series in the supply (3 for 3S); 0 turns the voltage "
            "checks off.")
      .property("warnCellVoltage",
                &PhRobotSupervisorResource::getWarnCellVoltage,
                &PhRobotSupervisorResource::setWarnCellVoltage)
      .meta(PhMeta::Description, "Volts a cell under which it warns.")
      .property("minCellVoltage", &PhRobotSupervisorResource::getMinCellVoltage,
                &PhRobotSupervisorResource::setMinCellVoltage)
      .meta(PhMeta::Description,
            "Volts a cell under which it trips: Hold, then Damp.")
      .property("maxVoltage", &PhRobotSupervisorResource::getMaxVoltage,
                &PhRobotSupervisorResource::setMaxVoltage)
      .meta(PhMeta::Description,
            "Supply volts above which it warns of the wrong pack.")
      .property("maxTilt", &PhRobotSupervisorResource::getMaxTilt,
                &PhRobotSupervisorResource::setMaxTilt)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Degrees from upright past which the robot has fallen: Damp.")
      .property("standingUp", &PhRobotSupervisorResource::getStandingUp,
                &PhRobotSupervisorResource::setStandingUp)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "While set, a tilt past maxTilt is not a trip and does not keep "
            "one from clearing: a stand-up behavior is getting the robot up. "
            "Every other trip stands.")
      .readonly_property("trip", &PhRobotSupervisorResource::getTrip)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Why it tripped; empty when it has not.")
      .readonly_property("warnings", &PhRobotSupervisorResource::getWarnings)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "What it warns of now, short of a trip (a hot servo, the supply "
            "low or too high), \", \" between; empty for nothing.")
      .method("estop", &PhRobotSupervisorResource::estop)
      .meta(PhMeta::Description, "Trip now: every actuator let go.")
      .method("clearTrip", &PhRobotSupervisorResource::clearTrip)
      .meta(PhMeta::Description,
            "Forget the trip, into Hold. Refused while its cause still "
            "holds.");
}

#include "resource/ml/PhLocomotionPolicyResource.hpp"

#include "core/PhTensor.hpp"
#include "device/actuator/PhActuator.hpp"
#include "device/actuator/PhJointStates.hpp"
#include "ml/PhLocomotionPolicy.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ml/PhModelResource.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <thread>

struct PhLocomotionPolicyResource::Impl {
  PhLocomotionPolicyResource *owner = nullptr;
  mutable std::mutex mutex;
  PhRef<PhModelResource> model;
  PhRef<PhSensorSourceResource> device;
  PhRef<PhSensorSourceResource> imu;
  bool active = false;
  uint64_t activations = 0; // a new activation starts a fresh history
  float commandX = 0.0f;
  float commandY = 0.0f;
  float commandYaw = 0.0f;

  PhStatus &status() const { return owner->status(); }
};

namespace {

using Clock = std::chrono::steady_clock;

class PolicyDriver final : public PhSensorSourceResource::Driver {
public:
  using Impl = PhLocomotionPolicyResource::Impl;

  PolicyDriver(Impl &impl, std::unique_ptr<PhMlSession> session,
               PhPolicySpec spec)
      : _impl(impl), _session(std::move(session)), _spec(spec),
        _observation(spec) {
    _input = _session->inputSpecs().front().name;
    _period = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(_spec.period));
    _next = Clock::now() + _period;
    _lastAction.assign(_spec.joints.size(), 0.0f);
  }

  std::string describe() const override {
    return std::format("Policy at {:.0f} Hz", 1.0 / _spec.period);
  }

  bool pump(std::chrono::milliseconds) override {
    std::this_thread::sleep_until(_next);
    const auto woke = Clock::now();
    const double late =
        std::chrono::duration<double, std::milli>(woke - _next).count();
    // A step that came late does not make the next ones crowd in after it.
    _next += _period;
    if (_next < woke)
      _next = woke + _period;
    _maxLate = std::max(_maxLate, late);
    step();
    if (const auto span = woke - _counted; span >= std::chrono::seconds(1)) {
      _shown = {_steps / std::chrono::duration<double>(span).count(), _maxLate,
                _maxInfer};
      _steps = 0;
      _maxLate = _maxInfer = 0.0;
      _counted = woke;
    }
    ++_steps;
    return true;
  }

private:
  void step() {
    PhRef<PhSensorSourceResource> deviceRef, imuRef;
    bool active;
    uint64_t activations;
    float vx, vy, wz;
    {
      std::lock_guard<std::mutex> lock(_impl.mutex);
      deviceRef = _impl.device;
      imuRef = _impl.imu;
      active = _impl.active;
      activations = _impl.activations;
      vx = std::clamp(_impl.commandX, _spec.commandX.first,
                      _spec.commandX.second);
      vy = std::clamp(_impl.commandY, _spec.commandY.first,
                      _spec.commandY.second);
      wz = std::clamp(_impl.commandYaw, _spec.commandYaw.first,
                      _spec.commandYaw.second);
    }
    auto *device = deviceRef.get();
    auto *imu = imuRef.get();
    const float dt = static_cast<float>(_spec.period);

    // The body: gravity kept up to date even while not active.
    std::shared_ptr<const PhImuFrame> body;
    if (imu)
      if (const auto sensor = imu->find<PhImuSensor>())
        body = sensor->latest();
    if (body && body->hasGyro && body->hasAccel)
      _gravity.update(body->gyro, body->accel, dt);

    std::string missing;
    if (!device)
      missing = "a device to command";
    else if (!body || !_gravity.valid())
      missing = "the IMU";

    // The joints: where each is, and how fast it turns.
    std::vector<float> position, velocity;
    std::map<std::string, float> measured;
    if (missing.empty())
      if (const auto sensor = device->find<PhJointStateSensor>())
        if (const auto frame = sensor->latest())
          for (const PhJointState &joint : frame->joints)
            measured[joint.name] = joint.velocity;
    for (size_t i = 0; i < _spec.joints.size() && missing.empty(); ++i) {
      const auto actuator = device->findActuator(_spec.joints[i]);
      if (!actuator || !actuator->hasFeedback()) {
        missing = _spec.joints[i];
        break;
      }
      const float at = actuator->feedback();
      position.push_back(at - _spec.defaultPose[i]);
      const auto it = measured.find(_spec.joints[i]);
      const float was = _previous.size() > i ? _previous[i] : at;
      velocity.push_back(it != measured.end() && std::isfinite(it->second)
                             ? it->second
                             : (at - was) / dt);
    }
    if (missing.empty()) {
      _previous.clear();
      for (size_t i = 0; i < position.size(); ++i)
        _previous.push_back(position[i] + _spec.defaultPose[i]);
    }

    if (!active || activations != _activations) {
      _activations = activations;
      _observation.reset();
      std::fill(_lastAction.begin(), _lastAction.end(), 0.0f);
      _gaitSteps = 0; // the gait clock starts at phase 0, as in training
    }
    if (!missing.empty()) {
      report(active, "waiting for " + missing);
      return;
    }
    if (!active) {
      report(false, {});
      return;
    }

    const PhVector3f gravity = _gravity.projected();
    std::vector<float> observation;
    std::string error;
    if (!_observation.build(
            {{"base_ang_vel", {body->gyro.x(), body->gyro.y(), body->gyro.z()}},
             {"projected_gravity", {gravity.x(), gravity.y(), gravity.z()}},
             {"velocity_command", {vx, vy, wz}},
             {"joint_pos_rel", position},
             {"joint_vel", velocity},
             {"last_action", _lastAction},
             {"gait_phase", phPolicyGaitPhase(_spec, _gaitSteps)}},
            observation, error)) {
      report(true, error);
      return;
    }

    const auto began = Clock::now();
    const PhTensorMap outputs = _session->run(
        {{_input,
          PhTensor::fromFloats({1, static_cast<int64_t>(observation.size())},
                               observation.data())}});
    _maxInfer =
        std::max(_maxInfer,
                 std::chrono::duration<double, std::milli>(Clock::now() - began)
                     .count());
    const PhTensor *out =
        outputs.empty() ? nullptr : outputs.begin()->second.get();
    if (!out || !out->floatData() ||
        out->elementCount() != static_cast<int64_t>(_spec.joints.size())) {
      report(true, "the model gave no action of the joints' size");
      return;
    }
    const std::vector<float> action(out->floatData(),
                                    out->floatData() + out->elementCount());
    const std::vector<float> targets = phPolicyTargets(_spec, action);
    for (size_t i = 0; i < targets.size(); ++i)
      if (const auto actuator = device->findActuator(_spec.joints[i]))
        actuator->command(targets[i]);
    // last_action is the clipped action, as in training (policy_io.yaml).
    _lastAction = phPolicyClipAction(_spec, action);
    ++_gaitSteps;
    report(true, {});
  }

  void report(bool active, const std::string &problem) {
    std::string text = std::format(
        "{}, {:.1f} steps/s, late by at most {:.1f} ms, model {:.1f} ms",
        active ? "Walking" : "Standing by", _shown.rate, _shown.maxLate,
        _shown.maxInfer);
    if (!problem.empty())
      _impl.status().warning(text + "; " + problem);
    else
      _impl.status().ok(std::move(text));
  }

  struct Shown {
    double rate = 0.0, maxLate = 0.0, maxInfer = 0.0;
  };

  Impl &_impl;
  std::unique_ptr<PhMlSession> _session;
  PhPolicySpec _spec;
  PhPolicyObservation _observation;
  PhGravityEstimate _gravity;
  std::string _input;
  Clock::duration _period{};
  Clock::time_point _next;
  std::vector<float> _lastAction;
  std::vector<float> _previous;
  uint64_t _activations = 0;
  uint64_t _gaitSteps = 0; // policy steps since activation: the gait clock
  int _steps = 0;
  double _maxLate = 0.0, _maxInfer = 0.0;
  Shown _shown;
  Clock::time_point _counted = Clock::now();
};

} // namespace

PhLocomotionPolicyResource::PhLocomotionPolicyResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  status().info("Choose the policy model and the device it commands.");
}

PhLocomotionPolicyResource::~PhLocomotionPolicyResource() { stopDriver(); }

std::unique_ptr<PhSensorSourceResource::Driver>
PhLocomotionPolicyResource::openDriver(std::string &why) {
  PhRef<PhModelResource> modelRef;
  PhRef<PhSensorSourceResource> deviceRef;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    modelRef = _impl->model;
    deviceRef = _impl->device;
  }
  auto *model = modelRef.get();
  if (!model || model->path().empty()) {
    status().info("Choose the policy model.");
    return nullptr;
  }
  auto session = model->openWorkerSession();
  if (!session || !session->isValid() || session->inputSpecs().empty()) {
    why = std::format("{} does not load", model->path());
    return nullptr;
  }
  PhPolicySpec spec;
  if (!phReadPolicySpec(session->metadata(), spec, why))
    return nullptr;
  if (auto *device = deviceRef.get())
    for (const std::string &joint : spec.joints)
      if (!device->findActuator(joint)) {
        why = std::format("{} has no actuator called {}", device->getName(),
                          joint);
        return nullptr;
      }
  return std::make_unique<PolicyDriver>(*_impl, std::move(session),
                                        std::move(spec));
}

std::chrono::milliseconds PhLocomotionPolicyResource::silenceTimeout() const {
  return std::chrono::milliseconds(0);
}

PhRef<PhModelResource> PhLocomotionPolicyResource::getModel() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->model.shared();
}

void PhLocomotionPolicyResource::setModel(PhRef<PhModelResource> model) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->model.shared() == model.shared())
      return;
    _impl->model = model.shared();
  }
  restartDriver();
  notifyPropertyChanged("model");
}

PhRef<PhSensorSourceResource> PhLocomotionPolicyResource::getDevice() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->device.shared();
}

void PhLocomotionPolicyResource::setDevice(
    PhRef<PhSensorSourceResource> device) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->device.shared() == device.shared())
      return;
    _impl->device = device.shared();
  }
  restartDriver();
  notifyPropertyChanged("device");
}

PhRef<PhSensorSourceResource> PhLocomotionPolicyResource::getImu() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->imu.shared();
}

void PhLocomotionPolicyResource::setImu(PhRef<PhSensorSourceResource> imu) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->imu.shared() == imu.shared())
      return;
    _impl->imu = imu.shared();
  }
  notifyPropertyChanged("imu");
}

bool PhLocomotionPolicyResource::getActive() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->active;
}

void PhLocomotionPolicyResource::setActive(bool active) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->active == active)
      return;
    _impl->active = active;
    ++_impl->activations;
  }
  notifyPropertyChanged("active");
}

#define PH_POLICY_COMMAND(Name, field)                                         \
  float PhLocomotionPolicyResource::get##Name() const {                        \
    std::lock_guard<std::mutex> lock(_impl->mutex);                            \
    return _impl->field;                                                       \
  }                                                                            \
  void PhLocomotionPolicyResource::set##Name(float value) {                    \
    {                                                                          \
      std::lock_guard<std::mutex> lock(_impl->mutex);                          \
      if (_impl->field == value)                                               \
        return;                                                                \
      _impl->field = value;                                                    \
    }                                                                          \
    notifyPropertyChanged(#field);                                             \
  }

PH_POLICY_COMMAND(CommandX, commandX)
PH_POLICY_COMMAND(CommandY, commandY)
PH_POLICY_COMMAND(CommandYaw, commandYaw)

#undef PH_POLICY_COMMAND

PH_REGISTRATION {
  PhType<PhLocomotionPolicyResource>("LocomotionPolicyResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "robot")
      .type_meta("label", std::string("Locomotion Policy"))
      .property("model", &PhLocomotionPolicyResource::getModel,
                &PhLocomotionPolicyResource::setModel)
      .meta(PhMeta::Description,
            "The exported walking policy (ONNX). It carries its contract -- "
            "observation terms, joints, default pose, period -- in its "
            "metadata.")
      .property("device", &PhLocomotionPolicyResource::getDevice,
                &PhLocomotionPolicyResource::setDevice)
      .meta(PhMeta::Description,
            "Whose actuators it commands, by the policy's joint names: a Robot "
            "Supervisor, or a simulated robot's device.")
      .property("imu", &PhLocomotionPolicyResource::getImu,
                &PhLocomotionPolicyResource::setImu)
      .meta(PhMeta::Description,
            "The source of the body IMU, mounted with the body's axes (x "
            "forward, y left, z up).")
      .property("active", &PhLocomotionPolicyResource::getActive,
                &PhLocomotionPolicyResource::setActive)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Whether it commands the joints. Made active, it starts from a "
            "fresh history.")
      .property("commandX", &PhLocomotionPolicyResource::getCommandX,
                &PhLocomotionPolicyResource::setCommandX)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Forward speed asked for, m/s; clamped to what it was trained on.")
      .property("commandY", &PhLocomotionPolicyResource::getCommandY,
                &PhLocomotionPolicyResource::setCommandY)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Sideways speed asked for (left), m/s; clamped to what it was "
            "trained on.")
      .property("commandYaw", &PhLocomotionPolicyResource::getCommandYaw,
                &PhLocomotionPolicyResource::setCommandYaw)
      .meta(PhMeta::Unit, "rad/s")
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Yaw rate asked for (left), rad/s; clamped to what it was trained "
            "on.");
}

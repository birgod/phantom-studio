#include "PhPinActuators.hpp"
#include "PhLog.hpp"
#include "PhPinAccess.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include <algorithm>
#include <mutex>
#include <numbers>

namespace {

constexpr float kDegrees = 180.0f / std::numbers::pi_v<float>;

} // namespace

struct PhPinActuatorResource::Impl {
  PhPinActuatorResource *owner = nullptr; // null once the derived part is gone
  std::shared_ptr<PhActuator> actuator;

  // The editing thread's: the asset and its enable claim.
  PhResourceRef<PhDeviceResource> header;

  // Shared with whoever commands the actuator.
  std::mutex mutex;
  std::shared_ptr<PhPinAccess> pins;
  int pin = -1;
  int claimedPin = -1; // -1 while nothing is claimed
  bool enabled = false;

  void claimLocked() {
    if (!owner || !enabled || !pins || pin < 0 || claimedPin >= 0)
      return;
    if (owner->claim(*pins, pin)) {
      claimedPin = pin;
      return;
    }
    // Said, because a servo that does not move looks exactly like wiring that
    // is wrong.
    PH_LOG_WARN("actuator: '{}' could not claim pin {} of its header",
                owner->getName(), pin);
  }

  void releaseLocked() {
    if (claimedPin >= 0 && owner && pins)
      owner->release(*pins, claimedPin);
    claimedPin = -1;
  }

  void applyLocked(float target) {
    if (claimedPin >= 0 && owner && pins)
      owner->apply(*pins, claimedPin, target);
  }

  // Put the standing command out again, after a reclaim or a change in how
  // it is put out.
  void reapplyLocked() {
    if (actuator->hasTarget())
      applyLocked(actuator->target());
  }
};

PhPinActuatorResource::PhPinActuatorResource(
    std::shared_ptr<PhActuator> actuator)
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->actuator = std::move(actuator);
  std::weak_ptr<Impl> weak = _impl;
  _impl->actuator->setHandler([weak](float target) {
    if (auto impl = weak.lock()) {
      std::lock_guard<std::mutex> lock(impl->mutex);
      impl->applyLocked(target);
    }
  });
  setActuators({_impl->actuator});
}

PhPinActuatorResource::~PhPinActuatorResource() {
  releasePin();
  _impl->actuator->setHandler(nullptr);
}

PhSharedRef<PhDeviceResource> PhPinActuatorResource::getHeader() const {
  return _impl->header.shared();
}

void PhPinActuatorResource::setHeader(PhSharedRef<PhDeviceResource> header) {
  if (_impl->header.shared() == header.shared())
    return;
  // The pin goes back to the old header before the claim on it does.
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->releaseLocked();
  }
  _impl->header.set(header.shared());
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->pins = _impl->header ? _impl->header->findService<PhPinAccess>()
                                : nullptr;
    _impl->claimLocked();
    _impl->reapplyLocked();
    setStreaming(_impl->claimedPin >= 0);
  }
  notifyPropertyChanged("header");
}

int PhPinActuatorResource::getPin() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->pin;
}

void PhPinActuatorResource::setPin(int pin) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->pin == pin)
      return;
    _impl->releaseLocked();
    _impl->pin = pin;
    _impl->claimLocked();
    _impl->reapplyLocked();
    if (_impl->enabled)
      setStreaming(_impl->claimedPin >= 0);
  }
  notifyPropertyChanged("pin");
}

std::string PhPinActuatorResource::getPinListStr() const {
  auto *header = _impl->header.get();
  auto pins = header ? header->findService<PhPinAccess>() : nullptr;
  return pins ? phPinListStr(pins->pins(), needsPwm()) : std::string{};
}

std::shared_ptr<PhActuator> PhPinActuatorResource::actuator() const {
  return _impl->actuator;
}

void PhPinActuatorResource::reapply() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->reapplyLocked();
}

void PhPinActuatorResource::reclaim() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (_impl->claimedPin < 0)
    return;
  _impl->releaseLocked();
  _impl->claimLocked();
  _impl->reapplyLocked();
}

void PhPinActuatorResource::releasePin() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->releaseLocked();
  _impl->owner = nullptr;
}

void PhPinActuatorResource::onEnable() {
  // The header first: the pin is claimed from it.
  _impl->header.setActive(true);
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->enabled = true;
  _impl->pins =
      _impl->header ? _impl->header->findService<PhPinAccess>() : nullptr;
  _impl->claimLocked();
  setStreaming(_impl->claimedPin >= 0);
}

void PhPinActuatorResource::onDisable() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->releaseLocked(); // safe first: limp, off, zero
    _impl->enabled = false;
  }
  _impl->header.setActive(false);
  // What it was told is not what it is doing any more.
  _impl->actuator->reset();
  setStreaming(false);
}

// ── Servo ────────────────────────────────────────────────────────────────

struct PhServoResource::Settings {
  mutable std::mutex mutex;
  float minAngle = -90.0f;
  float maxAngle = 90.0f;
  float minPulse = 500.0f;
  float maxPulse = 2500.0f;
  int frequency = 50;
};

PhServoResource::PhServoResource()
    : PhPinActuatorResource(std::make_shared<PhActuator>(
          PhActuatorType::Position, "Servo")),
      _settings(std::make_unique<Settings>()) {
  updateRange();
}

PhServoResource::~PhServoResource() { releasePin(); }

#define PH_SERVO_SETTING(Type, Getter, Setter, member, name, after)            \
  Type PhServoResource::Getter() const {                                       \
    std::lock_guard<std::mutex> lock(_settings->mutex);                        \
    return _settings->member;                                                  \
  }                                                                            \
  void PhServoResource::Setter(Type value) {                                   \
    {                                                                          \
      std::lock_guard<std::mutex> lock(_settings->mutex);                      \
      if (_settings->member == value)                                          \
        return;                                                                \
      _settings->member = value;                                               \
    }                                                                          \
    after;                                                                     \
    notifyPropertyChanged(name);                                               \
  }

PH_SERVO_SETTING(float, getMinAngle, setMinAngle, minAngle, "minAngle",
                 (updateRange(), reapply()))
PH_SERVO_SETTING(float, getMaxAngle, setMaxAngle, maxAngle, "maxAngle",
                 (updateRange(), reapply()))
PH_SERVO_SETTING(float, getMinPulse, setMinPulse, minPulse, "minPulse",
                 reapply())
PH_SERVO_SETTING(float, getMaxPulse, setMaxPulse, maxPulse, "maxPulse",
                 reapply())
PH_SERVO_SETTING(int, getFrequency, setFrequency, frequency, "frequency",
                 reclaim())

#undef PH_SERVO_SETTING

void PhServoResource::updateRange() {
  float lo, hi;
  {
    std::lock_guard<std::mutex> lock(_settings->mutex);
    lo = std::min(_settings->minAngle, _settings->maxAngle);
    hi = std::max(_settings->minAngle, _settings->maxAngle);
  }
  actuator()->setRange({lo / kDegrees, hi / kDegrees});
}

bool PhServoResource::claim(PhPinAccess &pins, int pin) {
  PhPwmConfig config;
  config.frequencyHz = getFrequency();
  config.duty = 0.0f; // no pulses until the first command: no jump on load
  return pins.acquirePwm(pin, config);
}

void PhServoResource::apply(PhPinAccess &pins, int pin, float target) {
  Settings s;
  {
    std::lock_guard<std::mutex> lock(_settings->mutex);
    s.minAngle = _settings->minAngle;
    s.maxAngle = _settings->maxAngle;
    s.minPulse = _settings->minPulse;
    s.maxPulse = _settings->maxPulse;
    s.frequency = _settings->frequency;
  }
  const float span = s.maxAngle - s.minAngle;
  const float t =
      span != 0.0f
          ? std::clamp((target * kDegrees - s.minAngle) / span, 0.0f, 1.0f)
          : 0.5f;
  const float pulse = s.minPulse + t * (s.maxPulse - s.minPulse);
  pins.setPwmDuty(pin, pulse * 1e-6f * static_cast<float>(s.frequency));
}

void PhServoResource::release(PhPinAccess &pins, int pin) {
  pins.setPwmDuty(pin, 0.0f); // limp
  pins.releasePwm(pin);
}

// ── PWM output ───────────────────────────────────────────────────────────

PhPwmOutputResource::PhPwmOutputResource()
    : PhPinActuatorResource(std::make_shared<PhActuator>(
          PhActuatorType::Level, "Output")) {}

PhPwmOutputResource::~PhPwmOutputResource() { releasePin(); }

int PhPwmOutputResource::getFrequency() const { return _frequency; }

void PhPwmOutputResource::setFrequency(int hz) {
  if (_frequency.exchange(hz) == hz)
    return;
  reclaim();
  notifyPropertyChanged("frequency");
}

bool PhPwmOutputResource::claim(PhPinAccess &pins, int pin) {
  PhPwmConfig config;
  config.frequencyHz = _frequency;
  config.duty = 0.0f;
  return pins.acquirePwm(pin, config);
}

void PhPwmOutputResource::apply(PhPinAccess &pins, int pin, float target) {
  pins.setPwmDuty(pin, target);
}

void PhPwmOutputResource::release(PhPinAccess &pins, int pin) {
  pins.setPwmDuty(pin, 0.0f);
  pins.releasePwm(pin);
}

// ── Digital output ───────────────────────────────────────────────────────

PhDigitalOutputResource::PhDigitalOutputResource()
    : PhPinActuatorResource(std::make_shared<PhActuator>(
          PhActuatorType::Switch, "Output")) {}

PhDigitalOutputResource::~PhDigitalOutputResource() { releasePin(); }

bool PhDigitalOutputResource::getActiveLow() const { return _activeLow; }

void PhDigitalOutputResource::setActiveLow(bool activeLow) {
  if (_activeLow.exchange(activeLow) == activeLow)
    return;
  reclaim(); // the line's resting level changes with it
  notifyPropertyChanged("activeLow");
}

bool PhDigitalOutputResource::claim(PhPinAccess &pins, int pin) {
  PhGpioConfig config;
  config.direction = PhPinDirection::Output;
  config.initialLevel = _activeLow; // off
  return pins.acquireGpio(pin, config);
}

void PhDigitalOutputResource::apply(PhPinAccess &pins, int pin, float target) {
  const bool on = target >= 0.5f;
  pins.writeGpio(pin, on != _activeLow);
}

void PhDigitalOutputResource::release(PhPinAccess &pins, int pin) {
  pins.writeGpio(pin, _activeLow); // off
  pins.releaseGpio(pin);
}

// ── Reflection ───────────────────────────────────────────────────────────

namespace {

// The rows every pin actuator has, on the type itself: an asset's panel shows
// its own type's rows.
template <typename Device> PhType<Device> registerPinActuator(const char *name) {
  return PhType<Device>(name)
          .module("Resource")
          .template constructor<>()
          .template base_class<PhPinActuatorResource>()
          .type_meta(PhMeta::Category, "Device")
          .type_meta(PhMeta::AssetIcon, "target")
          .type_meta(PhMeta::AssetColor, "#3ec7a6")
          .method("getPinListStr",
                  static_cast<std::string (Device::*)() const>(
                      &Device::getPinListStr))
          .property("header",
                    static_cast<PhSharedRef<PhDeviceResource> (Device::*)()
                                    const>(&Device::getHeader),
                    static_cast<void (Device::*)(
                        PhSharedRef<PhDeviceResource>)>(&Device::setHeader))
          .meta(PhMeta::Description,
                "The pin header it is wired to: a device that offers pins.")
          .property("pin",
                    static_cast<int (Device::*)() const>(&Device::getPin),
                    static_cast<void (Device::*)(int)>(&Device::setPin))
          .meta("options_method", "getPinListStr");
}

} // namespace

PH_REGISTRATION {
  // No constructor: what can be created is one of the kinds below.
  PhType<PhPinActuatorResource>("PinActuatorResource")
      .module("Resource")
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device");

  registerPinActuator<PhServoResource>("ServoResource")
      .property("minAngle", &PhServoResource::getMinAngle,
                &PhServoResource::setMinAngle)
      .meta(PhMeta::Description, "One end of the travel, in degrees.")
      .property("maxAngle", &PhServoResource::getMaxAngle,
                &PhServoResource::setMaxAngle)
      .meta(PhMeta::Description, "The other end of the travel, in degrees.")
      .property("minPulse", &PhServoResource::getMinPulse,
                &PhServoResource::setMinPulse)
      .meta(PhMeta::Description,
            "Pulse width at minAngle, in microseconds (500 for most).")
      .property("maxPulse", &PhServoResource::getMaxPulse,
                &PhServoResource::setMaxPulse)
      .meta(PhMeta::Description,
            "Pulse width at maxAngle, in microseconds (2500 for most).")
      .property("frequency", &PhServoResource::getFrequency,
                &PhServoResource::setFrequency)
      .meta(PhMeta::Description, "Pulse rate in Hz (50 for analog servos).");

  registerPinActuator<PhPwmOutputResource>("PwmOutputResource")
      .property("frequency", &PhPwmOutputResource::getFrequency,
                &PhPwmOutputResource::setFrequency);

  registerPinActuator<PhDigitalOutputResource>("DigitalOutputResource")
      .property("activeLow", &PhDigitalOutputResource::getActiveLow,
                &PhDigitalOutputResource::setActiveLow)
      .meta(PhMeta::Description,
            "On drives the line low: a load wired to the supply through it.");
}

#pragma once

#include "core/PhRef.hpp"
#include "device/pin/PhPin.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

class PhPinAccess;

// Actuators wired straight to a pin of a pin header device: a hobby servo on a
// PWM pin, an LED or a motor driver's speed input on a PWM pin, a relay on a
// GPIO line. Nothing about them is a product -- they are what a pin can drive
// -- so they are the engine's, and work on any header a plugin offers.
//
// Each is a device asset with one actuator. It claims its pin while in use and
// lets it go -- the servo limp, the output off -- when the last user lets go,
// so a stopped graph leaves nothing moving.
class PH_API PhPinActuatorResource : public PhDeviceResource {
public:
  // The claim and the header it is on. Public so the actuator's handler can
  // hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  ~PhPinActuatorResource() override;

  // The pin header: any device that offers pins.
  PhRef<PhSensorSourceResource> getHeader() const;
  void setHeader(PhRef<PhSensorSourceResource> header);

  int getPin() const;
  void setPin(int pin);
  // The header's pins this actuator can use, "number\tlabel" per line
  // (options_method).
  std::string getPinListStr() const;

  // The actuator.
  std::shared_ptr<PhActuator> actuator() const;

protected:
  explicit PhPinActuatorResource(std::shared_ptr<PhActuator> actuator);

  // Whether the pin dropdown offers only pins with a PWM generator.
  virtual bool needsPwm() const = 0;
  // Take the pin; false when the header refuses it.
  virtual bool claim(PhPinAccess &pins, int pin) = 0;
  // Put a target out on the claimed pin.
  virtual void apply(PhPinAccess &pins, int pin, float target) = 0;
  // Leave the pin safe and let it go.
  virtual void release(PhPinAccess &pins, int pin) = 0;

  // The settings changed how a target is put out (a pulse range): put the
  // current one out again. Call from a property setter.
  void reapply();
  // The settings changed how the pin is claimed (a frequency): claim it again.
  void reclaim();
  // Let the pin go now and call nothing of the derived type after. A derived
  // type's destructor calls this first, since claim/apply/release are its.
  void releasePin();

  void onEnable() override;
  void onDisable() override;
};

// A hobby servo: angle in, a 50 Hz pulse of 500..2500 us out. A Position
// actuator in radians, over [minAngle, maxAngle]. Nothing is sent until the
// first command, so a servo does not jump to some default when its graph
// loads; and it goes limp (no pulses) when it stops being used.
class PH_API PhServoResource : public PhPinActuatorResource {
public:
  PhServoResource();
  ~PhServoResource() override;

  // The travel, in degrees, as the servo's data sheet gives it.
  float getMinAngle() const;
  void setMinAngle(float degrees);
  float getMaxAngle() const;
  void setMaxAngle(float degrees);
  // The pulse widths at the ends of the travel, in microseconds.
  float getMinPulse() const;
  void setMinPulse(float micros);
  float getMaxPulse() const;
  void setMaxPulse(float micros);
  int getFrequency() const;
  void setFrequency(int hz);

protected:
  bool needsPwm() const override { return true; }
  bool claim(PhPinAccess &pins, int pin) override;
  void apply(PhPinAccess &pins, int pin, float target) override;
  void release(PhPinAccess &pins, int pin) override;

private:
  void updateRange();

  struct Settings;
  std::unique_ptr<Settings> _settings;
};

// A PWM pin as a Level actuator (0..1): an LED's brightness, a fan, a motor
// driver's speed input. Off when it stops being used.
class PH_API PhPwmOutputResource : public PhPinActuatorResource {
public:
  PhPwmOutputResource();
  ~PhPwmOutputResource() override;

  int getFrequency() const;
  void setFrequency(int hz);

protected:
  bool needsPwm() const override { return true; }
  bool claim(PhPinAccess &pins, int pin) override;
  void apply(PhPinAccess &pins, int pin, float target) override;
  void release(PhPinAccess &pins, int pin) override;

private:
  std::atomic<int> _frequency{1000};
};

// A GPIO line as a Switch actuator: a relay, an LED, a solenoid. Off when it
// stops being used. `activeLow` for a load wired to the supply through the pin.
class PH_API PhDigitalOutputResource : public PhPinActuatorResource {
public:
  PhDigitalOutputResource();
  ~PhDigitalOutputResource() override;

  bool getActiveLow() const;
  void setActiveLow(bool activeLow);

protected:
  bool needsPwm() const override { return false; }
  bool claim(PhPinAccess &pins, int pin) override;
  void apply(PhPinAccess &pins, int pin, float target) override;
  void release(PhPinAccess &pins, int pin) override;

private:
  std::atomic<bool> _activeLow{false};
};

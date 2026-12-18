#pragma once

#include "input/PhInput.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <array>
#include <memory>
#include <string>

// One reading of a gamepad: its sticks, triggers and buttons after the
// asset's dead zones. Published on every change (a button edge always on its
// own), so a consumer that reads since() sees every press, however short.
struct PhGamepadFrame {
  static constexpr const char *kKind = "Gamepad";
  PhSensorStamp stamp;
  // Sticks -1..1, +x right and +y up; triggers 0..1 (PhGamepadAxis order).
  std::array<float, kPhGamepadAxisCount> axes{};
  uint64_t buttons = 0; // phGamepadBit per button down
  // False on the reading published when the pad went away: everything at
  // rest, so nothing downstream holds a stick pushed.
  bool connected = false;

  float axis(PhGamepadAxis which) const {
    return axes[static_cast<size_t>(which)];
  }
  bool isDown(PhGamepadButton which) const {
    return buttons & phGamepadBit(which);
  }
};

using PhGamepadSensor = PhSensorOf<PhGamepadFrame>;

// A gamepad as a device asset: "Player 1", "Robot controller". It names which
// pad it means by name and order -- the n-th connected pad whose name
// contains `controller` -- never by the id SDL gives a connection, which
// changes each time one is plugged in.
//
// What it offers:
//   "Gamepad"  sensor (PhGamepadSensor): sticks, triggers, buttons
//   "Motion"   sensor (PhImuSensor): the pad's accelerometer and gyroscope,
//              when it has them -- the IMU node reads it as any IMU
//   "Rumble Low" / "Rumble High"   Level actuators: the two motors
//   "Light Red" / "Light Green" / "Light Blue"   Level actuators: the light
//              bar, on pads that let it be set
//
// Pads are read by PhInputServer on the main thread; this only listens while
// it is in use.
class PH_API PhGamepadResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhGamepadResource();
  ~PhGamepadResource() override;

  // Which connected pads it may be: those whose name contains this
  // (case-insensitive). Empty is any.
  std::string controller() const;
  void setController(const std::string &name);
  // Which of those, in the order they were connected: 0 is the first.
  int index() const;
  void setIndex(int index);

  // How far a stick moves before it counts (0..1 of its throw); past it the
  // stick reads from 0 again, so there is no jump. Pads drift a little at
  // rest.
  float stickDeadZone() const;
  void setStickDeadZone(float deadZone);
  float triggerDeadZone() const;
  void setTriggerDeadZone(float deadZone);

  // The pad it is reading now; empty while none matches.
  std::string connectedName() const;
  // The connected pads' names, one per line (PhMeta::OptionsMethod for
  // controller).
  std::string controllerOptions() const;

  // The latest reading, for a script that polls the pad (a graph reads the
  // "Gamepad" sensor instead): a stick or trigger, and whether a button is
  // down. At rest while no pad is connected or the asset is not in use.
  float getAxis(PhGamepadAxis axis) const;
  bool isButtonDown(PhGamepadButton button) const;
  bool isConnected() const;

protected:
  void onEnable() override;
  void onDisable() override;
};

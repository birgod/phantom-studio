#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

// A physical (or simulated) piece of hardware as a project asset: a camera, a
// scanner, a pin header, a gamepad. What it offers is a sensor source's
// (sensors, actuators, services); what sets it apart is that it is *opened* --
// it claims something outside the engine and can be missing, unplugged or
// refused. One with a thread of its own runs a driver (openDriver, the
// retries and the silence are the sensor source's); one without (a webcam's
// capture, a gamepad) overrides onEnable / onDisable.
class PH_API PhDeviceResource : public PhSensorSourceResource {};

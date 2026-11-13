#pragma once

#include "PhApi.hpp"
#include "PhSensorSourceResource.hpp"

// A physical (or simulated) piece of hardware as a project asset: a camera, a
// scanner, a pin header, a gamepad. What it offers is a sensor source's
// (sensors, actuators, services); what sets it apart is that it is *opened* --
// it claims something outside the engine and can be missing, unplugged or
// refused. That half (reconnecting, the claim, saying what is wrong) belongs
// here as the devices are made to share it.
class PH_API PhDeviceResource : public PhSensorSourceResource {};

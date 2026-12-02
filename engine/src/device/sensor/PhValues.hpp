#pragma once

#include "device/sensor/PhSensors.hpp"

#include <string>
#include <vector>

// Named numbers a device measures each sample: a load cell's force, a power
// monitor's volts and amps, a thermometer. In the units the device's own
// settings give them; one name per value, in the same order.
struct PhValuesFrame {
  static constexpr const char *kKind = "Values";
  PhSensorStamp stamp;
  std::vector<std::string> names;
  std::vector<double> values;
};

using PhValuesSensor = PhSensorOf<PhValuesFrame>;

#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <memory>
#include <span>
#include <string>

// Numbers a graph works out, as a device: a "Values" sensor (PhValuesFrame) of
// what the Publish Values nodes give it. So a Sensor Recorder records a fader
// or a finger on a picture as it does a scanner, and what reads the sensor
// reads the take just the same.
class PH_API PhGraphValuesResource : public PhSensorSourceResource {
public:
  // Opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhGraphValuesResource();
  ~PhGraphValuesResource() override;

  // What `writer` has now, in place of what it had: one sample, of all there
  // is from all of them. Of a name that several have, the last of them says.
  // From any thread.
  void publish(const void *writer, std::span<const std::string> names,
               std::span<const double> values);
  // It has nothing any more. A sample says so, unless it was the last one:
  // then the sensor is quiet.
  void withdraw(const void *writer);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
};

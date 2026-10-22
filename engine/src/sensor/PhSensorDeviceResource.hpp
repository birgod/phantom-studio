#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include "PhSensors.hpp"
#include <memory>
#include <string>
#include <vector>

// A sensor device as a project asset: one physical (or simulated) device,
// referenced from anywhere in the project the way a texture or a webcam is --
// a graph node, a 3D component, a video for a 2D scene -- and shared by all of
// them. It streams while anything that uses it is active (the resource's
// enable count) and stops with the last.
//
// The engine owns this shape and nothing device-specific: a plugin derives a
// resource type per kind of device it drives, gives it the settings that
// device has as ordinary reflected properties (which appear in the property
// panel and are saved with the asset), starts its driver in onEnable, stops it
// in onDisable, and publishes into the sensors it declared with setSensors().
// Registering that type is all it takes for "New Asset" to offer it.
class PH_API PhSensorDeviceResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSensorDeviceResource();
  ~PhSensorDeviceResource() override;

  PhSensorDeviceResource(const PhSensorDeviceResource &) = delete;
  PhSensorDeviceResource &operator=(const PhSensorDeviceResource &) = delete;

  // The sensors this device carries, in the order the plugin declared them.
  // May change when the device's settings do (a stream switched off), so a
  // consumer looks its sensor up again rather than holding on to one; a
  // sensor it still holds just stops receiving samples.
  std::vector<std::shared_ptr<PhSensor>> getSensors() const;

  // The sensor of `type` called `name`; with an empty name, the first of that
  // type. Null when there is none.
  std::shared_ptr<PhSensor> findSensor(PhSensorType type,
                                       const std::string &name = {}) const;
  template <typename S>
  std::shared_ptr<S> find(const std::string &name = {}) const {
    return phSensorCast<S>(findSensor(S::kType, name));
  }

  // Names of the sensors of `type`, one per line: the choices a "which sensor"
  // property offers (options_method).
  std::string getSensorListStr(PhSensorType type) const;
  // Every sensor as "Type/Name", for scripts and the MCP tools.
  std::vector<std::string> getSensorNames() const;

  // Whether the device is producing. False while it is not in use, and while it
  // is in use but cannot run (unplugged, held by another program) -- the plugin
  // keeps trying in that case and says so in the log.
  bool isStreaming() const;

  // Bumped whenever setSensors() changes the set, so a consumer can tell a
  // reconfiguration from a quiet sensor.
  uint64_t getSensorsVersion() const;

protected:
  // Declare the device's sensors. A plugin does it whenever its settings
  // change, enabled or not, so the editor can offer the sensors before
  // anything streams. Notifies, so call it where the resource is edited (its
  // property setters), not from a driver thread.
  void setSensors(std::vector<std::shared_ptr<PhSensor>> sensors);
  // From any thread: the driver's own is the usual one.
  void setStreaming(bool streaming);
};

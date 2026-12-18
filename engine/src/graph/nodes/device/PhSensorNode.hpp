#pragma once

#include "core/PhRef.hpp"
#include "device/sensor/PhSensors.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;

// Base of the source nodes that read one sensor of a device, one node class
// per kind: Camera, Depth, IMU, Range, Laser Scan, Point Cloud, and a plugin's
// own. Holds what they share -- the device asset, which of its sensors of the
// node's kind, and the device's activation while the graph is loaded -- so
// each derived node only turns its kind's sample into pins.
//
// Every node on one device shares that device: the asset is the device, so
// three nodes and a 3D view on one camera are one stream.
class PH_API PhSensorNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // `kind` is the sample type's kKind.
  explicit PhSensorNode(std::string kind);
  ~PhSensorNode() override;

  const std::string &sensorKind() const;

  PhRef<PhSensorSourceResource> device() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  // Which of the device's sensors of this node's kind, by name; empty is the
  // first one.
  const std::string &sensor() const;
  void setSensor(const std::string &name);
  // The device's sensors of this node's kind, one per line
  // (PhMeta::OptionsMethod).
  std::string sensorOptions() const;

protected:
  // The sensor as things stand: looked up each time, since a device's sensors
  // change with its settings. Null without a device or a matching sensor.
  std::shared_ptr<PhSensor> currentSensor() const;
  template <typename S> std::shared_ptr<S> current() const {
    return phSensorCast<S>(currentSensor());
  }

  // Whether `sensor` has published since the last call that answered true
  // (or a different sensor was asked about). What fires "received" once per
  // sample however often the graph steps.
  bool takeNew(const std::shared_ptr<PhSensor> &sensor);
  // The frame count the last takeNew() moved past, for PhSensorOf::since().
  uint64_t lastTaken() const;
};

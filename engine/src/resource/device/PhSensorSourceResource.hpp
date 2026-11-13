#pragma once

#include "PhActuator.hpp"
#include "PhApi.hpp"
#include "PhDeviceService.hpp"
#include "PhResource.hpp"
#include "PhSensors.hpp"
#include <memory>
#include <string>
#include <vector>

// Something that publishes sensors, as a project asset: referenced from
// anywhere in the project the way a texture is -- a graph node, a 3D
// component, a Media Player for a picture it has -- and shared by all of them.
// It runs while anything that uses it is active (the resource's enable count)
// and stops with the last. Three kinds derive from it:
//   PhDeviceResource     hardware it opens (a camera, a scanner, a pin header)
//   PhProcessorResource  processing of other sources (a body tracker, matting)
//   tools                calibration sessions, which show what they see
// Whoever only reads sensors takes this type, so any of the three will do.
//
// What a source offers comes in three shapes:
//   sensors    what it measures, published as it happens (PhSensor): a depth
//              camera's frames, an IMU's samples, an RFID reader's tags
//   actuators  what it moves or switches, commanded and held (PhActuator): a
//              servo's angle, a motor's speed, a relay
//   services   what it does when asked (PhDeviceService): an RFID reader's
//              memory access, a pin header's lines
// A depth camera is all sensors; an RFID reader is a sensor and a service; a
// robot arm is actuators with sensors reporting where they got to.
//
// The engine owns this shape and nothing device-specific: a plugin derives a
// resource type per kind of device it drives, gives it the settings that
// device has as ordinary reflected properties (which appear in the property
// panel and are saved with the asset), starts its driver in onEnable, stops it
// in onDisable, and declares what it offers with setSensors() /
// setActuators() / setServices().
// Registering that type is all it takes for "New Asset" to offer it.
class PH_API PhSensorSourceResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSensorSourceResource();
  ~PhSensorSourceResource() override;

  PhSensorSourceResource(const PhSensorSourceResource &) = delete;
  PhSensorSourceResource &operator=(const PhSensorSourceResource &) = delete;

  // ── Sensors ────────────────────────────────────────────────────────────
  // In the order the plugin declared them. May change when the device's
  // settings do (a stream switched off), so a consumer looks its sensor up
  // again rather than holding on to one; a sensor it still holds just stops
  // receiving samples.
  std::vector<std::shared_ptr<PhSensor>> getSensors() const;

  // The sensor of `kind` (a sample type's kKind) called `name`; with an empty
  // name, the first of that kind. Null when there is none.
  std::shared_ptr<PhSensor> findSensor(const std::string &kind,
                                       const std::string &name = {}) const;
  template <typename S>
  std::shared_ptr<S> find(const std::string &name = {}) const {
    return phSensorCast<S>(findSensor(S::kKind, name));
  }

  // Names of the sensors of `kind`, one per line: the choices a "which
  // sensor" property offers (options_method).
  std::string getSensorListStr(const std::string &kind) const;
  // Every sensor as "Kind/Name", for scripts and the MCP tools.
  std::vector<std::string> getSensorNames() const;

  // ── Actuators ──────────────────────────────────────────────────────────
  // In the order the plugin declared them; may change with the settings, as
  // sensors do.
  std::vector<std::shared_ptr<PhActuator>> getActuators() const;
  // The actuator called `name`; with an empty name, the first one. Null when
  // there is none.
  std::shared_ptr<PhActuator> findActuator(const std::string &name = {}) const;
  // Names of the actuators, one per line (options_method).
  std::string getActuatorListStr() const;
  // Every actuator as "Type/Name", for scripts and the MCP tools.
  std::vector<std::string> getActuatorNames() const;
  // Command the actuator called `name` (PhActuator::command), for scripts and
  // the MCP tools, which hold no actuator. False when there is none.
  bool commandActuator(const std::string &name, float value);

  // ── Services ───────────────────────────────────────────────────────────
  std::vector<std::shared_ptr<PhDeviceService>> getServices() const;
  // The service of `kind` called `name`; with an empty name, the first of
  // that kind. Null when there is none.
  std::shared_ptr<PhDeviceService>
  findService(const std::string &kind, const std::string &name = {}) const;
  template <typename S>
  std::shared_ptr<S> findService(const std::string &name = {}) const {
    return phServiceCast<S>(findService(S::kKind, name));
  }
  // Every service as "kind/Name", for scripts and the MCP tools.
  std::vector<std::string> getServiceNames() const;

  // ── State ──────────────────────────────────────────────────────────────
  // Whether a scene, not hardware, carries out this device's commands and
  // measures what they did: a simulated robot (PhRobotComponent3d). Such a
  // device has no driver of its own, so the scene reports its feedback; a
  // real one's measurements are never written over.
  virtual bool isSimulated() const { return false; }

  // Whether the device is running. False while it is not in use, and while it
  // is in use but cannot run (unplugged, held by another program) -- the plugin
  // keeps trying in that case and says so in the log.
  bool isStreaming() const;

  // Bumped whenever setSensors(), setActuators() or setServices() changes
  // what is offered, so a consumer can tell a reconfiguration from a quiet
  // sensor.
  uint64_t getSensorsVersion() const;

protected:
  // Declare what the device offers. A plugin does it whenever its settings
  // change, enabled or not, so the editor can offer them before anything
  // runs. Notifies, so call it where the resource is edited (its property
  // setters, its constructor), not from a driver thread.
  void setSensors(std::vector<std::shared_ptr<PhSensor>> sensors);
  void setActuators(std::vector<std::shared_ptr<PhActuator>> actuators);
  void setServices(std::vector<std::shared_ptr<PhDeviceService>> services);
  // From any thread: the driver's own is the usual one.
  void setStreaming(bool streaming);
};

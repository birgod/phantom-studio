#pragma once

#include "core/PhDiagnostic.hpp"
#include "device/PhDeviceService.hpp"
#include "device/actuator/PhActuator.hpp"
#include "device/sensor/PhSensors.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <stop_token>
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
public:
  // Opaque; public so the live list can hold it.
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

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
  std::vector<std::shared_ptr<PhSensor>> sensors() const;

  // The sensor of `kind` (a sample type's kKind) called `name`; with an empty
  // name, the first of that kind. Null when there is none.
  std::shared_ptr<PhSensor> findSensor(const std::string &kind,
                                       const std::string &name = {}) const;
  template <typename S>
  std::shared_ptr<S> find(const std::string &name = {}) const {
    return phSensorCast<S>(findSensor(S::kKind, name));
  }

  // Names of the sensors of `kind`, one per line: the choices a "which
  // sensor" property offers (PhMeta::OptionsMethod).
  std::string sensorOptionsOf(const std::string &kind) const;
  // Every sensor as "Kind/Name", for scripts and the MCP tools.
  std::vector<std::string> sensorNames() const;

  // ── Actuators ──────────────────────────────────────────────────────────
  // In the order the plugin declared them; may change with the settings, as
  // sensors do.
  std::vector<std::shared_ptr<PhActuator>> actuators() const;
  // The actuator called `name`; with an empty name, the first one. Null when
  // there is none.
  std::shared_ptr<PhActuator> findActuator(const std::string &name = {}) const;
  // Names of the actuators, one per line (PhMeta::OptionsMethod).
  std::string actuatorOptions() const;
  // Every actuator as "Type/Name", for scripts and the MCP tools.
  std::vector<std::string> actuatorNames() const;
  // Command the actuator called `name` (PhActuator::command), for scripts and
  // the MCP tools, which hold no actuator. False when there is none.
  bool commandActuator(const std::string &name, float value);
  // Let go of the actuator called `name` (PhActuator::release): a servo goes
  // limp. False when there is none.
  bool releaseActuator(const std::string &name);
  // What the actuator called `name` measured (PhActuator::feedback): a servo's
  // angle, a wheel's speed. NaN when there is none or it has not measured yet.
  float actuatorFeedback(const std::string &name) const;

  // ── Services ───────────────────────────────────────────────────────────
  std::vector<std::shared_ptr<PhDeviceService>> services() const;
  // The service of `kind` called `name`; with an empty name, the first of
  // that kind. Null when there is none.
  std::shared_ptr<PhDeviceService>
  findService(const std::string &kind, const std::string &name = {}) const;
  template <typename S>
  std::shared_ptr<S> findService(const std::string &name = {}) const {
    return phServiceCast<S>(findService(S::kKind, name));
  }
  // Every service as "kind/Name", for scripts and the MCP tools.
  std::vector<std::string> serviceNames() const;

  // ── Running ────────────────────────────────────────────────────────────
  // A source that runs on a thread of its own -- a device it opens, a
  // processor reading its inputs -- says how to open it and how to take one
  // turn, and the rest is here, once: the thread runs while the asset is in
  // use; one that will not open says why (in its status, and in the log once
  // per reason) and is tried again; an edit that needs it opened again is
  // tried at once; one that goes quiet is not streaming, and is opened again
  // if it says so.
  using Clock = std::chrono::steady_clock;

  // An open device, run on the device's thread.
  class PH_API Driver {
  public:
    virtual ~Driver();
    // A turn's work, back within about `budget`. False: it failed, and is
    // opened again after retryInterval() (report why on statusReporter()
    // first).
    virtual bool pump(std::chrono::milliseconds budget) = 0;
    // When it last heard from the device, for silenceTimeout(). Never (the
    // default) counts as heard while it is open.
    virtual Clock::time_point lastHeard() const { return {}; }
    // A recording that played to its end.
    virtual bool ended() const { return false; }
    // What it is, for the status and the log ("RS16 at :6699", a serial).
    virtual std::string describe() const { return {}; }
    // Whether it streams now, for a device with no silence that says so itself
    // (a timecode that stopped is open but not streaming).
    virtual bool streams() const { return true; }
  };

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
  uint64_t sensorsVersion() const;

  // How it is doing, and what to press when it is not (PhDiagnostic).
  PhDiagnostic status() const;

  // Stop the worker of every live source whose type `which` picks. The plugin
  // server does it for a plugin's types before the plugin is unmapped: the
  // code a worker runs is the plugin's.
  static void
  stopWorkersOf(const std::function<bool(const PhTypeInfo *)> &which);

protected:
  // Open it, on its thread. Null with the reason in `why` when it
  // cannot now: an error, logged once. Null with `why` empty when what it
  // waits for is a step of the person's ("Choose its port"), which it reports
  // on statusReporter() itself. Either way it is asked again after
  // retryInterval(). May throw (the message is the reason).
  virtual std::unique_ptr<Driver> openDriver(std::string &why);

  // How long one that would not open (or failed) waits to be tried again.
  virtual std::chrono::milliseconds retryInterval() const {
    return std::chrono::seconds(1);
  }
  // Heard from nothing for this long, it is not streaming. 0: it streams
  // while it is open.
  virtual std::chrono::milliseconds silenceTimeout() const {
    return std::chrono::milliseconds(0);
  }
  // Whether a device gone silent is opened again (a camera that stalls) or
  // left listening until it is back (a scanner on the network).
  virtual bool restartsWhenSilent() const { return false; }
  // Whether a recording that ended plays again from the start, rather than
  // waiting for an edit.
  virtual bool repeatsWhenEnded() const { return false; }
  // Settings that apply to an open device without opening it again, after
  // applyLiveSettingsSoon(). On the device's thread.
  virtual void applyLiveSettings(Driver &driver) { (void)driver; }

  // A setting that changes what is opened: open it again, at once. It also
  // ends a refusal (refuseUntilChanged).
  void restartDriver();
  // A refusal no try fixes -- a password refused, a certificate not trusted:
  // said on statusReporter() with `actions` and logged once, and not opened
  // again until restartDriver() (a setting changed, or a person pressed Test).
  // Tried every retryInterval, a server would lock the account. From
  // openDriver, a driver or any thread; a driver returns false after it.
  void refuseUntilChanged(const std::string &why,
                          std::vector<std::string> actions = {});
  // Why it waits for a change, or empty.
  std::string refusedUntilChanged() const;
  // A setting applyLiveSettings() applies.
  void applyLiveSettingsSoon();
  // The device's thread stops; a derived type's destructor calls this first.
  void stopDriver();

  // Run the driver while the asset is in use. A source with no driver of its
  // own (it does not override openDriver) runs nothing.
  void onEnable() override;
  void onDisable() override;

  // What status() says; report on it from any thread.
  PhStatus &statusReporter() const;

  // A thread that runs `body` while the source is in use: started from
  // onEnable (again after a stop), stopped by stopWorker(). The body returns
  // when its token asks. A derived type's destructor calls stopWorker() first,
  // since the body calls into the derived part.
  void startWorker(std::string name, std::function<void(std::stop_token)> body,
                   PhThread::Priority priority = PhThread::Priority::Normal);
  // Asks the worker to stop and waits for it. Says "Not in use." after.
  void stopWorker();
  bool isWorkerRunning() const;
  // Wakes a worker waiting in waitWorker() (a setting changed).
  void wakeWorker();
  // Waits up to `timeout`, or until woken or asked to stop. On the worker.
  void waitWorker(std::stop_token stop, std::chrono::milliseconds timeout);

  // Declare what the device offers. A plugin does it whenever its settings
  // change, enabled or not, so the editor can offer them before anything
  // runs. Notifies, so call it where the resource is edited (its property
  // setters, its constructor), not from a driver thread.
  void setSensors(std::vector<std::shared_ptr<PhSensor>> sensors);
  void setActuators(std::vector<std::shared_ptr<PhActuator>> actuators);
  void setServices(std::vector<std::shared_ptr<PhDeviceService>> services);
  // From any thread: the driver's own is the usual one.
  void setStreaming(bool streaming);

private:
  void runDriver(std::stop_token stop);
};

#pragma once

#include "PhApi.hpp"
#include "PhSensor.hpp"
#include <chrono>
#include <memory>
#include <string>
#include <vector>

// Raw device handles. A handle is exclusively owned by whoever opened it
// (PhSensorServer), blocking/synchronous by design -- the same contract as
// PhRfidReader and PhSerialPort. Concrete handles live in the backend
// (PhantomRealsense for Intel RealSense cameras, a simulator plugin for
// simulated sensors, or the built-in mock).
//
// Every method of one handle is called from that device's own thread inside
// PhSensorServer, so an implementation needs no locking of its own.
class PH_API PhSensorDevice {
public:
  virtual ~PhSensorDevice() = default;

  // Start streaming what `config` asks for. A stream the device does not have
  // is left out rather than failing the rest; a profile it cannot run falls
  // back to the device's default for that stream. False only when nothing
  // could be started. Called again with a new config after stop().
  virtual bool start(const PhSensorConfig &config) = 0;
  virtual void stop() = 0;

  // Block until the next frames arrive or `timeout` elapses. False on timeout
  // or error; `frames` is only written on true. The handle fills `frames`
  // (kinds, images, readings, device timestamps); the server stamps the
  // device id, sequence and host time.
  virtual bool waitFrames(std::chrono::milliseconds timeout,
                          PhSensorFrameSet &frames) = 0;

  // Device settings. Unimplemented here rather than pure so a backend can
  // answer only what it can do -- the same reason PhRfidReader's memory
  // access returns false by default.
  virtual std::vector<PhSensorOption> options() { return {}; }
  virtual bool setOption(const std::string &name, float value) {
    (void)name;
    (void)value;
    return false;
  }
};

// A source of devices. Plugins implement this and register an instance with
// PhSensorServer, mirroring PhRfidProvider / PhPeripheralProvider.
//
// Providers are not mutually exclusive: a robot can carry a depth camera, a
// LiDAR and an IMU from three vendors at once, and a simulated sensor can sit
// beside a real one. Every registered provider stays live and devices are
// addressed by id.
class PH_API PhSensorProvider {
public:
  virtual ~PhSensorProvider() = default;

  virtual std::string name() const = 0; // "mock" / "realsense" / "mujoco"

  // Devices this backend can currently open, with provider-local ids.
  virtual std::vector<PhSensorDeviceInfo> listDevices() const = 0;

  // Open one of the ids from listDevices(). Null when it cannot be opened.
  virtual std::unique_ptr<PhSensorDevice>
  openDevice(const std::string &id) = 0;
};

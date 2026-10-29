#pragma once

#include <PhDeviceResource.hpp>
#include <cstdint>
#include <memory>
#include <string>

// Where the frames come from. Stored in assets by name.
enum class PhOrbbecInput : uint8_t {
  Camera,    // a camera on USB or the network
  Recording, // a .bag recorded from one (Orbbec Viewer, ob_device_record)
};

// An Orbbec depth camera as a project asset (New Asset > Device > Orbbec
// Device): Femto, Gemini, Astra and the rest the Orbbec SDK drives. Its
// settings are this camera's, as properties; what it measures goes out through
// the engine's sensor interfaces, so everything that reads a sensor -- graph
// nodes, the 3D Sensor component, a Media Player -- works with it unchanged.
//
// Sensors, as enabled and as the camera has them:
//   "Color"       camera, RGB8
//   "Depth"       depth, R32F metres; carries the colour image registered to
//                 its grid when `registerColor` is on
//   "Infrared"    camera, R8 -- or "Infrared 1" / "Infrared 2", the left and
//                 right imagers of a stereo camera
//   "IMU"         acceleration and angular velocity, every sample kept
//
// The device frame is the depth camera's optical frame; every other sensor's
// pose in it comes from the calibration the camera stores.
//
// The camera is found by serial number, which survives replugging; empty takes
// the first one connected. A network camera is found the same way, or by its
// address. It streams while anything uses the asset, keeps trying while it is
// unplugged, and only one asset can drive a given camera at a time.
class PhOrbbecDeviceResource : public PhDeviceResource {
public:
  // The driver and its settings. Public so the module's registry of running
  // drivers (stopAll) can hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhOrbbecDeviceResource();
  ~PhOrbbecDeviceResource() override;

  PhOrbbecInput getInput() const;
  void setInput(PhOrbbecInput input);

  const std::string &getSerial() const;
  void setSerial(const std::string &serial);
  // Connected cameras, "serial\tname (serial)" per line (options_method).
  std::string getDeviceListStr() const;
  // A network camera's IP address, for one not found on its own (another
  // subnet). Wins over the serial number.
  const std::string &getAddress() const;
  void setAddress(const std::string &address);
  // What the camera says it is, once it has been seen.
  std::string getDeviceName() const;

  // Recording. The .bag, and whether it plays again from the start when it
  // ends.
  const std::string &getRecordingPath() const;
  void setRecordingPath(const std::string &path);
  bool getRecordingRepeat() const;
  void setRecordingRepeat(bool repeat);

  bool getColor() const;
  void setColor(bool enabled);
  bool getDepth() const;
  void setDepth(bool enabled);
  bool getInfrared() const;
  void setInfrared(bool enabled);
  bool getImu() const;
  void setImu(bool enabled);

  // Resolution and frame rate, as "640x576@30"; empty is the camera's default.
  // Depth and infrared share one (they come off the same imager). A mode the
  // camera cannot run falls back to its default, with a warning.
  std::string getDepthMode() const;
  void setDepthMode(const std::string &mode);
  std::string getColorMode() const;
  void setColorMode(const std::string &mode);
  // The modes the camera offers, "mode\tlabel" per line, default first
  // (options_method). Known once the camera has streamed.
  std::string getDepthModeListStr() const;
  std::string getColorModeListStr() const;

  // Resample colour onto the depth grid and hand it over with each depth
  // frame: what colours a point cloud. The Color sensor keeps the original.
  bool getRegisterColor() const;
  void setRegisterColor(bool enabled);
  // Resample depth onto the colour grid instead: depth(x, y) and the colour
  // picture's (x, y) are one ray. Wins over registerColor when both are on.
  bool getAlignDepthToColor() const;
  void setAlignDepthToColor(bool enabled);

  // Stop every camera this module is driving and let the SDK go. Called by
  // the plugin before it is unloaded: the drivers' threads, and the SDK's,
  // run code that is unmapped right after.
  static void stopAll();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  void declareSensors();
  void configured(const char *property, bool redeclare);
};

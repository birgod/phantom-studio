#pragma once

#include <PhDeviceResource.hpp>
#include <memory>
#include <string>

// An Intel RealSense camera as a project asset (New Asset > Device >
// Realsense Device). Its settings are this camera's, as properties; what it
// measures goes out through the engine's sensor interfaces, so everything that
// reads a sensor -- graph nodes, the 3D Sensor component, a Media Player --
// works with it unchanged.
//
// Sensors, as enabled:
//   "Color"       camera, RGB8
//   "Depth"       depth, R32F metres; carries the colour image registered to
//                 its grid when `registerColor` is on
//   "Infrared 1"  camera, R8, the left imager ("Infrared 2" the right)
//   "IMU"         acceleration and angular velocity, every sample kept
//
// The device frame is the depth imager's optical frame; every other sensor's
// pose in it comes from the calibration the camera stores.
//
// The camera is found by serial number, which survives replugging and moving
// ports; empty takes the first one connected. It streams while anything uses
// the asset, keeps trying while it is unplugged or held by another program,
// and only one asset can drive a given camera at a time.
class PhRealsenseDeviceResource : public PhDeviceResource {
public:
  // The driver and its settings. Public so the module's registry of running
  // drivers (stopAll) can hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhRealsenseDeviceResource();
  ~PhRealsenseDeviceResource() override;

  const std::string &getSerial() const;
  void setSerial(const std::string &serial);
  // Connected cameras, "serial\tname (serial)" per line (options_method).
  std::string getDeviceListStr() const;
  // What the camera says it is, once it has been seen.
  std::string getDeviceName() const;

  bool getColor() const;
  void setColor(bool enabled);
  bool getDepth() const;
  void setDepth(bool enabled);
  bool getInfrared() const;
  void setInfrared(bool enabled);
  bool getImu() const;
  void setImu(bool enabled);

  // Resolution and frame rate, as "848x480@30"; empty is the camera's
  // default. Depth and infrared share one (they come off the same imagers).
  // A mode the camera cannot run falls back to its default, with a warning.
  std::string getDepthMode() const;
  void setDepthMode(const std::string &mode);
  std::string getColorMode() const;
  void setColorMode(const std::string &mode);
  // The modes the camera offers, "mode\tlabel" per line, default first
  // (options_method). Asked of the camera this asset names, or of the first
  // connected one; with infrared on, depth lists only modes both can run.
  std::string getDepthModeListStr() const;
  std::string getColorModeListStr() const;

  // Resample colour onto the depth grid and hand it over with each depth
  // frame: what colours a point cloud. The Color sensor keeps the original.
  bool getRegisterColor() const;
  void setRegisterColor(bool enabled);
  // Resample depth onto the colour grid instead: depth(x, y) and the colour
  // picture's (x, y) are one ray, for overlays in 2D. Costs more than the
  // other way round, and wins over it when both are on.
  bool getAlignDepthToColor() const;
  void setAlignDepthToColor(bool enabled);

  // The IR projector, which gives the stereo matcher texture on blank walls.
  bool getEmitterEnabled() const;
  void setEmitterEnabled(bool enabled);
  // Its power in milliwatts (0-360 on a D400).
  float getLaserPower() const;
  void setLaserPower(float milliwatts);
  // Colour at its own frame rate in the dark (see the property).
  bool getSteadyColorRate() const;
  void setSteadyColorRate(bool steady);

  // Stop every camera this module is driving. Called by the plugin before it
  // is unloaded: the drivers' threads run this module's code.
  static void stopAll();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  void declareSensors();
  void configChanged();
  void configured(const char *property, bool redeclare);
  void optionsChanged();
};

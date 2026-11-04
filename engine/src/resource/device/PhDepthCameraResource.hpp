#pragma once

#include "PhApi.hpp"
#include "PhDepthCamera.hpp"
#include "PhDeviceResource.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

// A depth camera as a device asset. Everything every such camera needs is here,
// written once; a plugin derives a type per SDK with that SDK's own settings as
// properties and implements only listCameras() and openCamera().
//
// Sensors, as enabled:
//   "Color"       camera, RGB8
//   "Depth"       depth, R32F metres; carries the colour image registered to
//   its
//                 grid when `registerColor` is on
//   "Infrared 1"  camera, R8, the left imager ("Infrared 2" the right)
//   "IMU"         acceleration and angular velocity, every sample kept
//
// The device frame is the depth imager's optical frame; every other sensor's
// pose in it comes from the calibration the camera stores.
//
// The camera is found by serial number, which survives replugging and moving
// ports; empty takes the first one connected. It streams while anything uses
// the asset, keeps trying while it is unplugged or held by another program,
// starts again when it falls silent, and only one asset can drive a given
// camera at a time.
class PH_API PhDepthCameraResource : public PhDeviceResource {
public:
  // The driver thread and its state. Public so the registry stopAll() walks can
  // hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhDepthCameraResource();
  ~PhDepthCameraResource() override;

  std::string getSerial() const;
  void setSerial(const std::string &serial);
  // Connected cameras, "serial\tname (serial)" per line (options_method).
  std::string getDeviceListStr() const;
  // What the camera says it is, once it has been seen.
  std::string getDeviceName() const;
  // Why it is not streaming, or what it is streaming.
  std::string getStatus() const;

  bool getColor() const;
  void setColor(bool enabled);
  bool getDepth() const;
  void setDepth(bool enabled);
  bool getInfrared() const;
  void setInfrared(bool enabled);
  bool getImu() const;
  void setImu(bool enabled);

  // Resolution and frame rate, as "848x480@30"; empty is the camera's default.
  // Depth and infrared share one. A mode the camera cannot run falls back to
  // its default, with a warning.
  std::string getDepthMode() const;
  void setDepthMode(const std::string &mode);
  std::string getColorMode() const;
  void setColorMode(const std::string &mode);
  // The modes the camera offers, "mode\tlabel" per line, default first
  // (options_method). With infrared on, depth lists only modes both can run.
  std::string getDepthModeListStr() const;
  std::string getColorModeListStr() const;

  // Resample colour onto the depth grid and hand it over with each depth frame:
  // what colours a point cloud. The Color sensor keeps the original.
  bool getRegisterColor() const;
  void setRegisterColor(bool enabled);
  // Resample depth onto the colour grid instead: depth(x, y) and the colour
  // picture's (x, y) are one ray, for overlays in 2D. Costs more than the other
  // way round, and wins over it when both are on.
  bool getAlignDepthToColor() const;
  void setAlignDepthToColor(bool enabled);

  // Stop the driver threads of every live resource `which` picks. A plugin
  // calls this from finalize() for its own types: the handles and the code
  // their threads run are the plugin's, and it is unmapped right after.
  static void
  stopAll(const std::function<bool(PhDepthCameraResource &)> &which);

protected:
  // Cameras connected now. Asked from whichever thread shows the dropdown, and
  // kept for a moment, so it need not be cheap, but it may not disturb them.
  virtual std::vector<PhDepthCameraInfo> listCameras() const = 0;

  // Start the camera these settings name, publishing into `sensors`. On the
  // driver thread. Null with the reason in `why` when it cannot start now; it
  // is asked again a second later, and the reason is logged once. May throw.
  virtual std::unique_ptr<PhDepthCamera>
  openCamera(const PhDepthCameraConfig &config,
             const PhDepthCameraSensors &sensors, std::string &why) = 0;

  // Settings that apply to a running camera without restarting it. On the
  // driver thread: after each start, and after each liveSettingsChanged().
  virtual void applyLiveSettings(PhDepthCamera &camera) { (void)camera; }

  // Whether a source that ended (PhDepthCamera::ended) starts again. If not,
  // the thread waits for the settings to change.
  virtual bool repeatsWhenEnded() const { return true; }

  // A setting of the derived type that changes what streams: start again.
  void restartCamera();
  // A setting of the derived type that applies to the running camera.
  void liveSettingsChanged();

  // Stop the thread now. A derived type's destructor calls this first, since
  // the thread calls openCamera() -- code that is gone once the derived part
  // is.
  void stopCamera();

  void onEnable() override;
  void onDisable() override;
};

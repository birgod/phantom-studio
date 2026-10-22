#pragma once

#include <PhSensorProvider.hpp>
#include <memory>

// Intel RealSense cameras through librealsense2. Devices are addressed by
// serial number ("realsense:233522071234"), which survives replugging and
// moving to another port -- a USB path would not.
//
// What a camera hands over, in the engine's units (PhSensor.hpp):
//
//   Color     RGB8
//   Depth     R32F metres (Z16 times the camera's depth units); 0 = no reading
//   Infrared  R8; index 0 is the left imager, 1 the right
//   Accel     m/s^2, Gyro rad/s -- the newest sample, riding on each video set
//
// Every frame's toDevice is its pose in the depth stream's frame, from the
// calibration the camera stores, so colour and depth relate without a guess.
//
// Options are every setting librealsense reports on the camera's sensors,
// named "<sensor>/<option>" ("Stereo Module/Laser Power") because the stereo
// module and the RGB camera share option names.
class PhRealsenseProvider : public PhSensorProvider {
public:
  static constexpr const char *kName = "realsense";

  PhRealsenseProvider();
  ~PhRealsenseProvider() override;

  std::string name() const override;
  std::vector<PhSensorDeviceInfo> listDevices() const override;
  std::unique_ptr<PhSensorDevice> openDevice(const std::string &id) override;

private:
  struct Impl;
  std::shared_ptr<Impl> _impl;
};

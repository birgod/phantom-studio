#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>

// A depth camera that a scene films: the stand-in for a RealSense while the
// rest is simulated. It offers what one does --
//   "Color"  camera sensor (PhCameraSensor): RGBA8 frames with intrinsics
//   "Depth"  depth sensor (PhDepthSensor): metres along the optical axis, on
//            the colour's pixel grid, the colour registered to it
// -- but opens nothing: a camera node in a 3D scene draws its frames
// (PhSimulatedCameraComponent3d, which fills the depth when its device has
// one). So SLAM or an obstacle check reads this in simulation and the real
// camera's asset on the robot, and nothing else changes.
class PH_API PhSimulatedDepthCameraResource : public PhDeviceResource {
private:
  std::shared_ptr<PhCameraSensor> _color;
  std::shared_ptr<PhSensor> _depth;

public:
  PhSimulatedDepthCameraResource();
  ~PhSimulatedDepthCameraResource() override;

  bool isSimulated() const override { return true; }

protected:
  // Nothing to open: the scene that films it is its driver.
  void onEnable() override;
  void onDisable() override;
};

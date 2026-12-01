#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>

// A camera that a scene films: the stand-in for a real camera while the rest
// is simulated. It offers what a webcam does --
//   "Color"  camera sensor (PhCameraSensor): RGBA8 frames with intrinsics
// -- but opens nothing: a camera node in a 3D scene draws its frames
// (PhSimulatedCameraComponent3d). So whatever reads a camera (the Camera
// Sensor node, a tracker) is pointed at this in simulation and at the real
// camera's asset on the robot, and nothing else changes.
class PH_API PhSimulatedCameraResource : public PhDeviceResource {
private:
  std::shared_ptr<PhCameraSensor> _color;

public:
  PhSimulatedCameraResource();
  ~PhSimulatedCameraResource() override;

  bool isSimulated() const override { return true; }

protected:
  // Nothing to open: the scene that films it is its driver.
  void onEnable() override;
  void onDisable() override;
};

#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;

// Films a simulated camera: what this node's camera (a PhCameraComponent3d on
// the same node) sees is published, `rate` times a second, as the frames of a
// simulated device's camera sensor -- a Simulated Camera asset -- with the
// camera's intrinsics. Mounted under a robot's link, it is the robot's own
// camera in simulation, as PhRobotComponent3d is its servos.
//
// When the device has a depth sensor too (a Simulated Depth Camera asset), it
// fills it on the same frames: metres along the optical axis on the colour's
// pixel grid, the colour registered to it, readings outside [minRange,
// maxRange] left as none -- what a RealSense gives SLAM. The camera's far plane
// has to reach maxRange.
//
// It films only while something reads the device (the device streams), so a
// scene left open in the editor costs nothing. A device that is not simulated
// is never written to: a real camera's frames are its own.
class PH_API PhSimulatedCameraComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSimulatedCameraComponent3d();
  ~PhSimulatedCameraComponent3d() override;

  PhSimulatedCameraComponent3d(const PhSimulatedCameraComponent3d &) = delete;
  PhSimulatedCameraComponent3d &
  operator=(const PhSimulatedCameraComponent3d &) = delete;

  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  // The camera sensor of the device to fill, by name; empty is its first.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  // Frames a second.
  float getRate() const;
  void setRate(float hz);

  // The depth's working range, m: nearer or farther is no reading.
  float getMinRange() const;
  void setMinRange(float metres);
  float getMaxRange() const;
  void setMaxRange(float metres);

  // Frames published since the scene loaded.
  int getFrameCount() const;
  PhDiagnostic getStatus() const;

protected:
  void onUnload() override;
  void onUpdateContent() override;
};

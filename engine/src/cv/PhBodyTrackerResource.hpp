#pragma once

#include "PhApi.hpp"
#include "PhDeviceResource.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhModelResource;

// A body tracked by a camera, as a device with a Skeleton sensor ("Body"): a
// person detector and a pose model (PhPoseEstimation.hpp) find the body in the
// camera's picture, and it is put in 3D, on the floor. A Retarget component
// follows it.
//
// With a depth camera (a Depth sensor whose frames carry the colour on the
// depth grid: a RealSense with registerColor on) each keypoint is where its
// depth says. With only a picture (a webcam) the pose model has to give the
// body in 3D -- BlazePose does, in metres about the hips -- and the body is
// put as far away as its size in the picture says. The models are
// project assets (.onnx), loaded here into sessions of this tracker's own:
// it runs them on its own thread, at the camera's rate or as fast as they go,
// always on the newest frame. The one most certainly a person is tracked.
//
// It has no turns to give, only points: the bones are aimed, not twisted, and
// the head follows the neck.
class PH_API PhBodyTrackerResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhBodyTrackerResource();
  ~PhBodyTrackerResource() override;

  PhSharedRef<PhDeviceResource> getCamera() const;
  void setCamera(PhSharedRef<PhDeviceResource> camera);
  // The camera's Depth sensor; empty, its first.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  PhSharedRef<PhModelResource> getDetector() const;
  void setDetector(PhSharedRef<PhModelResource> model);
  PhSharedRef<PhModelResource> getPoseModel() const;
  void setPoseModel(PhSharedRef<PhModelResource> model);

  // How sure the pose model must be of a keypoint for it to count.
  float getThreshold() const;
  void setThreshold(float threshold);
  // Where the camera stands: metres above the floor, degrees pitched down.
  float getCameraHeight() const;
  void setCameraHeight(float metres);
  float getCameraTilt() const;
  void setCameraTilt(float degrees);
  // Left for right, as in a mirror: the performer's right hand moves the
  // figure's left.
  bool getMirror() const;
  void setMirror(bool mirror);
  // How much jitter is smoothed away, 0 to 1. More is steadier and slower.
  float getSmoothing() const;
  void setSmoothing(float smoothing);

  std::string getStatus() const;
  // Camera frames looked at per second (whether anyone was in them).
  float getRate() const;

protected:
  void onEnable() override;
  void onDisable() override;
};

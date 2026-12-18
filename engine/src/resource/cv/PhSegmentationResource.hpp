#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

class PhModelResource;

// What a camera sees, pixel by pixel and as things in space
// (PhSegmentation, PhObjects3d), as a device. "Picture" is the camera's
// picture with the segments painted on, "Labels" each pixel's class + 1 (R8).
// From a depth camera (its depth and the colour registered to it) also
// "Objects" -- each thing standing there with its class, its upright box and
// an id kept while it is seen -- and "Points", their points: a named thing's
// in its class's colour, another's in its id's.
//
// Things are found in a level frame: the camera's axes turned so y is up,
// by its IMU when it has one, else by `tilt`. What stands on the floor is
// found with or without a model: a model names what it knows (a person, a
// chair), and the rest are things of no class -- an obstacle is an obstacle.
// A semantic model's piece of one class comes apart into its things in depth.
//
// The model is a project asset (.onnx) loaded into a session of this asset's
// own, run on its own thread on the newest frame.
class PH_API PhSegmentationResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhSegmentationResource();
  ~PhSegmentationResource() override;

  PhRef<PhSensorSourceResource> source() const;
  void setSource(PhRef<PhSensorSourceResource> source);
  // The source's depth or camera sensor; empty, its first depth sensor, else
  // its first camera.
  const std::string &sensor() const;
  void setSensor(const std::string &name);
  std::string sensorOptions() const;

  PhRef<PhModelResource> model() const;
  void setModel(PhRef<PhModelResource> model);
  float minScore() const;
  void setMinScore(float score);
  int minPixels() const;
  void setMinPixels(int pixels);
  const std::string &classes() const;
  void setClasses(const std::string &classes);
  int inputSize() const;
  void setInputSize(int size);

  bool unnamed() const;
  void setUnnamed(bool on);
  float jumpAngle() const;
  void setJumpAngle(float degrees);
  float joinDistance() const;
  void setJoinDistance(float metres);
  float smallest() const;
  void setSmallest(float metres);
  int minPoints() const;
  void setMinPoints(int points);
  float largest() const;
  void setLargest(float metres);
  float farthest() const;
  void setFarthest(float metres);
  int stride() const;
  void setStride(int stride);
  bool useImu() const;
  void setUseImu(bool on);
  // Degrees the camera looks down, when no IMU says.
  float tilt() const;
  void setTilt(float degrees);

  // Pictures segmented a second.
  float rate() const;

protected:
  void onEnable() override;
  void onDisable() override;
};

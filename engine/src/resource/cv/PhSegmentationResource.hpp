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

  PhRef<PhSensorSourceResource> getSource() const;
  void setSource(PhRef<PhSensorSourceResource> source);
  // The source's depth or camera sensor; empty, its first depth sensor, else
  // its first camera.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  PhRef<PhModelResource> getModel() const;
  void setModel(PhRef<PhModelResource> model);
  float getMinScore() const;
  void setMinScore(float score);
  int getMinPixels() const;
  void setMinPixels(int pixels);
  const std::string &getClasses() const;
  void setClasses(const std::string &classes);
  int getInputSize() const;
  void setInputSize(int size);

  bool getUnnamed() const;
  void setUnnamed(bool on);
  float getJumpAngle() const;
  void setJumpAngle(float degrees);
  float getJoinDistance() const;
  void setJoinDistance(float metres);
  float getSmallest() const;
  void setSmallest(float metres);
  int getMinPoints() const;
  void setMinPoints(int points);
  float getLargest() const;
  void setLargest(float metres);
  float getFarthest() const;
  void setFarthest(float metres);
  int getStride() const;
  void setStride(int stride);
  bool getUseImu() const;
  void setUseImu(bool on);
  // Degrees the camera looks down, when no IMU says.
  float getTilt() const;
  void setTilt(float degrees);

  // Pictures segmented a second.
  float getRate() const;

protected:
  void onEnable() override;
  void onDisable() override;
};

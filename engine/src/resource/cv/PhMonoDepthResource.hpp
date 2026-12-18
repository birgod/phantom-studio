#pragma once

#include "core/PhRef.hpp"
#include "cv/PhMonoDepth.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

class PhModelResource;

// An ordinary camera as a depth camera (PhMonoDepth.hpp): "Depth" is
// published as a depth camera's is -- R32F metres, the camera's lens, its
// picture as the registered colour, its place on the device -- so whatever
// reads a depth camera (points, the Point Cloud Tracker, Segmentation, a
// SLAM) reads this in its place.
//
// A Metres model's depth is scaled for the camera's lens against the one it
// was trained with (`trainedFieldOfView`). A Relative one says only what is
// nearer than what: its nearest is put at `near` and its farthest at `far`,
// fine for an effect, not for measuring. A camera that says nothing of its
// lens is taken as seeing `fieldOfView` degrees up and down.
class PH_API PhMonoDepthResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhMonoDepthResource();
  ~PhMonoDepthResource() override;

  PhRef<PhSensorSourceResource> source() const;
  void setSource(PhRef<PhSensorSourceResource> source);
  // The source's camera sensor; empty, its first.
  const std::string &sensor() const;
  void setSensor(const std::string &name);
  std::string sensorOptions() const;

  PhRef<PhModelResource> model() const;
  void setModel(PhRef<PhModelResource> model);
  PhMonoDepthValues values() const;
  void setValues(PhMonoDepthValues values);
  int inputSize() const;
  void setInputSize(int size);
  float nearDepth() const;
  void setNearDepth(float metres);
  float farDepth() const;
  void setFarDepth(float metres);
  float fieldOfView() const;
  void setFieldOfView(float degrees);
  // Metres: the degrees across the model's training pictures saw, so its
  // depth is scaled for this camera's lens (phDepthForLens); 0 leaves it.
  float trainedFieldOfView() const;
  void setTrainedFieldOfView(float degrees);

  // Pictures made depth a second.
  float rate() const;

protected:
  void onEnable() override;
  void onDisable() override;
};

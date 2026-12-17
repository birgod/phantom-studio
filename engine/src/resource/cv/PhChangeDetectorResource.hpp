#pragma once

#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

// What changed in a place since it was mapped (PhMapChanges.hpp), as a
// device: "Changes" (what is there now that was not, green, and what was
// there that is not, red: points of the map) and "Objects" (them as things in
// boxes, labelled "added" or "removed", each keeping an id).
//
// The camera is a depth camera; where it is comes from a Pose sensor -- a
// SLAM's "Pose", in its map -- or, with none, it stands still and the map is
// its own scene axes. The reference is a point cloud sensor's (a SLAM's
// "Map": a map loaded to find the way in, or the one being made, taken as it
// is with Take Reference), a file of one saved on another day (Save
// Reference), or, with neither, learnt from what the camera sees for the
// first seconds.
//
// A source's reference is in the pose's map. A file's was made in another:
// before anything is compared it is found in today's map (the pose source's
// point cloud, or learnt from the camera) by its shapes, with nothing to start
// from, and then kept up around the camera as it moves (PhMapAlignment.hpp)
// -- so the camera may be carried at another height, or start somewhere
// else, than the day it was mapped, and either map may be a little bent.
// Changes are told in today's map either way.
class PH_API PhChangeDetectorResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhChangeDetectorResource();
  ~PhChangeDetectorResource() override;

  PhRef<PhSensorSourceResource> source() const;
  void setSource(PhRef<PhSensorSourceResource> source);
  const std::string &sensor() const;
  void setSensor(const std::string &name);
  std::string sensorListStr() const;

  PhRef<PhSensorSourceResource> poseSource() const;
  void setPoseSource(PhRef<PhSensorSourceResource> source);
  const std::string &poseSensor() const;
  void setPoseSensor(const std::string &name);
  std::string poseSensorListStr() const;

  PhRef<PhSensorSourceResource> referenceSource() const;
  void setReferenceSource(PhRef<PhSensorSourceResource> source);
  const std::string &referenceSensor() const;
  void setReferenceSensor(const std::string &name);
  std::string referenceSensorListStr() const;
  // A reference saved before (.ply / .pcd), read when there is no reference
  // source; where Save Reference writes.
  const std::string &referenceFile() const;
  void setReferenceFile(const std::string &path);
  // Which of the pose source's point cloud sensors is today's map, in which
  // a file's reference is looked for.
  const std::string &mapSensor() const;
  void setMapSensor(const std::string &name);
  std::string mapSensorListStr() const;
  // The way of finding it (a registration provider's); empty is the first.
  const std::string &alignMethod() const;
  void setAlignMethod(const std::string &name);
  std::string alignMethodListStr() const;
  // Metres around the camera of today's map held to a reference file's,
  // drawn along as the camera moves; 0 aligns the whole of both.
  float alignRadius() const;
  void setAlignRadius(float metres);
  // Today's map (the pose source's) and the file's both have y up: only a
  // turn about y is looked for.
  bool upright() const;
  void setUpright(bool upright);
  // Seconds of the camera's own frames a reference is learnt from, when
  // there is no reference source.
  float learnTime() const;
  void setLearnTime(float seconds);

  float voxelSize() const;
  void setVoxelSize(float metres);
  float margin() const;
  void setMargin(float metres);
  float marginPerMetre() const;
  void setMarginPerMetre(float fraction);
  int stride() const;
  void setStride(int stride);
  float farthest() const;
  void setFarthest(float metres);
  int confirm() const;
  void setConfirm(int looks);
  int minVoxels() const;
  void setMinVoxels(int voxels);

  // The reference now: the reference source's cloud as it is, or a new
  // learning. What was found against the old one is forgotten.
  void takeReference();
  // Points in the reference; 0 while there is none (or it is being learnt).
  int referencePoints() const;
  // Writes the reference to the reference file.
  void saveReference();
  // Whether a file's reference has been found in today's map (always, for
  // one of today's), how well -- the share of today's map on it -- and where:
  // today's map -> the file's.
  bool isAligned() const;
  float alignFitness() const;
  PhMatrix4f mapToReference() const;

protected:
  void onEnable() override;
  void onDisable() override;
};

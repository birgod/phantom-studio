#pragma once

#include "core/PhRef.hpp"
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
// is with Take Reference), or, with none, learnt from what the camera sees
// for the first seconds. Map and reference are of one frame.
class PH_API PhChangeDetectorResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhChangeDetectorResource();
  ~PhChangeDetectorResource() override;

  PhRef<PhSensorSourceResource> getSource() const;
  void setSource(PhRef<PhSensorSourceResource> source);
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  PhRef<PhSensorSourceResource> getPoseSource() const;
  void setPoseSource(PhRef<PhSensorSourceResource> source);
  const std::string &getPoseSensor() const;
  void setPoseSensor(const std::string &name);
  std::string getPoseSensorListStr() const;

  PhRef<PhSensorSourceResource> getReferenceSource() const;
  void setReferenceSource(PhRef<PhSensorSourceResource> source);
  const std::string &getReferenceSensor() const;
  void setReferenceSensor(const std::string &name);
  std::string getReferenceSensorListStr() const;
  // Seconds of the camera's own frames a reference is learnt from, when
  // there is no reference source.
  float getLearnTime() const;
  void setLearnTime(float seconds);

  float getVoxelSize() const;
  void setVoxelSize(float metres);
  float getMargin() const;
  void setMargin(float metres);
  float getMarginPerMetre() const;
  void setMarginPerMetre(float fraction);
  int getStride() const;
  void setStride(int stride);
  float getFarthest() const;
  void setFarthest(float metres);
  int getConfirm() const;
  void setConfirm(int looks);
  int getMinVoxels() const;
  void setMinVoxels(int voxels);

  // The reference now: the reference source's cloud as it is, or a new
  // learning. What was found against the old one is forgotten.
  void takeReference();
  // Points in the reference; 0 while there is none (or it is being learnt).
  int getReferencePoints() const;

protected:
  void onEnable() override;
  void onDisable() override;
};

#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhDeviceResource;
class PhNode3d;

// Puts the figure under this node into another figure's pose, bone by bone,
// each step: a BVH or an animated character playing in the scene (`source`),
// or a motion capture device's Skeleton sensor (`device`). The two need not be
// built alike -- which node is which bone comes from the names (or each
// figure's PhHumanoidComponent3d), proportions scale the hips' travel, and a
// figure in an A-pose follows one recorded in a T-pose. With `reachHands` the
// arms bend (two-bone IK) to put the hands where the source's are for the
// figure's size, so that hands that meet meet whatever the arms' length.
//
// Laid over the pose under it in the content phase, as IK is, with `weight`
// blending the two; what is saved is the pose under it. An IK after it (a
// two-bone IK on a foot, later in the tree) corrects what it made.
class PH_API PhRetargetComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRetargetComponent3d();
  ~PhRetargetComponent3d() override;

  PhRetargetComponent3d(const PhRetargetComponent3d &) = delete;
  PhRetargetComponent3d &operator=(const PhRetargetComponent3d &) = delete;

  // The figure to follow: the node above its skeleton.
  PhRef<PhNode3d> getSource() const;
  void setSource(PhRef<PhNode3d> source);
  // A device to follow instead, by its Skeleton sensor.
  PhSharedRef<PhDeviceResource> getDevice() const;
  void setDevice(PhSharedRef<PhDeviceResource> device);
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  double getWeight() const;
  void setWeight(double weight);
  bool getTranslateHips() const;
  void setTranslateHips(bool translate);
  bool getScaleTravel() const;
  void setScaleTravel(bool scale);
  // How far the hands are put where the source's are for the figure's size
  // (PhHumanoidRetarget::handReach) by bending the arms, over where turning
  // the bones leaves them: 0 not at all, 1 all the way.
  double getReachHands() const;
  void setReachHands(double weight);
  // PhHumanoidRetargetOptions::forearmTwist.
  double getForearmTwist() const;
  void setForearmTwist(double share);

  std::string getStatus() const;

  void onUpdateContent() override;
  void peelPose() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};

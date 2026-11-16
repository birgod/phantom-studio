#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhSensorSourceResource;
class PhNode3d;

// Whether a retarget follows the hips and legs.
enum class PhRetargetLowerBody : uint8_t {
  // While either knee is seen; otherwise the hips stay put and the legs go
  // to the pose under (someone sitting at a webcam).
  Auto,
  Follow,
  Ignore,
};

// How a retarget takes up its source's pose.
enum class PhRetargetFit : uint8_t {
  // Each bone turned as the source's turned: the figure keeps its own
  // proportions, so where its joints are is where its bones put them.
  Turns,
  // Turned so, then the whole figure solved at once (phSolveFullBody3d) to
  // put its joints on the points the source has seen -- shoulders, elbows,
  // wrists, the neck, hips, knees, ankles -- the feet planted where the legs
  // are not seen. A device's points, in this node's frame; one farther from
  // its neighbours than the figure's bones allow (a wrong depth) is left out.
  Points,
};

// How high a retarget puts the hips while it does not follow them (their
// points or the knees out of view), someone being seen.
enum class PhRetargetHipsHeight : uint8_t {
  // As high as they were last followed: the figure stands as it stood.
  Held,
  // As high as the pose under has them: a sitting animation under it sits.
  PoseUnder,
};

// What a retarget does once the source shows no one: their trunk (the hips,
// or both shoulders) not seen -- a performer who walked out of view. A bone
// lost while the trunk is seen always goes back.
enum class PhRetargetWhenLost : uint8_t {
  // Each bone back to the pose under: an idle animation, if one plays there.
  Return,
  // The last pose, until someone is seen again.
  Hold,
};

// Puts the figure under this node into another figure's pose, bone by bone,
// each step: a BVH or an animated character playing in the scene (`source`),
// or a motion capture device's Skeleton sensor (`device`). The two need not be
// built alike -- which node is which bone comes from the names (or each
// figure's PhHumanoidComponent3d), proportions scale the hips' travel, and a
// figure in an A-pose follows one recorded in a T-pose. With `reachHands` the
// arms bend (two-bone IK) to put the hands where the source's are for the
// figure's size, so that hands that meet meet whatever the arms' length.
//
// A bone the source loses (a device's point out of view) does not snap to
// the pose under: it stays where it was for `lostHold`, eases back over
// `lostFade`, and comes back only once it has been seen for a moment, easing
// in. An elbow lost with its hand seen is bent to put the hand there. Legs not
// seen at all leave the hips where they are (`lowerBody`). With no one seen at
// all (no trunk) the figure may keep its last pose instead (`whenLost`);
// `tracking` says whether anyone is, for a graph to hide or switch what is
// shown.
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
  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);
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
  PhRetargetLowerBody getLowerBody() const;
  void setLowerBody(PhRetargetLowerBody lowerBody);
  PhRetargetFit getFit() const;
  void setFit(PhRetargetFit fit);
  // With Points: the figure made the size of who it follows (scaled about
  // its hips; the size found by what fits the points best), so that its
  // joints can be on all of them at once; otherwise it keeps its size and
  // gets as near as it can.
  bool getMatchSize() const;
  void setMatchSize(bool match);
  // With Points: how much longer (or shorter, to its inverse) a bone may grow
  // to get onto points it cannot reach by turning (phSolveFullBody3d's
  // maxStretch): 1, never.
  double getMaxStretch() const;
  void setMaxStretch(double factor);
  PhRetargetHipsHeight getUnseenHipsHeight() const;
  void setUnseenHipsHeight(PhRetargetHipsHeight height);
  PhRetargetWhenLost getWhenLost() const;
  void setWhenLost(PhRetargetWhenLost whenLost);
  // How long a bone the source has lost stays where it was, then how long it
  // takes to go back to the pose under, seconds.
  double getLostHold() const;
  void setLostHold(double seconds);
  double getLostFade() const;
  void setLostFade(double seconds);

  // Whether the source shows anyone this step: their trunk is followed, or
  // was less than `lostHold` ago.
  bool isTracking() const;

  PhDiagnostic getStatus() const;

  // Following a device: it moves on its own.
  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void peelPose() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};

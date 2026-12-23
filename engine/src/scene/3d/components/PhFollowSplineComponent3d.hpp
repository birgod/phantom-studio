#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhNode3d;

// What comes at the end of the way.
enum class PhSplineEnding {
  Stop,
  Repeat, // from the beginning again
  Return, // back the way it came, and so on
};

// Puts its node on a spline (PhSplineComponent3d): a camera on its rails, a
// train. Where, is `position` -- to be moved by a timeline or a graph -- and as
// far on as `speed` has taken it in the scene's time, evenly, so that the same
// moment is always the same place.
//
// Laid over the pose the node has, as LookAt is, which can be on the same node
// after it to look elsewhere; what is saved is the pose under it.
class PH_API PhFollowSplineComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFollowSplineComponent3d();
  ~PhFollowSplineComponent3d() override;

  PhFollowSplineComponent3d(const PhFollowSplineComponent3d &) = delete;
  PhFollowSplineComponent3d &
  operator=(const PhFollowSplineComponent3d &) = delete;

  PhRef<PhNode3d> spline() const;
  void setSpline(PhRef<PhNode3d> spline);
  // A share of the way: 0 at its beginning, 1 at its end.
  double position() const;
  void setPosition(double share);
  // Metres a second; below 0 backwards.
  double speed() const;
  void setSpeed(double speed);
  PhSplineEnding ending() const;
  void setEnding(PhSplineEnding ending);
  // It faces the way the spline goes, with its own `axis`.
  bool turns() const;
  void setTurns(bool turns);
  PhVector3f axis() const;
  void setAxis(const PhVector3f &axis);
  // From the spline, along right, up and front there, in metres.
  PhVector3f offset() const;
  void setOffset(const PhVector3f &offset);

  // Where it is now, a share of the way.
  double progress() const;
  PhDiagnostic status() const;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void peelPose() override;

protected:
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};

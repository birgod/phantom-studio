#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

// Puts the figure under this node on the ground it stands on: each foot feels
// down for a surface (PhScene3d::castRay, the figure's own geometry left out)
// and goes as far up or down as the ground is from the figure's floor (its
// root's y = 0), lifted as high above it as the pose under it lifts it. The
// legs reach there by two-bone IK, bending the way they already bend; the hips
// come down as far as the lower foot has to, so a leg on a step bends rather
// than the other hanging in the air; a planted foot tips to lie on a slope.
// With `plantFeet` the feet stand on the ground whatever height the pose
// under has them at (a retarget whose hips are where the legs are not seen).
//
// For any figure: an animation, a retarget, a pose left in the editor. Laid
// over the pose under it in the content phase, as the other character IK is,
// with `weight` how much of it shows; what is saved is the pose under it. Put
// it after a Retarget on the same node so it corrects what that made.
class PH_API PhFootPlacementComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFootPlacementComponent3d();
  ~PhFootPlacementComponent3d() override;

  PhFootPlacementComponent3d(const PhFootPlacementComponent3d &) = delete;
  PhFootPlacementComponent3d &
  operator=(const PhFootPlacementComponent3d &) = delete;

  double getWeight() const;
  void setWeight(double weight);
  // How high above the floor a foot looks for ground (a step it climbs), and
  // how far below (a step down); metres.
  double getStepHeight() const;
  void setStepHeight(double metres);
  double getStepDepth() const;
  void setStepDepth(double metres);
  bool getMoveHips() const;
  void setMoveHips(bool move);
  // Put each foot on the ground at the height it stands at rest, however
  // high the pose under has it: a foot in the air comes down (the hips with
  // it, if they must), one through the floor bends the knee. A foot lifted
  // on purpose comes down too.
  bool getPlantFeet() const;
  void setPlantFeet(bool plant);
  bool getAlignFeet() const;
  void setAlignFeet(bool align);
  // The steepest slope a foot tips to lie on, degrees.
  double getMaxFootAngle() const;
  void setMaxFootAngle(double degrees);
  // How quickly the feet and hips follow the ground: the seconds they take to
  // go most of the way (0, at once).
  double getSmoothing() const;
  void setSmoothing(double seconds);

  PhDiagnostic getStatus() const;

  void onUpdateContent() override;
  void peelPose() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};

#pragma once

#include "core/PhDiagnostic.hpp"
#include "kinematics/PhSwing.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>
#include <string>

// Swings the bones of a model that hang on it: hair, a tail, a skirt, the ears
// of a dog. Each is pulled back to how the pose under has it, lags behind as
// the figure moves, hangs down as that leans over, and stays out of the body,
// whose shape comes from the meshes (PhFigureBodies3d).
//
// On the model's node, in the late content pass: after animation, IK and a
// Ragdoll have posed it, before its skins bend. Laid over the pose and never
// saved. Playing, it goes by the scene's time; stopped, by the clock.
//
// A VRM avatar brings its own, as its author tuned them
// (PhVrmSpringBoneComponent3d).
class PH_API PhSwingComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSwingComponent3d();
  ~PhSwingComponent3d() override;

  // Names of the bones that swing, with all that is under each: separated by
  // commas, * for anything. Empty: those that are called like hair or a tail.
  const std::string &bones() const;
  void setBones(const std::string &bones);

  float stiffness() const;
  void setStiffness(float stiffness);
  float damping() const;
  void setDamping(float damping);
  // Of the scene's, how much pulls them from how they hang at rest.
  float gravity() const;
  void setGravity(float gravity);
  // How much of the way that the figure moves they lag behind.
  float lag() const;
  void setLag(float lag);
  float mostAngle() const;
  void setMostAngle(float degrees);
  float radius() const;
  void setRadius(float radius);
  bool keepsOffBody() const;
  void setKeepsOffBody(bool keeps);
  // The layers of the Colliders that they hit; 0 for none.
  uint32_t collisionMask() const;
  void setCollisionMask(uint32_t mask);
  // The groups of the Particle Forces that move them; 0 for none.
  uint32_t forceMask() const;
  void setForceMask(uint32_t mask);

  // All of them back to how they rest, still.
  void reset();
  // On by so many seconds; 0 holds them where they are.
  void sway(double seconds);

  int boneCount() const;
  PhDiagnostic status() const;

  bool hasLiveContent() const override;
  void lateUpdateContent() override;
  void peelPose() override;

protected:
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
  void onEnabledChanged(bool enabled) override;
};

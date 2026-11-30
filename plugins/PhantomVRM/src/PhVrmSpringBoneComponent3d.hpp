#pragma once

#include <core/PhDiagnostic.hpp>
#include <scene/3d/PhComponent3d.hpp>

#include <memory>
#include <string>

// Sways a VRM avatar's spring bones -- hair, a skirt, a tail -- as VRM's own
// verlet does, so they move as their author tuned them: on from where they
// were, pulled back by their stiffness, down their gravity, kept out of the
// avatar's colliders, felt against the world or their spring's centre.
//
// On the avatar's root, in the late content pass: after the retarget and IK
// have posed it, before its skins bend. Laid over the pose and never saved.
// Playing, it goes by the scene's time; stopped, by the clock, and it asks to
// be drawn again only until it comes to rest. A physics backend may sway them
// instead (`solver`).
class PhVrmSpringBoneComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVrmSpringBoneComponent3d();
  ~PhVrmSpringBoneComponent3d() override;

  PhVrmSpringBoneComponent3d(const PhVrmSpringBoneComponent3d &) = delete;
  PhVrmSpringBoneComponent3d &
  operator=(const PhVrmSpringBoneComponent3d &) = delete;

  // What sways the bones: empty for VRM's own verlet (as the author tuned
  // them), else a physics backend by name ("jolt"), its bodies and joints
  // swaying them -- in its own way.
  const std::string &getSolver() const;
  void setSolver(const std::string &solver);
  // "" and every physics backend, a line each.
  std::string getSolverOptions() const;

  // Puts every bone back where it rests, still: after the avatar was moved a
  // long way at once, say.
  void reset();
  // Sways the bones on by `dt` seconds (0: holds them where they are).
  void sway(double dt);

  PhDiagnostic getStatus() const;

  bool hasLiveContent() const override;
  void lateUpdateContent() override;
  void peelPose() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
  void onEnabledChanged(bool enabled) override;
};

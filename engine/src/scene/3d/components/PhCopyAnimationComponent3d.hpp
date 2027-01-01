#pragma once

#include "core/PhDiagnostic.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhCopyPoser3d.hpp"

#include <memory>
#include <vector>

class PhAnimationResource;

// Which of several clips each copy plays.
enum class PhCopyClipChoice {
  InTurn, // the first, the second... and from the first again
  Random, // each draws its own
};

// Has each copy of the Mesh Copies beside it play animation by itself: an
// audience that claps out of step, a flock that beats its wings. The copies
// have to be of models (PhMeshCopiesComponent3d::shapes), whose bones and parts
// the clips move; the models themselves are left as they are.
//
// The clips go round and round, and stay where they are: how far one goes along
// the floor is taken out of it.
class PH_API PhCopyAnimationComponent3d : public PhComponent3d,
                                          public PhCopyPoser3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCopyAnimationComponent3d();
  ~PhCopyAnimationComponent3d() override;

  PhCopyAnimationComponent3d(const PhCopyAnimationComponent3d &) = delete;
  PhCopyAnimationComponent3d &
  operator=(const PhCopyAnimationComponent3d &) = delete;

  using Animation = std::shared_ptr<PhAnimationResource>;
  // With none, those of each model's own Animation.
  std::vector<Animation> clips() const;
  void setClips(std::vector<Animation> clips);
  PhCopyClipChoice choice() const;
  void setChoice(PhCopyClipChoice choice);

  bool isPlaying() const;
  void setPlaying(bool playing);
  // Each draws its own between the two; below 0 it plays backwards.
  PhVector2f speed() const;
  void setSpeed(const PhVector2f &range);
  // How much of the clip they may be apart: 0 all in step, 1 anywhere in it.
  float spread() const;
  void setSpread(float share);
  int seed() const;
  void setSeed(int seed);
  // Seconds it has gone on for, at a speed of 1.
  double time() const;
  void setTime(double seconds);

  PhDiagnostic status() const;

  std::vector<Clip>
  clipsFor(const std::vector<Named> &ofTheModel) const override;
  PhPoseMix mixOf(uint32_t number,
                  std::span<const PhPosedClip> clips) const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};

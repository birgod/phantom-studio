#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhCopyPoser3d.hpp"

#include <memory>
#include <vector>

class PhAnimationResource;
class PhNode3d;

// What one of a crowd does where it came to.
enum class PhCrowdArrival {
  GoOn,       // to another of the goals
  Stay,       // it stands there
  StartAgain, // it is where it began, and comes once more
};

// Which way a model looks that is not turned.
enum class PhCrowdFront {
  MinusZ, // as people and animals do that were imported
  PlusZ,  // as a VRM 0.x does
};

// Has the copies of the Mesh Copies beside it walk about: from where they stand
// to goals, round what is in the way and round each other, on the ground. Each
// stands, walks or runs as fast as it goes, where the copies are of models
// with such clips.
//
// They go while the scene plays. Nothing of it is physics: they walk through
// bodies, unless those are among the obstacles or among those to avoid.
class PH_API PhCrowdComponent3d : public PhComponent3d, public PhCopyPoser3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCrowdComponent3d();
  ~PhCrowdComponent3d() override;

  PhCrowdComponent3d(const PhCrowdComponent3d &) = delete;
  PhCrowdComponent3d &operator=(const PhCrowdComponent3d &) = delete;

  // Each child of it is one, or it is the one itself. With none they roam.
  PhRef<PhNode3d> goals() const;
  void setGoals(PhRef<PhNode3d> goals);
  PhCrowdArrival arrival() const;
  void setArrival(PhCrowdArrival arrival);
  // What they walk on: all the meshes in and under it. With none it is flat,
  // as high as they stand.
  PhRef<PhNode3d> ground() const;
  void setGround(PhRef<PhNode3d> ground);
  // What they walk round: all the meshes in and under it.
  PhRef<PhNode3d> obstacles() const;
  void setObstacles(PhRef<PhNode3d> obstacles);
  // Whom they keep away from, wherever that goes: each child of it, or it.
  PhRef<PhNode3d> avoided() const;
  void setAvoided(PhRef<PhNode3d> avoided);
  float avoidDistance() const;
  void setAvoidDistance(float metres);

  // Each draws its own between the two, in metres a second.
  PhVector2f speed() const;
  void setSpeed(const PhVector2f &range);
  // Half of how wide each is: how near they come to each other and to walls.
  float radius() const;
  void setRadius(float metres);
  PhCrowdFront front() const;
  void setFront(PhCrowdFront front);
  int seed() const;
  void setSeed(int seed);

  // With none, those of the model whose names say so.
  PhRef<PhAnimationResource> idle() const;
  void setIdle(PhRef<PhAnimationResource> clip);
  PhRef<PhAnimationResource> walk() const;
  void setWalk(PhRef<PhAnimationResource> clip);
  PhRef<PhAnimationResource> run() const;
  void setRun(PhRef<PhAnimationResource> clip);
  // How fast the walk and the run go as they are, for the feet not to slide; 0
  // for what the clip itself goes along.
  float walkSpeed() const;
  void setWalkSpeed(float metresPerSecond);
  float runSpeed() const;
  void setRunSpeed(float metresPerSecond);

  // All of them back to where they began.
  void startAgain();

  // How many there are, and how many of them stand where they wanted to.
  int count() const;
  int arrived() const;
  // Of each: where it is in the world, and how fast it goes.
  std::vector<PhVector3f> places() const;
  std::vector<float> speeds() const;
  PhDiagnostic status() const;

  std::vector<Clip>
  clipsFor(const std::vector<Named> &ofTheModel) const override;
  PhPoseMix mixOf(uint32_t number,
                  std::span<const PhPosedClip> clips) const override;
  std::shared_ptr<const std::vector<PhMeshCopy>> moved() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
  void onStop() override;
};

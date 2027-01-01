#pragma once

#include "kinematics/PhHumanoid.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <span>
#include <vector>

class PhHumanoidMap3d;
class PhNode3d;

// One of the parts that a figure's body is made of to collide with: a capsule
// that goes with a bone, round what of the meshes goes with that bone, and with
// the small ones under it.
struct PH_API PhFigureBody3d {
  PhNode3d *node = nullptr;
  int parent = -1; // the one it hangs on, which comes before it
  PhHumanoidBone bone = PhHumanoidBone::Count; // of a human figure

  // At rest, where the mesh was bound: in one frame for all, in metres.
  PhVector3f restPosition{0.0f, 0.0f, 0.0f};
  PhQuaternionf restRotation{1.0f, 0.0f, 0.0f, 0.0f};

  // In the node's frame, in metres: the node's scale is in them already.
  PhVector3f center{0.0f, 0.0f, 0.0f};
  PhVector3f along{0.0f, 1.0f, 0.0f};  // which way the capsule lies
  PhVector3f points{0.0f, 1.0f, 0.0f}; // where the bone goes
  float half = 0.0f;                   // of the line that the capsule is round
  float radius = 0.0f;

  float volume() const;
  // The ends of that line, at rest.
  std::array<PhVector3f, 2> restEnds() const;
};

struct PH_API PhFigureBodies3d {
  // A node that a skin follows, or that is a bone: each after those above it.
  struct Joint {
    PhNode3d *node = nullptr;
    int body = -1; // the one that is its own
  };
  std::vector<PhFigureBody3d> bodies;
  std::vector<Joint> joints;
  // Of a human figure, at rest. Without, there is none of it: `up` is zero.
  PhVector3f up{0.0f, 0.0f, 0.0f};
  PhVector3f forward{0.0f, 0.0f, 0.0f};
  float size = 0.0f; // from end to end, in metres

  bool isHuman() const { return up.squaredNorm() > 0.0f; }
  float volume() const;
};

// How near two capsules come to each other, less than 0 for how deep they are
// in each other.
PH_API float phCapsuleGap(const PhVector3f &a0, const PhVector3f &a1,
                          float aRadius, const PhVector3f &b0,
                          const PhVector3f &b1, float bRadius);

// The parts of the figure under `root`: of a human one, those that a body
// bends at; of any other, its bones that are not too small. Hair and skirts are
// no part of a human figure.
PH_API PhFigureBodies3d phFigureBodiesOf(PhNode3d &root,
                                         PhHumanoidMap3d &human);

// What the above depends on, but for where the nodes are.
PH_API uint64_t phFigureKeyOf(const PhNode3d &root);

#pragma once

#include "kinematics/PhHumanoid.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <string>

class PhNode3d;

// Between a 3D scene and a humanoid: which node of a figure is which bone, and
// the figure's pose as kinematics reads it (PhHumanoid.hpp knows no node).
//
// A figure is the nodes under a root -- a character's node, a BVH's still
// node above its skeleton -- and its frame is the root's: the root moves the
// figure, and nothing measured is relative to the world.

using PhHumanoidNodes3d = std::array<PhNode3d *, kPhHumanoidBoneCount>;

// A figure recognised: which node is which bone, and where each bone stood in
// the root's frame when it was -- as saved (phZeroTransformOf), which for a
// figure not being moved is where it stands. That is its rest from then on: a
// figure an animation plays has no other record of where it stood before
// the animation moved it, so it is taken up before playing (in the editor),
// and taken up again only when the tree under it changes or it is asked.
struct PhHumanoidFigure3d {
  PhHumanoidNodes3d nodes{};
  std::array<PhKinematicPose, kPhHumanoidBoneCount> rest{};
};

// The figure under `root`, remembered while the tree under it stays as it
// is. `overrides` names nodes for bones (VRM's bone name -> a node
// name, or a path from the root); the rest are guessed from the names
// (phGuessHumanoidBones). An override of an empty name leaves a bone out.
class PH_API PhHumanoidMap3d {
public:
  const PhHumanoidFigure3d &
  resolve(PhNode3d &root,
          const std::map<std::string, std::string> &overrides = {});

  // Forgets, so the next resolve guesses again and takes up the rest anew.
  void reset() {
    _signature = 0;
    _by = {};
  }
  // How many times it was: the figure is the same one as long as that is.
  uint64_t count() const { return _count; }

private:
  // As long as these are the same, there is nothing to look at.
  struct By {
    uint64_t scene = 0, root = 0; // PhObject::serial
    uint64_t tree = 0;            // PhTreeChanges::now
    uint64_t namings = 0;         // PhObjectRegistry::namings
    bool operator==(const By &) const = default;
  };
  By _by;
  std::map<std::string, std::string> _overrides;
  uint64_t _count = 0;
  uint64_t _signature = 0;
  PhHumanoidFigure3d _figure;
};

// The figure under `root`: as the root's PhHumanoidComponent3d has it when it
// has one, else as `fallback` recognises it.
PH_API const PhHumanoidFigure3d &phHumanoidFigureOf(PhNode3d &root,
                                                    PhHumanoidMap3d &fallback);

// The figure's pose in `root`'s frame: its rest, and where its bones stand
// now (down from the root, whose own transform places the figure and is not
// part of it).
PH_API PhHumanoidPose phHumanoidPoseOf(const PhNode3d &root,
                                       const PhHumanoidFigure3d &figure);

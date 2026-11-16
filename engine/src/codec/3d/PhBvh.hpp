#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>
#include <vector>

// A BVH motion: a skeleton at rest and a take of it, frame by frame -- what
// motion capture tools (Axis Studio, Rokoko, MotionBuilder, Blender, the CMU
// library) write and read.
//
// Held in the engine's frame and units (left handed, Y up, metres), whatever
// the file's: a BVH is right handed, and says nothing of its unit. At rest
// every joint is unturned and sits at its offset from its parent, so a joint's
// rotation in a frame is how far it has turned from that rest -- in its
// parent's frame, as the parent stands at rest.
struct PhBvhJoint {
  std::string name;
  int parent = -1; // earlier in the list; -1 for a root
  // From the parent at rest.
  PhVector3f offset = PhVector3f::Zero();
  // A BVH "End Site": where the last bone of a chain ends. No motion.
  bool endSite = false;
  // Has position channels (a root does), and not only rotation ones.
  bool positions = false;
};

struct PhBvhTake {
  std::vector<PhBvhJoint> joints;
  double frameTime = 1.0 / 30.0;
  // Per frame, per joint (end sites included, left at rest): its rotation and
  // its position in its parent. A joint without position channels is at its
  // offset in every frame.
  std::vector<std::vector<PhQuaternionf>> rotations;
  std::vector<std::vector<PhVector3f>> positions;

  size_t frameCount() const { return rotations.size(); }
};

// Reads a BVH's text. `unitScale` is metres per file unit; 0 guesses it from
// the skeleton's size, as a figure: metres if it is under 3 units across,
// centimetres under 300, else millimetres. False with `error` when the text is
// not a BVH.
PH_API bool phDecodeBvh(std::string_view text, PhBvhTake &out,
                        double unitScale = 0.0, std::string *error = nullptr);

// Writes a take as a BVH, `unitScale` metres per file unit (centimetres, as
// most tools write them). Rotations are Z X Y Euler angles, unwrapped frame to
// frame so that a turn past 180 degrees does not jump; a joint moves by
// position channels only when it has them.
PH_API std::string phEncodeBvh(const PhBvhTake &take, double unitScale = 0.01);

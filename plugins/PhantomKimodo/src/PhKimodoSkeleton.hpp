#pragma once

#include <codec/3d/PhBvh.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A Kimodo model's skeleton, as its C API describes it, in Kimodo's frame:
// Y up, right handed, facing +Z at the first frame, metres. Every joint is
// unturned at rest (a T-pose), so a generated rotation is how far a joint has
// turned from it, in its parent's frame.
struct PhKimodoSkeleton {
  std::string key; // "soma30", "g1skel34", "smplx22"
  std::vector<std::string> names;
  std::vector<int> parents; // -1 for the root, else an earlier joint
  std::vector<std::array<float, 3>> offsets; // from the parent at rest
};

// The name a joint goes by in a take. SOMA's joints go by VRM 1.0's humanoid
// bone names: phGuessHumanoidBones reads SOMA's own the Mixamo way, and there
// LeftLeg (SOMA's thigh) is the calf. Joints with no humanoid bone (Neck2,
// the hand ends) and other skeletons' joints keep their names.
std::string phKimodoJointName(std::string_view skeleton,
                              std::string_view joint);

// A generated motion as a BVH take in the engine's frame -- the mirror
// through depth every importer uses -- at `fps`. `rotationsXyzw` holds
// frames x joints local rotations, `rootPositions` frames x 3 root positions
// (metres). Empty when the sizes do not match the skeleton.
PhBvhTake phKimodoTake(const PhKimodoSkeleton &skeleton, size_t frames,
                       std::span<const float> rotationsXyzw,
                       std::span<const float> rootPositions, double fps = 30.0);

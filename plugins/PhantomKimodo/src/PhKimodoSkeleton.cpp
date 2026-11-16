#include "PhKimodoSkeleton.hpp"

#include <algorithm>
#include <utility>

namespace {

// SOMA30's joints that are a VRM 1.0 humanoid bone.
constexpr std::pair<std::string_view, std::string_view> kSomaToVrm[] = {
    {"Hips", "hips"},
    {"Spine1", "spine"},
    {"Spine2", "chest"},
    {"Chest", "upperChest"},
    {"Neck1", "neck"},
    {"Head", "head"},
    {"Jaw", "jaw"},
    {"LeftEye", "leftEye"},
    {"RightEye", "rightEye"},
    {"LeftShoulder", "leftShoulder"},
    {"LeftArm", "leftUpperArm"},
    {"LeftForeArm", "leftLowerArm"},
    {"LeftHand", "leftHand"},
    {"RightShoulder", "rightShoulder"},
    {"RightArm", "rightUpperArm"},
    {"RightForeArm", "rightLowerArm"},
    {"RightHand", "rightHand"},
    {"LeftLeg", "leftUpperLeg"},
    {"LeftShin", "leftLowerLeg"},
    {"LeftFoot", "leftFoot"},
    {"LeftToeBase", "leftToes"},
    {"RightLeg", "rightUpperLeg"},
    {"RightShin", "rightLowerLeg"},
    {"RightFoot", "rightFoot"},
    {"RightToeBase", "rightToes"},
};

// Kimodo's right handed frame -> the engine's left handed one: the mirror
// through depth (as PhBvh and every importer do).
PhVector3f toEngine(float x, float y, float z) { return PhVector3f(x, y, -z); }
PhQuaternionf toEngine(float x, float y, float z, float w) {
  return PhQuaternionf(w, -x, -y, z);
}

} // namespace

std::string phKimodoJointName(std::string_view skeleton,
                              std::string_view joint) {
  if (skeleton == "soma30")
    for (const auto &[soma, vrm] : kSomaToVrm)
      if (soma == joint)
        return std::string(vrm);
  return std::string(joint);
}

PhBvhTake phKimodoTake(const PhKimodoSkeleton &skeleton, size_t frames,
                       std::span<const float> rotationsXyzw,
                       std::span<const float> rootPositions, double fps) {
  const size_t joints = skeleton.names.size();
  if (joints == 0 || skeleton.parents.size() != joints ||
      skeleton.offsets.size() != joints || fps <= 0.0 ||
      rotationsXyzw.size() != frames * joints * 4 ||
      rootPositions.size() != frames * 3)
    return {};

  PhBvhTake take;
  take.frameTime = 1.0 / fps;
  take.joints.reserve(joints);
  for (size_t j = 0; j < joints; ++j) {
    PhBvhJoint joint;
    joint.name = phKimodoJointName(skeleton.key, skeleton.names[j]);
    joint.parent = skeleton.parents[j];
    const auto &o = skeleton.offsets[j];
    joint.offset = toEngine(o[0], o[1], o[2]);
    joint.positions = joint.parent < 0;
    take.joints.push_back(std::move(joint));
  }

  take.rotations.resize(frames);
  take.positions.resize(frames);
  for (size_t f = 0; f < frames; ++f) {
    auto &rotations = take.rotations[f];
    auto &positions = take.positions[f];
    rotations.resize(joints);
    positions.resize(joints);
    for (size_t j = 0; j < joints; ++j) {
      const float *q = rotationsXyzw.data() + (f * joints + j) * 4;
      rotations[j] = toEngine(q[0], q[1], q[2], q[3]).normalized();
      if (take.joints[j].positions) {
        const float *p = rootPositions.data() + f * 3;
        positions[j] = toEngine(p[0], p[1], p[2]);
      } else {
        positions[j] = take.joints[j].offset;
      }
    }
  }
  return take;
}

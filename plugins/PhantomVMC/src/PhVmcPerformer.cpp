#include "PhVmcPerformer.hpp"

#include <string>
#include <utility>

#include <Eigen/Geometry>

namespace {

using Vec3 = Eigen::Vector3f;
using Quat = Eigen::Quaternionf;

bool floats(const PhOscMessage &m, size_t from, size_t count, float *out) {
  if (m.arguments.size() < from + count)
    return false;
  for (size_t i = 0; i < count; ++i) {
    if (!m.arguments[from + i].isNumeric())
      return false;
    out[i] = static_cast<float>(m.arguments[from + i].toReal());
  }
  return true;
}

} // namespace

std::optional<PhHumanoidBone>
PhVmcPerformer::boneOf(std::string_view unityName) {
  std::string name(unityName);
  // Unity's thumb is one bone further out than VRM 1.0's.
  for (const char *side : {"Left", "Right"}) {
    const std::string thumb = std::string(side) + "Thumb";
    if (name == thumb + "Proximal")
      name = thumb + "Metacarpal";
    else if (name == thumb + "Intermediate")
      name = thumb + "Proximal";
  }
  return phHumanoidBoneFromName(name);
}

bool PhVmcPerformer::apply(const PhOscMessage &message) {
  float v[7];
  if (message.address == "/VMC/Ext/Bone/Pos") {
    if (message.arguments.empty() || !floats(message, 1, 7, v))
      return false;
    const auto bone = boneOf(message.arguments[0].toString());
    if (!bone)
      return false;
    Local &local = _bones[static_cast<size_t>(*bone)];
    if (!local.present)
      _changed = true;
    local.present = true;
    local.position = PhVector3f(v[0], v[1], v[2]);
    local.rotation = PhQuaternionf(Quat(v[6], v[3], v[4], v[5]).normalized());
    return true;
  }
  if (message.address == "/VMC/Ext/Root/Pos") {
    if (message.arguments.empty() || !floats(message, 1, 7, v))
      return false;
    _root.position = PhVector3f(v[0], v[1], v[2]);
    _root.rotation = PhQuaternionf(Quat(v[6], v[3], v[4], v[5]).normalized());
    return true;
  }
  if (message.address == "/VMC/Ext/Blend/Val") {
    float value = 0.0f;
    if (message.arguments.size() >= 2 && floats(message, 1, 1, &value))
      _blend[message.arguments[0].toString()] = value;
    return false;
  }
  if (message.address == "/VMC/Ext/Blend/Apply") {
    _applied = _blend;
    return false;
  }
  // A device's pose by its serial; the camera's has a field of view after.
  static constexpr std::pair<std::string_view, std::string_view> kDevices[] = {
      {"/VMC/Ext/Hmd/Pos", "HMD"},
      {"/VMC/Ext/Con/Pos", "Controller"},
      {"/VMC/Ext/Tra/Pos", "Tracker"},
      {"/VMC/Ext/Cam", "Camera"}};
  for (const auto &[address, kind] : kDevices) {
    if (message.address != address)
      continue;
    if (message.arguments.empty() || !floats(message, 1, 7, v))
      return false;
    const std::string serial = message.arguments[0].toString();
    const std::string name =
        kind == "Camera" ? std::string(kind) : std::string(kind) + " " + serial;
    Local &device = _trackers[name];
    device.present = true;
    device.position = PhVector3f(v[0], v[1], v[2]);
    device.rotation = PhQuaternionf(Quat(v[6], v[3], v[4], v[5]).normalized());
    _trackersMoved = true;
    return false;
  }
  if (message.address == "/VMC/Ext/OK" && !message.arguments.empty() &&
      message.arguments[0].isNumeric() && message.arguments[0].toInteger() == 0)
    clear(); // the performer has no avatar loaded
  return false;
}

bool PhVmcPerformer::hasBody() const {
  return _bones[static_cast<size_t>(PhHumanoidBone::Hips)].present;
}

std::optional<std::map<std::string, float>> PhVmcPerformer::takeExpressions() {
  return std::exchange(_applied, std::nullopt);
}

std::optional<PhSkeletonFrame> PhVmcPerformer::takeTrackers() {
  if (!_trackersMoved)
    return std::nullopt;
  _trackersMoved = false;
  if (!_trackerJoints || _trackerJoints->size() != _trackers.size()) {
    auto joints = std::make_shared<std::vector<PhSkeletonJoint>>();
    for (const auto &[name, device] : _trackers)
      joints->push_back(
          {name, -1, PhVector3f::Zero(), PhQuaternionf::Identity()});
    _trackerJoints = std::move(joints);
  }
  PhSkeletonFrame frame;
  frame.joints = _trackerJoints;
  for (const auto &[name, device] : _trackers) {
    frame.positions.push_back(device.position);
    frame.rotations.push_back(device.rotation);
  }
  return frame;
}

void PhVmcPerformer::clear() {
  _blend.clear();
  _applied.reset();
  _trackers.clear();
  _trackerJoints.reset();
  _trackersMoved = false;
  _bones = {};
  _root = Local{true};
  _joints.reset();
  _calibrated.reset();
  _changed = true;
}

PhSkeletonFrame PhVmcPerformer::frame() {
  PhSkeletonFrame frame;
  if (_changed || !_joints) {
    // The skeleton: the bones the avatar has, parents first (VRM's order is),
    // each at rest unturned at its offset.
    auto joints = std::make_shared<std::vector<PhSkeletonJoint>>();
    _jointOf.fill(-1);
    for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
      if (!_bones[b].present)
        continue;
      int parent = -1;
      for (PhHumanoidBone p = phHumanoidParent(static_cast<PhHumanoidBone>(b));
           p != PhHumanoidBone::Count; p = phHumanoidParent(p))
        if (_jointOf[static_cast<size_t>(p)] >= 0) {
          parent = _jointOf[static_cast<size_t>(p)];
          break;
        }
      PhSkeletonJoint joint;
      joint.name =
          std::string(phHumanoidBoneName(static_cast<PhHumanoidBone>(b)));
      joint.parent = parent;
      joint.restPosition = PhVector3f(
          Vec3((parent >= 0 ? (*joints)[parent].restPosition.toEigen()
                            : Vec3::Zero()) +
               _bones[b].position.toEigen()));
      _jointOf[b] = static_cast<int>(joints->size());
      joints->push_back(std::move(joint));
    }
    _joints = std::move(joints);
    _calibrated.reset();
    _changed = false;
  }
  if (_calibrated && _calibrated->size() == _joints->size())
    frame.joints = _calibrated;
  else
    frame.joints = _joints;

  // Down from the root: each bone in the performer's world.
  const size_t count = _joints->size();
  frame.positions.resize(count);
  frame.rotations.resize(count);
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
    const int j = _jointOf[b];
    if (j < 0)
      continue;
    const int parent = (*_joints)[j].parent;
    const Vec3 at = parent >= 0 ? frame.positions[parent].toEigen()
                                : _root.position.toEigen();
    const Quat turned = parent >= 0 ? frame.rotations[parent].toEigen()
                                    : _root.rotation.toEigen();
    frame.positions[j] =
        PhVector3f(Vec3(at + turned * _bones[b].position.toEigen()));
    frame.rotations[j] =
        PhQuaternionf(Quat(turned * _bones[b].rotation.toEigen()).normalized());
  }
  return frame;
}

void PhVmcPerformer::calibrate() {
  if (!hasBody())
    return;
  const PhSkeletonFrame now = frame();
  auto rest = std::make_shared<std::vector<PhSkeletonJoint>>(*_joints);
  for (size_t j = 0; j < rest->size(); ++j) {
    (*rest)[j].restPosition = now.positions[j];
    (*rest)[j].restRotation = now.rotations[j];
  }
  _calibrated = std::move(rest);
}

#include "PhRetargetComponent3d.hpp"
#include "PhDeviceResource.hpp"
#include "PhHumanoid3d.hpp"
#include "PhNode3d.hpp"
#include "PhPoseOverride3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include <algorithm>
#include <format>
#include <mutex>

namespace {

using Quat = Eigen::Quaterniond;

// Where a node stands in `root`'s frame now: its transforms down from the
// root, the root's own left out (as phHumanoidPoseOf reads a figure).
Eigen::Matrix4f inFrame(const PhNode3d *node, const PhNode3d &root) {
  Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
  for (const PhNode3d *at = node; at && at != &root; at = at->getParent())
    m = at->transform().toMatrix().toEigen() * m;
  return m;
}

Quat rotationOf(const Eigen::Matrix4f &m) {
  return PhTransformf(PhMatrix4f(m))
      .rotation()
      .toEigen()
      .cast<double>()
      .normalized();
}

PhQuaternionf toFloat(const Quat &q) {
  return PhQuaternionf(Eigen::Quaternionf(q.normalized().cast<float>()));
}

// A device's skeleton as a figure: which joint is which bone (by VRM's names,
// else guessed), remembered while the device keeps the same skeleton.
struct SkeletonBones {
  std::shared_ptr<const std::vector<PhSkeletonJoint>> joints;
  std::array<int, kPhHumanoidBoneCount> bones{};

  void
  resolve(const std::shared_ptr<const std::vector<PhSkeletonJoint>> &held) {
    if (joints == held)
      return;
    joints = held;
    const auto &skeleton = *held;
    bones.fill(-1);
    bool named = false;
    for (size_t j = 0; j < skeleton.size(); ++j)
      if (const auto bone = phHumanoidBoneFromName(skeleton[j].name)) {
        bones[static_cast<size_t>(*bone)] = static_cast<int>(j);
        named = true;
      }
    if (named)
      return;
    std::vector<PhHumanoidJointName> names;
    for (const auto &joint : skeleton)
      names.push_back({joint.name, joint.parent});
    bones = phGuessHumanoidBones(names);
  }
};

PhHumanoidPose poseOf(const PhSkeletonFrame &frame, SkeletonBones &bones) {
  PhHumanoidPose pose;
  if (!frame.joints)
    return pose;
  const auto &joints = *frame.joints;
  bones.resolve(frame.joints);
  const auto toDouble = [](const PhVector3f &v) {
    return PhVector3d(Eigen::Vector3d(v.toEigen().cast<double>()));
  };
  const auto toDoubleQ = [](const PhQuaternionf &q) {
    return PhQuaterniond(Eigen::Quaterniond(q.toEigen().cast<double>()));
  };
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
    const int j = bones.bones[b];
    if (j < 0 || static_cast<size_t>(j) >= joints.size() ||
        static_cast<size_t>(j) >= frame.positions.size())
      continue;
    PhHumanoidBonePose &bone = pose.bones[b];
    bone.present = true;
    bone.rest.position = toDouble(joints[j].restPosition);
    bone.rest.rotation = toDoubleQ(joints[j].restRotation);
    bone.now.position = toDouble(frame.positions[j]);
    bone.hasRotation = static_cast<size_t>(j) < frame.rotations.size();
    bone.now.rotation =
        bone.hasRotation ? toDoubleQ(frame.rotations[j]) : bone.rest.rotation;
    if (static_cast<size_t>(j) < frame.confidence.size())
      bone.confidence = frame.confidence[j];
  }
  return pose;
}

} // namespace

struct PhRetargetComponent3d::Impl {
  PhRef<PhNode3d> source;
  PhResourceRef<PhDeviceResource> device;
  std::string sensor;
  double weight = 1.0;
  bool translateHips = true;
  bool scaleTravel = true;

  PhHumanoidMap3d targetMap;
  PhHumanoidMap3d sourceMap;
  SkeletonBones skeleton;
  PhPoseOverride3d pose;

  mutable std::mutex statusMutex;
  std::string status;
  void report(std::string text) {
    std::lock_guard lock(statusMutex);
    status = std::move(text);
  }
};

PhRetargetComponent3d::PhRetargetComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhRetargetComponent3d::~PhRetargetComponent3d() = default;

PhRef<PhNode3d> PhRetargetComponent3d::getSource() const {
  return _impl->source;
}
void PhRetargetComponent3d::setSource(PhRef<PhNode3d> source) {
  _impl->source = std::move(source);
  _impl->sourceMap.reset();
  _impl->pose.release();
  notifyPropertyChanged("source");
}

PhSharedRef<PhDeviceResource> PhRetargetComponent3d::getDevice() const {
  return _impl->device.shared();
}
void PhRetargetComponent3d::setDevice(PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  _impl->skeleton = {};
  _impl->pose.release();
  notifyPropertyChanged("device");
}

const std::string &PhRetargetComponent3d::getSensor() const {
  return _impl->sensor;
}
void PhRetargetComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  _impl->skeleton = {};
  notifyPropertyChanged("sensor");
}

std::string PhRetargetComponent3d::getSensorListStr() const {
  auto *device = _impl->device.get();
  return device ? device->getSensorListStr(PhSkeletonFrame::kKind)
                : std::string();
}

double PhRetargetComponent3d::getWeight() const { return _impl->weight; }
void PhRetargetComponent3d::setWeight(double weight) {
  _impl->weight = std::clamp(weight, 0.0, 1.0);
  notifyPropertyChanged("weight");
}
bool PhRetargetComponent3d::getTranslateHips() const {
  return _impl->translateHips;
}
void PhRetargetComponent3d::setTranslateHips(bool translate) {
  _impl->translateHips = translate;
  notifyPropertyChanged("translateHips");
}

bool PhRetargetComponent3d::getScaleTravel() const {
  return _impl->scaleTravel;
}
void PhRetargetComponent3d::setScaleTravel(bool scale) {
  _impl->scaleTravel = scale;
  notifyPropertyChanged("scaleTravel");
}

std::string PhRetargetComponent3d::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

void PhRetargetComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &impl = *_impl;
  PhNode3d *root = getNode();
  if (!root)
    return;

  // The source's pose, from the device or the source figure.
  PhHumanoidPose source;
  if (auto *device = impl.device.get()) {
    auto sensor = device->find<PhSkeletonSensor>(impl.sensor);
    auto frame = sensor ? sensor->latest() : nullptr;
    if (!frame) {
      impl.pose.release();
      return impl.report(sensor ? "Waiting for the device's skeleton."
                                : "The device has no Skeleton sensor.");
    }
    source = poseOf(*frame, impl.skeleton);
  } else if (PhNode3d *figure = impl.source.get()) {
    if (figure == root) {
      impl.pose.release();
      return impl.report("A figure cannot follow itself.");
    }
    source =
        phHumanoidPoseOf(*figure, phHumanoidFigureOf(*figure, impl.sourceMap));
  } else {
    impl.pose.release();
    return impl.report("Choose the source figure, or a device.");
  }
  if (!source.has(PhHumanoidBone::Hips)) {
    impl.pose.release();
    return impl.report("The source has no hips to follow.");
  }

  // The pose under this one, then the target as it stands in it.
  const PhHumanoidFigure3d &figure = phHumanoidFigureOf(*root, impl.targetMap);
  const PhHumanoidNodes3d &nodes = figure.nodes;
  if (!nodes[static_cast<size_t>(PhHumanoidBone::Hips)]) {
    impl.pose.release();
    return impl.report("No hips found under this node: name them in a "
                       "Humanoid component.");
  }
  for (PhNode3d *node : nodes)
    if (node)
      impl.pose.under(*node);
  if (impl.weight <= 0.0)
    return impl.report("Weight 0: the pose under it.");
  const PhHumanoidPose target = phHumanoidPoseOf(*root, figure);

  PhHumanoidRetargetOptions options;
  options.translateHips = impl.translateHips;
  options.scaleTravel = impl.scaleTravel;
  const PhHumanoidRetarget result = phRetargetHumanoid(source, target, options);

  // Parents before children: each bone's turn is in the frame its parent has
  // been given.
  size_t followed = 0;
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
    PhNode3d *node = nodes[b];
    const bool hips = b == static_cast<size_t>(PhHumanoidBone::Hips);
    const bool moves = hips && result.hipsPosition;
    if (!node || (!result.rotations[b] && !moves))
      continue;
    const Eigen::Matrix4f parent = inFrame(node->getParent(), *root);
    const PhQuaternionf under = node->transform().rotation();
    PhQuaternionf rotation = under;
    if (result.rotations[b]) {
      const Quat local =
          rotationOf(parent).inverse() * result.rotations[b]->toEigen();
      rotation =
          toFloat(under.toEigen().cast<double>().slerp(impl.weight, local));
      ++followed;
    }
    if (moves) {
      const Eigen::Vector4f at =
          parent.inverse() *
          Eigen::Vector4f(
              Eigen::Vector3f(result.hipsPosition->toEigen().cast<float>())
                  .homogeneous());
      const PhVector3f position = node->transform().position();
      const Eigen::Vector3f blended =
          position.toEigen() +
          static_cast<float>(impl.weight) * (at.head<3>() - position.toEigen());
      impl.pose.write(*node, rotation, PhVector3f(blended));
    } else {
      impl.pose.write(*node, rotation);
    }
  }
  impl.report(std::format(
      "Following {} bones{}.", followed,
      result.hipsPosition ? std::format(", hips moved at {:.2f}x", result.scale)
                          : std::string()));
}

void PhRetargetComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->device.setActive(true);
  // Taken up where they stand as the scene loads: at rest.
  _impl->targetMap.reset();
  _impl->sourceMap.reset();
}

void PhRetargetComponent3d::peelPose() { _impl->pose.peel(); }

void PhRetargetComponent3d::onUnload() {
  _impl->pose.release();
  _impl->device.setActive(false);
  PhComponent3d::onUnload();
}

void PhRetargetComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->pose.release();
}

PH_REGISTRATION {
  PhType<PhRetargetComponent3d>("RetargetComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .property("source", &PhRetargetComponent3d::getSource,
                &PhRetargetComponent3d::setSource)
      .meta(PhMeta::Description,
            "The figure to follow: the node above its skeleton -- a BVH "
            "dropped in the scene, an animated character.")
      .property("device", &PhRetargetComponent3d::getDevice,
                &PhRetargetComponent3d::setDevice)
      .meta(PhMeta::Description,
            "A motion capture device to follow instead of a figure.")
      .method("getSensorListStr", &PhRetargetComponent3d::getSensorListStr)
      .property(
          "sensor",
          [](const PhRetargetComponent3d &c) { return c.getSensor(); },
          [](PhRetargetComponent3d &c, const std::string &v) {
            c.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "The device's Skeleton sensor. Empty: its first.")
      .property("weight", &PhRetargetComponent3d::getWeight,
                &PhRetargetComponent3d::setWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much of the source's pose shows over the pose under it.")
      .property("translateHips", &PhRetargetComponent3d::getTranslateHips,
                &PhRetargetComponent3d::setTranslateHips)
      .meta(PhMeta::Description,
            "Move the hips as the source's move, scaled by leg length; off "
            "keeps the figure where it stands (turning only).")
      .property("scaleTravel", &PhRetargetComponent3d::getScaleTravel,
                &PhRetargetComponent3d::setScaleTravel)
      .meta(PhMeta::Description,
            "Scale how far the hips travel across the floor by leg length, as "
            "a stride is. Off: the figure goes where the source goes -- an "
            "avatar standing where its performer stands.")
      .readonly_property("status", &PhRetargetComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}

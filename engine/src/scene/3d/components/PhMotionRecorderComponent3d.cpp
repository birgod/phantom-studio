#include "scene/3d/components/PhMotionRecorderComponent3d.hpp"

#include "codec/3d/PhBvh.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhKinematics3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>

namespace {

using Vec3 = Eigen::Vector3f;
using Quat = Eigen::Quaternionf;

struct Joint {
  PhNode3d *node = nullptr; // valid while the tree is unchanged
  std::string name;
  int parent = -1;
  bool end = false;
  Vec3 restPosition;
  Quat restRotation;
};

struct Sample {
  int64_t timeNs = 0;
  std::vector<Vec3> positions;
  std::vector<Quat> rotations;
};

// Where a node is in the figure's frame: down from the recorder's node.
Eigen::Matrix4f inFrame(const PhNode3d *node, const PhNode3d &root, bool rest) {
  Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
  for (const PhNode3d *at = node; at && at != &root; at = at->getParent())
    m = (rest ? phZeroTransformOf(*at) : at->transform()).toMatrix().toEigen() *
        m;
  return m;
}

void split(const Eigen::Matrix4f &m, Vec3 &position, Quat &rotation) {
  const PhTransformf t{PhMatrix4f(m)};
  position = t.position().toEigen();
  rotation = t.rotation().toEigen().normalized();
}

// Which nodes are under `root`, and named what: changes when the tree does.
uint64_t signatureOf(const PhNode3d &root) {
  uint64_t signature = 1469598103934665603ULL;
  const std::function<void(const PhNode3d &)> walk = [&](const PhNode3d &node) {
    signature =
        (signature ^ reinterpret_cast<uintptr_t>(&node)) * 1099511628211ULL;
    signature = (signature ^ std::hash<std::string>{}(node.getName())) *
                1099511628211ULL;
    signature = (signature ^ node.getChildCount()) * 1099511628211ULL;
    for (auto *child : node.getChildren())
      walk(*child);
  };
  walk(root);
  return signature;
}

// The nodes under `root` that make the skeleton, parents first, with where
// each stands now (as saved): its rest.
std::vector<Joint> skeletonOf(PhNode3d &root) {
  std::vector<Joint> joints;
  const std::function<bool(PhNode3d &, int)> walk = [&](PhNode3d &node,
                                                        int parent) {
    const int self = static_cast<int>(joints.size());
    joints.push_back({&node, node.getName(), parent});
    bool kept = false;
    for (auto *child : node.getChildren())
      kept = walk(*child, self) || kept;
    if (!kept && node.getComponent<PhMeshComponent3d>()) {
      // A leaf that holds a mesh is not part of the skeleton. Nothing was
      // added after it (its children were all dropped too).
      joints.resize(self);
      return false;
    }
    joints[self].end = !kept;
    return true;
  };
  for (auto *child : root.getChildren())
    walk(*child, -1);
  for (Joint &joint : joints) {
    Vec3 p;
    Quat r;
    split(inFrame(joint.node, root, true), p, r);
    joint.restPosition = p;
    joint.restRotation = r;
  }
  return joints;
}

} // namespace

struct PhMotionRecorderComponent3d::Impl {
  std::string path;
  bool recording = false;
  double frameRate = 30.0;

  // The skeleton and its rest, taken up when the tree under the node is
  // first seen or changes -- before anything plays, so an animated figure's
  // rest is where it stood, not a frame of its animation.
  std::vector<Joint> skeleton;
  uint64_t signature = 0;
  void takeUp(PhNode3d &root) {
    const uint64_t now = signatureOf(root);
    if (now == signature)
      return;
    signature = now;
    skeleton = skeletonOf(root);
  }

  std::vector<Joint> joints;
  std::vector<Sample> samples;

  mutable std::mutex statusMutex;
  PhStatus status;
  int frames = 0;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
};

PhMotionRecorderComponent3d::PhMotionRecorderComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("Not recording.");
}

PhMotionRecorderComponent3d::~PhMotionRecorderComponent3d() = default;

const std::string &PhMotionRecorderComponent3d::getPath() const {
  return _impl->path;
}
void PhMotionRecorderComponent3d::setPath(const std::string &path) {
  _impl->path = path;
  notifyPropertyChanged("path");
}

bool PhMotionRecorderComponent3d::getRecording() const {
  return _impl->recording;
}
void PhMotionRecorderComponent3d::setRecording(bool recording) {
  if (_impl->recording == recording)
    return;
  _impl->recording = recording;
  recording ? start() : finish();
  notifyPropertyChanged("recording");
}

double PhMotionRecorderComponent3d::getFrameRate() const {
  return _impl->frameRate;
}
void PhMotionRecorderComponent3d::setFrameRate(double rate) {
  _impl->frameRate = std::clamp(rate, 1.0, 1000.0);
  notifyPropertyChanged("frameRate");
}

int PhMotionRecorderComponent3d::getFrameCount() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->frames;
}

PhDiagnostic PhMotionRecorderComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhMotionRecorderComponent3d::start() {
  Impl &impl = *_impl;
  impl.samples.clear();
  impl.joints.clear();
  if (PhNode3d *root = getNode()) {
    impl.takeUp(*root);
    impl.joints = impl.skeleton;
  }
  {
    std::lock_guard lock(impl.statusMutex);
    impl.frames = 0;
  }
  impl.report(impl.joints.empty()
                  ? PhDiagnostic::warning("Nothing under this node to record.")
                  : PhDiagnostic::ok(std::format("Recording {} joints.",
                                                 impl.joints.size())));
}

void PhMotionRecorderComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  if (PhNode3d *root = getNode(); root && !_impl->recording)
    _impl->takeUp(*root);
}

void PhMotionRecorderComponent3d::lateUpdateContent() {
  Impl &impl = *_impl;
  PhNode3d *root = getNode();
  if (!impl.recording || !root || impl.joints.empty())
    return;
  Sample sample;
  sample.timeNs = PhFrameStamp::now();
  sample.positions.resize(impl.joints.size());
  sample.rotations.resize(impl.joints.size());
  for (size_t j = 0; j < impl.joints.size(); ++j)
    split(inFrame(impl.joints[j].node, *root, false), sample.positions[j],
          sample.rotations[j]);
  impl.samples.push_back(std::move(sample));
  std::lock_guard lock(impl.statusMutex);
  impl.frames = static_cast<int>(impl.samples.size());
}

void PhMotionRecorderComponent3d::finish() {
  Impl &impl = *_impl;
  const std::vector<Joint> joints = std::move(impl.joints);
  const std::vector<Sample> samples = std::move(impl.samples);
  impl.joints.clear();
  impl.samples.clear();
  if (joints.empty() || samples.empty())
    return impl.report(PhDiagnostic::warning("Nothing was recorded."));
  if (impl.path.empty())
    return impl.report(
        PhDiagnostic::info("Choose the path to write to, then record again."));

  // BVH joints at rest are unturned: each one's turn in a frame is how far it
  // has turned from its rest, in its parent's frame as the parent turned from
  // its own (B = W * W_rest^-1, then B_parent^-1 * B).
  PhBvhTake take;
  take.frameTime = 1.0 / impl.frameRate;
  for (const Joint &joint : joints) {
    PhBvhJoint j;
    j.name = joint.name;
    j.parent = joint.parent;
    j.endSite = joint.end;
    const Vec3 parentRest =
        joint.parent >= 0 ? joints[joint.parent].restPosition : Vec3::Zero();
    j.offset = PhVector3f(Vec3(joint.restPosition - parentRest));
    take.joints.push_back(std::move(j));
  }

  const int64_t first = samples.front().timeNs;
  const double length =
      static_cast<double>(samples.back().timeNs - first) * 1e-9;
  const size_t frameCount =
      static_cast<size_t>(std::floor(length * impl.frameRate + 1e-6)) + 1;
  size_t at = 0;
  for (size_t f = 0; f < frameCount; ++f) {
    const int64_t time = first + static_cast<int64_t>(static_cast<double>(f) /
                                                      impl.frameRate * 1e9);
    while (at + 1 < samples.size() && samples[at + 1].timeNs <= time)
      ++at;
    const Sample &a = samples[at];
    const Sample &b = samples[std::min(at + 1, samples.size() - 1)];
    const float t =
        b.timeNs > a.timeNs
            ? std::clamp(static_cast<float>(time - a.timeNs) /
                             static_cast<float>(b.timeNs - a.timeNs),
                         0.0f, 1.0f)
            : 0.0f;
    std::vector<Vec3> p(joints.size());
    std::vector<Quat> turned(joints.size());
    for (size_t j = 0; j < joints.size(); ++j) {
      p[j] = a.positions[j] + t * (b.positions[j] - a.positions[j]);
      turned[j] = (a.rotations[j].slerp(t, b.rotations[j]) *
                   joints[j].restRotation.inverse())
                      .normalized();
    }
    std::vector<PhQuaternionf> rotations(joints.size());
    std::vector<PhVector3f> positions(joints.size());
    for (size_t j = 0; j < joints.size(); ++j) {
      const int parent = joints[j].parent;
      const Quat parentTurn = parent >= 0 ? turned[parent] : Quat::Identity();
      rotations[j] = PhQuaternionf(Quat(parentTurn.inverse() * turned[j]));
      positions[j] = PhVector3f(
          parent >= 0 ? Vec3(parentTurn.inverse() * (p[j] - p[parent])) : p[j]);
    }
    take.rotations.push_back(std::move(rotations));
    take.positions.push_back(std::move(positions));
  }
  // A joint below the root moves by position channels only when it moved.
  for (size_t j = 0; j < take.joints.size(); ++j) {
    PhBvhJoint &joint = take.joints[j];
    if (joint.parent < 0 || joint.endSite)
      continue;
    for (const auto &frame : take.positions)
      if ((frame[j].toEigen() - joint.offset.toEigen()).norm() > 1e-4f) {
        joint.positions = true;
        break;
      }
  }

  const std::filesystem::path file = PhFilePath::resolve(impl.path);
  std::error_code ignored;
  if (file.has_parent_path())
    std::filesystem::create_directories(file.parent_path(), ignored);
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out << phEncodeBvh(take);
  if (!out) {
    PH_LOG_ERROR("PhMotionRecorderComponent3d: cannot write '{}'",
                 PhFilePath::toUtf8(file));
    return impl.report(PhDiagnostic::error(
        std::format("Could not write {}.", PhFilePath::toUtf8(file))));
  }
  impl.report(PhDiagnostic::ok(std::format("Wrote {} frames ({:.1f} s) to {}.",
                                           frameCount, length,
                                           PhFilePath::toUtf8(file))));
}

void PhMotionRecorderComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->signature = 0;
  if (PhNode3d *root = getNode())
    _impl->takeUp(*root);
}

void PhMotionRecorderComponent3d::onUnload() {
  // A take is not lost with the scene.
  if (_impl->recording) {
    _impl->recording = false;
    finish();
  }
  PhComponent3d::onUnload();
}

PH_REGISTRATION {
  PhType<PhMotionRecorderComponent3d>("MotionRecorderComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .property("path", &PhMotionRecorderComponent3d::getPath,
                &PhMotionRecorderComponent3d::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "BVH (*.bvh)")
      .meta(PhMeta::Description,
            "The BVH to write when recording stops (project:// works).")
      .property("recording", &PhMotionRecorderComponent3d::getRecording,
                &PhMotionRecorderComponent3d::setRecording)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "On starts a take; off writes it. Records every step, playing or "
            "not.")
      .property("frameRate", &PhMotionRecorderComponent3d::getFrameRate,
                &PhMotionRecorderComponent3d::setFrameRate)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description, "Frames per second in the file.")
      .readonly_property("frameCount",
                         &PhMotionRecorderComponent3d::getFrameCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("status", &PhMotionRecorderComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}

#include "scene/3d/components/PhRetargetComponent3d.hpp"

#include "kinematics/PhTwoBoneIk.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhFullBodySolve3d.hpp"
#include "scene/3d/PhHumanoid3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <optional>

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

using Clock = std::chrono::steady_clock;

// A bone lost must be seen this long before it follows again; it then eases
// in over kEaseIn.
constexpr auto kReacquire = std::chrono::milliseconds(100);
constexpr double kEaseIn = 0.15;

size_t index(PhHumanoidBone b) { return static_cast<size_t>(b); }

bool isLowerBody(size_t b) {
  using B = PhHumanoidBone;
  for (B leg :
       {B::Hips, B::LeftUpperLeg, B::LeftLowerLeg, B::LeftFoot, B::LeftToes,
        B::RightUpperLeg, B::RightLowerLeg, B::RightFoot, B::RightToes})
    if (b == index(leg))
      return true;
  return false;
}

// The points a fit puts joints on: those a joint of a figure stands at too.
// Not the head (a tracker's is between the ears, a figure's at the neck's
// top), nor the hips (between the hip joints, or above them): the hip
// joints say where the hips are.
constexpr PhHumanoidBone kPointBones[] = {
    PhHumanoidBone::Neck,          PhHumanoidBone::LeftUpperArm,
    PhHumanoidBone::RightUpperArm, PhHumanoidBone::LeftLowerArm,
    PhHumanoidBone::RightLowerArm, PhHumanoidBone::LeftHand,
    PhHumanoidBone::RightHand,     PhHumanoidBone::LeftUpperLeg,
    PhHumanoidBone::RightUpperLeg, PhHumanoidBone::LeftLowerLeg,
    PhHumanoidBone::RightLowerLeg, PhHumanoidBone::LeftFoot,
    PhHumanoidBone::RightFoot};

// The points a point is checked against, nearest first: the first of them
// taken already. The neck is the one they all come back to.
std::vector<PhHumanoidBone> pointAnchors(PhHumanoidBone b) {
  using B = PhHumanoidBone;
  switch (b) {
  case B::LeftUpperArm:
  case B::RightUpperArm:
  case B::LeftUpperLeg:
  case B::RightUpperLeg:
    return {B::Neck};
  case B::LeftLowerArm:
    return {B::LeftUpperArm, B::Neck};
  case B::RightLowerArm:
    return {B::RightUpperArm, B::Neck};
  case B::LeftHand:
    return {B::LeftLowerArm, B::LeftUpperArm, B::Neck};
  case B::RightHand:
    return {B::RightLowerArm, B::RightUpperArm, B::Neck};
  case B::LeftLowerLeg:
    return {B::LeftUpperLeg, B::Neck};
  case B::RightLowerLeg:
    return {B::RightUpperLeg, B::Neck};
  case B::LeftFoot:
    return {B::LeftLowerLeg, B::LeftUpperLeg, B::Neck};
  case B::RightFoot:
    return {B::RightLowerLeg, B::RightUpperLeg, B::Neck};
  default:
    return {};
  }
}

// How far the neck and the head turn from the pose under: swing, and twist
// about their length (radians) -- about Unity's humanoid defaults, 40 degrees
// each way, the head twisting a little more.
constexpr std::pair<PhHumanoidBone, std::pair<double, double>> kNeckAndHead[] =
    {
        {PhHumanoidBone::Neck, {0.7, 0.7}},
        {PhHumanoidBone::Head, {0.7, 0.85}},
};

// A point farther from one taken than this times the bones between them, and
// a little, is a wrong depth: a person a bit bigger than the figure still
// fits within it.
constexpr double kOutlierStretch = 1.25;
constexpr double kOutlierSlack = 0.08; // metres

// matchSize: tried this often, these steps either way, with this many points
// at least, within these sizes.
constexpr auto kSizeEvery = std::chrono::milliseconds(250);
constexpr double kSizeSteps[] = {1.04, 1.15};
constexpr size_t kSizePoints = 4;
constexpr double kSmallest = 0.5;
constexpr double kBiggest = 2.0;

constexpr std::array<std::array<PhHumanoidBone, 3>, 2> kArmBones = {
    std::array{PhHumanoidBone::LeftUpperArm, PhHumanoidBone::LeftLowerArm,
               PhHumanoidBone::LeftHand},
    std::array{PhHumanoidBone::RightUpperArm, PhHumanoidBone::RightLowerArm,
               PhHumanoidBone::RightHand}};

// What one bone of the target shows: following the source or not, what was
// written last, and where an ease starts from.
struct BoneHold {
  bool shown = false; // following the source
  bool lost = false;  // has stopped following before
  std::optional<Clock::time_point> seenSince;
  Clock::time_point changedAt;
  bool displayed = false; // written last step
  PhQuaternionf display = PhQuaternionf::Identity();
  bool displayMoved = false;
  PhVector3f displayPosition = PhVector3f::Zero();
  PhQuaternionf from = PhQuaternionf::Identity();
  PhVector3f fromPosition = PhVector3f::Zero();
};

using Vec3d = Eigen::Vector3d;

Vec3d worldPosition(const PhNode3d &node) {
  return node.getWorldMatrix().toEigen().topRightCorner<3, 1>().cast<double>();
}

Quat worldRotation(const PhNode3d *node) {
  return node ? rotationOf(node->getWorldMatrix().toEigen()) : Quat::Identity();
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
  PhRef<PhSensorSourceResource> device;
  std::string sensor;
  double weight = 1.0;
  bool translateHips = true;
  bool scaleTravel = true;
  double reachHands = 0.0;
  double forearmTwist = 0.5;
  PhRetargetLowerBody lowerBody = PhRetargetLowerBody::Auto;
  PhRetargetFit fit = PhRetargetFit::Turns;
  bool matchSize = false;
  double maxStretch = 1.0;
  PhRetargetHipsHeight unseenHipsHeight = PhRetargetHipsHeight::Held;
  PhRetargetWhenLost whenLost = PhRetargetWhenLost::Return;
  double lostHold = 0.0;
  double lostFade = 0.5;
  std::array<BoneHold, kPhHumanoidBoneCount> holds;
  std::optional<Clock::time_point> lastFollowed;
  bool frozen = false;
  bool present = false;
  // The hips from the neck, across the floor, as they were last seen; and
  // their height above it then (the target's frame).
  std::optional<Vec3d> neckOffset;
  std::optional<double> hipsHeight;
  // The figure's size (matchSize), by what fits, and when it was last tried.
  std::optional<double> size;
  std::optional<Clock::time_point> sizedAt;
  std::atomic<bool> tracking = false;

  PhHumanoidMap3d targetMap;
  PhHumanoidMap3d sourceMap;
  SkeletonBones skeleton;
  PhPoseOverride3d pose;
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
  // Every bone back to the pose under, at once, and nothing held.
  void letGo() {
    pose.release();
    holds = {};
    lastFollowed.reset();
    frozen = false;
    present = false;
    neckOffset.reset();
    hipsHeight.reset();
    size.reset();
    sizedAt.reset();
    tracking = false;
  }

  // Bends one arm, over the pose just written, to put its hand towards where
  // `result` says it reaches; the hand keeps its turn in the world.
  bool reachHand(const PhNode3d &root, const PhHumanoidFigure3d &figure,
                 const PhHumanoidRetarget &result, size_t side, double amount);
};

bool PhRetargetComponent3d::Impl::reachHand(const PhNode3d &root,
                                            const PhHumanoidFigure3d &figure,
                                            const PhHumanoidRetarget &result,
                                            size_t side, double amount) {
  const auto node = [&](PhHumanoidBone b) {
    return figure.nodes[static_cast<size_t>(b)];
  };
  const bool left = side == 0;
  PhNode3d *upper =
      node(left ? PhHumanoidBone::LeftUpperArm : PhHumanoidBone::RightUpperArm);
  PhNode3d *lower =
      node(left ? PhHumanoidBone::LeftLowerArm : PhHumanoidBone::RightLowerArm);
  PhNode3d *hand =
      node(left ? PhHumanoidBone::LeftHand : PhHumanoidBone::RightHand);
  const PhNode3d *leftArm = node(PhHumanoidBone::LeftUpperArm);
  const PhNode3d *rightArm = node(PhHumanoidBone::RightUpperArm);
  if (!result.handReach[side] || !upper || !lower || !hand || !leftArm ||
      !rightArm)
    return false;

  const Eigen::Matrix4d rootWorld =
      root.getWorldMatrix().toEigen().cast<double>();
  const Vec3d middle =
      0.5 * (worldPosition(*leftArm) + worldPosition(*rightArm));
  const Vec3d goal = middle + rootWorld.topLeftCorner<3, 3>() *
                                  result.handReach[side]->toEigen();
  const Vec3d a = worldPosition(*upper);
  const Vec3d b = worldPosition(*lower);
  const Vec3d c = worldPosition(*hand);
  if ((b - a).norm() < 1e-6 || (c - b).norm() < 1e-6)
    return false;
  const Vec3d target = c + amount * (goal - c);

  // Bend the way the arm bends. An arm held straight bends as elbows do:
  // backwards, down and a little out (an arm held forward bends down, one held
  // out bends back, one hanging bends back and out). That share is small, so
  // the way an arm bends at all wins and it fades in as the arm straightens.
  const PhKinematicPose &restLeft =
      figure.rest[static_cast<size_t>(PhHumanoidBone::LeftUpperArm)];
  const PhKinematicPose &restRight =
      figure.rest[static_cast<size_t>(PhHumanoidBone::RightUpperArm)];
  const Vec3d rightward =
      restRight.position.toEigen() - restLeft.position.toEigen();
  Vec3d elbowWay = Vec3d::Zero();
  if (rightward.squaredNorm() > 1e-12) {
    const Vec3d across = rightward.normalized();
    const Vec3d outward = left ? Vec3d(-across) : across;
    const Vec3d backward = Vec3d::UnitY().cross(across);
    elbowWay = (rootWorld.topLeftCorner<3, 3>() *
                (backward - Vec3d::UnitY() + 0.5 * outward))
                   .normalized();
  }
  const Vec3d line = (c - a).normalized();
  const Vec3d out = (b - a) - line * (b - a).dot(line);
  // From the shoulder: the solver reads the pole across the line to the
  // target, along which the elbow itself is not.
  const PhVector3d pole(Vec3d(a + out + elbowWay * 0.05 * (b - a).norm()));

  const Quat upperR = worldRotation(upper);
  const Quat lowerR = worldRotation(lower);
  const Quat handR = worldRotation(hand);
  const Quat upperParentR = worldRotation(upper->getParent());
  const Quat lowerParentR = worldRotation(lower->getParent());
  const Quat handParentR = worldRotation(hand->getParent());
  const PhTwoBoneIkSolution solved = phSolveTwoBoneIk(
      PhVector3d(a), PhVector3d(b), PhVector3d(c), PhQuaterniond(upperR),
      PhQuaterniond(lowerR), PhVector3d(target), pole);
  const Quat upperNew = solved.upper.toEigen();
  const Quat lowerNew = solved.lower.toEigen();
  // What hangs from a bone turns with it: the parents of the next bones down
  // (twist bones between them, if any, keep their own turns).
  const Quat lowerParentNew = upperNew * upperR.inverse() * lowerParentR;
  const Quat handParentNew = lowerNew * lowerR.inverse() * handParentR;
  pose.write(*upper, toFloat(upperParentR.inverse() * upperNew));
  pose.write(*lower, toFloat(lowerParentNew.inverse() * lowerNew));
  pose.write(*hand, toFloat(handParentNew.inverse() * handR));
  return true;
}

PhRetargetComponent3d::PhRetargetComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhRetargetComponent3d::~PhRetargetComponent3d() = default;

PhRef<PhNode3d> PhRetargetComponent3d::getSource() const {
  return _impl->source;
}
void PhRetargetComponent3d::setSource(PhRef<PhNode3d> source) {
  _impl->source = std::move(source);
  _impl->sourceMap.reset();
  _impl->letGo();
  notifyPropertyChanged("source");
}

PhRef<PhSensorSourceResource> PhRetargetComponent3d::getDevice() const {
  return _impl->device.shared();
}
void PhRetargetComponent3d::setDevice(PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  _impl->skeleton = {};
  _impl->letGo();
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

double PhRetargetComponent3d::getReachHands() const {
  return _impl->reachHands;
}
void PhRetargetComponent3d::setReachHands(double weight) {
  _impl->reachHands = std::clamp(weight, 0.0, 1.0);
  notifyPropertyChanged("reachHands");
}

double PhRetargetComponent3d::getForearmTwist() const {
  return _impl->forearmTwist;
}
void PhRetargetComponent3d::setForearmTwist(double share) {
  _impl->forearmTwist = std::clamp(share, 0.0, 1.0);
  notifyPropertyChanged("forearmTwist");
}

PhRetargetLowerBody PhRetargetComponent3d::getLowerBody() const {
  return _impl->lowerBody;
}
void PhRetargetComponent3d::setLowerBody(PhRetargetLowerBody lowerBody) {
  _impl->lowerBody = lowerBody;
  notifyPropertyChanged("lowerBody");
}
PhRetargetFit PhRetargetComponent3d::getFit() const { return _impl->fit; }
void PhRetargetComponent3d::setFit(PhRetargetFit fit) {
  _impl->fit = fit;
  notifyPropertyChanged("fit");
}
bool PhRetargetComponent3d::getMatchSize() const { return _impl->matchSize; }
void PhRetargetComponent3d::setMatchSize(bool match) {
  _impl->matchSize = match;
  notifyPropertyChanged("matchSize");
}
double PhRetargetComponent3d::getMaxStretch() const {
  return _impl->maxStretch;
}
void PhRetargetComponent3d::setMaxStretch(double factor) {
  _impl->maxStretch = std::clamp(factor, 1.0, 3.0);
  notifyPropertyChanged("maxStretch");
}
PhRetargetHipsHeight PhRetargetComponent3d::getUnseenHipsHeight() const {
  return _impl->unseenHipsHeight;
}
void PhRetargetComponent3d::setUnseenHipsHeight(PhRetargetHipsHeight height) {
  _impl->unseenHipsHeight = height;
  notifyPropertyChanged("unseenHipsHeight");
}
PhRetargetWhenLost PhRetargetComponent3d::getWhenLost() const {
  return _impl->whenLost;
}
void PhRetargetComponent3d::setWhenLost(PhRetargetWhenLost whenLost) {
  _impl->whenLost = whenLost;
  notifyPropertyChanged("whenLost");
}
double PhRetargetComponent3d::getLostHold() const { return _impl->lostHold; }
void PhRetargetComponent3d::setLostHold(double seconds) {
  _impl->lostHold = std::max(seconds, 0.0);
  notifyPropertyChanged("lostHold");
}
double PhRetargetComponent3d::getLostFade() const { return _impl->lostFade; }
void PhRetargetComponent3d::setLostFade(double seconds) {
  _impl->lostFade = std::max(seconds, 0.0);
  notifyPropertyChanged("lostFade");
}

bool PhRetargetComponent3d::isTracking() const { return _impl->tracking; }

PhDiagnostic PhRetargetComponent3d::getStatus() const {
  return _impl->status.get();
}

bool PhRetargetComponent3d::hasLiveContent() const {
  return _impl->device.get() != nullptr;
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
      impl.letGo();
      return impl.report(
          sensor ? PhDiagnostic::warning("Waiting for the device's skeleton.")
                 : PhDiagnostic::error("The device has no Skeleton sensor."));
    }
    source = poseOf(*frame, impl.skeleton);
  } else if (PhNode3d *figure = impl.source.get()) {
    if (figure == root) {
      impl.letGo();
      return impl.report(PhDiagnostic::error("A figure cannot follow itself."));
    }
    source =
        phHumanoidPoseOf(*figure, phHumanoidFigureOf(*figure, impl.sourceMap));
  } else {
    impl.letGo();
    return impl.report(
        PhDiagnostic::info("Choose the source figure, or a device."));
  }
  if (!source.has(PhHumanoidBone::Hips)) {
    impl.letGo();
    return impl.report(
        PhDiagnostic::error("The source has no hips to follow."));
  }

  // The pose under this one, then the target as it stands in it.
  const PhHumanoidFigure3d &figure = phHumanoidFigureOf(*root, impl.targetMap);
  const PhHumanoidNodes3d &nodes = figure.nodes;
  if (!nodes[static_cast<size_t>(PhHumanoidBone::Hips)]) {
    impl.letGo();
    return impl.report(
        PhDiagnostic::error("No hips found under this node: name them in a "
                            "Humanoid component."));
  }
  std::array<PhQuaternionf, kPhHumanoidBoneCount> underTurn;
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
    if (nodes[b])
      underTurn[b] = impl.pose.under(*nodes[b]);
  if (impl.weight <= 0.0)
    return impl.report(PhDiagnostic::info("Weight 0: the pose under it."));
  const PhHumanoidPose target = phHumanoidPoseOf(*root, figure);

  PhHumanoidRetargetOptions options;
  options.translateHips = impl.translateHips;
  options.scaleTravel = impl.scaleTravel;
  options.forearmTwist = impl.forearmTwist;
  const PhHumanoidRetarget result = phRetargetHumanoid(source, target, options);

  // Which bones follow the source this step. One it lost comes back only once
  // it has been seen for a moment (a point flickering at the edge of view
  // does not jerk the bone back and forth); the legs, only while a knee is
  // seen, unless asked otherwise.
  const Clock::time_point now = Clock::now();
  std::array<bool, kPhHumanoidBoneCount> steady{};
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
    BoneHold &hold = impl.holds[b];
    if (!nodes[b] || !result.rotations[b]) {
      hold.seenSince.reset();
      continue;
    }
    if (!hold.seenSince)
      hold.seenSince = now;
    steady[b] = hold.shown || !hold.lost || now - *hold.seenSince >= kReacquire;
  }
  const bool legsSeen = steady[index(PhHumanoidBone::LeftLowerLeg)] ||
                        steady[index(PhHumanoidBone::RightLowerLeg)];
  const bool lowerBody =
      impl.lowerBody == PhRetargetLowerBody::Follow ||
      (impl.lowerBody == PhRetargetLowerBody::Auto && legsSeen);
  // Someone is seen while their trunk is: the hips, or the spine turned by
  // both shoulders. A hand or a head alone is as likely a stray point (the
  // tracker guessing in the last box after the person left) as a person.
  bool present = false;
  for (PhHumanoidBone b : {PhHumanoidBone::Hips, PhHumanoidBone::Spine,
                           PhHumanoidBone::Chest, PhHumanoidBone::UpperChest})
    present = present || steady[index(b)];
  if (present)
    impl.lastFollowed = now;
  impl.tracking =
      impl.lastFollowed &&
      std::chrono::duration<double>(now - *impl.lastFollowed).count() <=
          impl.lostHold;
  // No one seen, asked to hold: every bone keeps what it shows, a stray one
  // too, and goes back from there (over lostHold and lostFade) only once
  // someone is seen.
  const bool freeze = !present && impl.whenLost == PhRetargetWhenLost::Hold;
  const bool thaw = impl.frozen && !freeze;
  impl.frozen = freeze;
  // The person gone: hips kept in place (below) go back from there now.
  const bool gone = impl.present && !present;
  impl.present = present;

  // Where the hips go across the floor when they are not followed but someone
  // is: by the neck (seen far more often), as far from it as they were last
  // seen -- leaning when lost does not slide the figure, nor does losing them
  // move it -- at the height they were last seen at (a neck lower is someone
  // sitting down, not hips sinking).
  const Vec3d up = result.up.toEigen().normalized();
  const auto acrossOf = [&](const Vec3d &v) {
    return Vec3d(v - up * up.dot(v));
  };
  if (result.hipsPosition) {
    const Vec3d at = result.hipsPosition->toEigen();
    // Only while followed: hips seen with the knees not are someone sitting.
    if (!freeze && lowerBody && steady[index(PhHumanoidBone::Hips)])
      impl.hipsHeight = up.dot(at);
    if (result.hipsFromNeck)
      impl.neckOffset = acrossOf(at) - result.hipsFromNeck->toEigen();
  }
  std::optional<Vec3d> placeAcross;
  if (present && impl.lowerBody != PhRetargetLowerBody::Ignore) {
    if (result.hipsPosition)
      placeAcross = acrossOf(result.hipsPosition->toEigen());
    else if (result.hipsFromNeck)
      placeAcross = result.hipsFromNeck->toEigen() +
                    impl.neckOffset.value_or(Vec3d::Zero());
  }

  // Parents before children: each bone's turn is in the frame its parent has
  // been given. A bone following eases in from wherever it was shown if it
  // was lost before; one no longer following stays where it was shown and
  // eases back to the pose under.
  size_t followed = 0;
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
    PhNode3d *node = nodes[b];
    if (!node)
      continue;
    BoneHold &hold = impl.holds[b];
    const bool hips = b == index(PhHumanoidBone::Hips);
    const bool follows = !freeze && steady[b] && (lowerBody || !isLowerBody(b));
    const PhQuaternionf under = node->transform().rotation();
    const PhVector3f underPosition = node->transform().position();
    if (follows != hold.shown) {
      hold.from = hold.displayed ? hold.display : under;
      hold.fromPosition = hold.displayed && hold.displayMoved
                              ? hold.displayPosition
                              : underPosition;
      hold.changedAt = now;
      if (hold.shown)
        hold.lost = true;
      hold.shown = follows;
    }
    // Held: going back starts from what it shows when someone is seen.
    if (!follows && (freeze || thaw || (hips && gone)) && hold.displayed) {
      hold.from = hold.display;
      hold.fromPosition =
          hold.displayMoved ? hold.displayPosition : underPosition;
      hold.changedAt = now;
    }
    const double since =
        std::chrono::duration<double>(now - hold.changedAt).count();

    PhQuaternionf rotation = under;
    std::optional<PhVector3f> position;
    if (follows) {
      const Eigen::Matrix4f parent = inFrame(node->getParent(), *root);
      const Quat local =
          rotationOf(parent).inverse() * result.rotations[b]->toEigen();
      rotation =
          toFloat(under.toEigen().cast<double>().slerp(impl.weight, local));
      if (hips && result.hipsPosition) {
        const Eigen::Vector4f at =
            parent.inverse() *
            Eigen::Vector4f(
                Eigen::Vector3f(result.hipsPosition->toEigen().cast<float>())
                    .homogeneous());
        position = PhVector3f(
            Eigen::Vector3f(underPosition.toEigen() +
                            static_cast<float>(impl.weight) *
                                (at.head<3>() - underPosition.toEigen())));
      }
      if (hold.lost && since < kEaseIn) {
        const float t = static_cast<float>(since / kEaseIn);
        rotation = PhQuaternionf(
            hold.from.toEigen().slerp(t, rotation.toEigen()).normalized());
        if (position)
          position = PhVector3f(Eigen::Vector3f(
              hold.fromPosition.toEigen() +
              t * (position->toEigen() - hold.fromPosition.toEigen())));
      }
      ++followed;
    } else if (hips && placeAcross) {
      // Not followed, someone seen: placed by the neck (above), turning back
      // to the pose under as a lost bone does.
      const double fading = since - impl.lostHold;
      const double fade = fading < 0.0 ? 0.0
                          : impl.lostFade > 0.0
                              ? std::min(fading / impl.lostFade, 1.0)
                              : 1.0;
      const float t = static_cast<float>(fade * fade * (3.0 - 2.0 * fade));
      if (hold.displayed)
        rotation = PhQuaternionf(
            hold.from.toEigen().slerp(t, under.toEigen()).normalized());
      const Eigen::Matrix4f parent = inFrame(node->getParent(), *root);
      const Eigen::Vector3f underAt =
          (parent * underPosition.toEigen().homogeneous()).head<3>();
      const double underHeight = up.dot(underAt.cast<double>());
      const Vec3d at =
          *placeAcross +
          up * (impl.unseenHipsHeight == PhRetargetHipsHeight::PoseUnder
                    ? underHeight
                    : impl.hipsHeight.value_or(underHeight));
      const Eigen::Vector4f local =
          parent.inverse() *
          Eigen::Vector4f(Eigen::Vector3f(at.cast<float>()).homogeneous());
      position = PhVector3f(
          Eigen::Vector3f(underPosition.toEigen() +
                          static_cast<float>(impl.weight) *
                              (local.head<3>() - underPosition.toEigen())));
    } else {
      // The hips lost with the person still seen (sat down, the legs out
      // of view): they stay where they were put, turning back only -- not
      // back across the floor to where the figure first stood.
      const bool keepPlace = hips && present && hold.displayMoved;
      const double fading = since - impl.lostHold;
      const double fade = freeze || fading < 0.0 ? 0.0
                          : impl.lostFade > 0.0
                              ? std::min(fading / impl.lostFade, 1.0)
                              : 1.0;
      if (!hold.displayed || (fade >= 1.0 && !keepPlace)) {
        hold.displayed = false; // the pose under, untouched
        continue;
      }
      // Held a while, then eased back: smooth at both ends.
      const float t = static_cast<float>(fade * fade * (3.0 - 2.0 * fade));
      rotation = PhQuaternionf(
          hold.from.toEigen().slerp(t, under.toEigen()).normalized());
      if (keepPlace)
        position = hold.fromPosition;
      else if (hips && hold.displayMoved)
        position = PhVector3f(Eigen::Vector3f(
            hold.fromPosition.toEigen() +
            t * (underPosition.toEigen() - hold.fromPosition.toEigen())));
    }
    if (position)
      impl.pose.write(*node, rotation, *position);
    else
      impl.pose.write(*node, rotation);
    hold.displayed = true;
    hold.display = rotation;
    hold.displayMoved = position.has_value();
    if (position)
      hold.displayPosition = *position;
  }

  // The arms bent to reach: as far as asked, and all the way where the elbow
  // is lost and the hand is not (it says where the arm is).
  int reaching = 0;
  for (size_t side = 0; side < result.handReach.size(); ++side) {
    const auto &[upper, lower, hand] = kArmBones[side];
    const bool elbowLost =
        !impl.holds[index(lower)].shown && impl.holds[index(hand)].shown;
    const double amount = elbowLost ? 1.0 : impl.reachHands;
    if (freeze || impl.fit == PhRetargetFit::Points || amount <= 0.0 ||
        !impl.reachHand(*root, figure, result, side, amount * impl.weight))
      continue;
    ++reaching;
    // What is shown is the bent arm: a bone lost later eases back from it.
    for (PhHumanoidBone b : {upper, lower, hand}) {
      BoneHold &hold = impl.holds[index(b)];
      hold.displayed = true;
      hold.display = nodes[index(b)]->transform().rotation();
    }
  }
  // The neck and the head kept within what a person's turn (as Unity's
  // humanoid muscles keep them), from the pose under: a point guessed where
  // the head is out of view never breaks the neck.
  const auto limitNeckAndHead = [&] {
    for (const auto &[bone, limit] : kNeckAndHead) {
      const size_t b = index(bone);
      PhNode3d *node = nodes[b];
      if (!node || !impl.holds[b].displayed)
        continue;
      // Its length: towards the next bone up the figure, in its own frame.
      Vec3d along = Vec3d::UnitY();
      if (bone == PhHumanoidBone::Neck && nodes[index(PhHumanoidBone::Head)])
        along = nodes[index(PhHumanoidBone::Head)]
                    ->transform()
                    .position()
                    .toEigen()
                    .cast<double>();
      else if (bone == PhHumanoidBone::Head)
        along = underTurn[b].toEigen().cast<double>().inverse() *
                node->transform().position().toEigen().cast<double>();
      if (along.squaredNorm() < 1e-12)
        continue;
      const Quat under = underTurn[b].toEigen().cast<double>().normalized();
      const Quat now = node->transform().rotation().toEigen().cast<double>();
      const Eigen::AngleAxisd turn(under.inverse() * now);
      const Vec3d limited =
          phLimitBallTurn(PhVector3d(Vec3d(turn.angle() * turn.axis())),
                          limit.first, limit.second,
                          PhVector3d(Vec3d(along.normalized())))
              .toEigen();
      const double angle = limited.norm();
      if (std::abs(angle - turn.angle()) < 1e-6)
        continue;
      const Quat held =
          angle < 1e-12
              ? under
              : Quat(under * Eigen::AngleAxisd(angle, limited / angle));
      impl.pose.write(*node, toFloat(held));
      impl.holds[b].display = node->transform().rotation();
    }
  };
  limitNeckAndHead();

  // The size the figure is made (matchSize): kept while no one is seen, so a
  // figure held does not shrink back.
  PhNode3d *hipsNode = nodes[index(PhHumanoidBone::Hips)];
  const Eigen::Vector3f underScale = hipsNode->transform().scale().toEigen();
  const bool matchSize = impl.fit == PhRetargetFit::Points && impl.matchSize;
  if (!matchSize) {
    impl.size.reset();
    impl.sizedAt.reset();
  }
  const auto resize = [&](double s) {
    impl.pose.writeScale(*hipsNode, PhVector3f(Eigen::Vector3f(
                                        underScale * static_cast<float>(s))));
  };
  if (matchSize && impl.size)
    resize(*impl.size);

  if (freeze)
    return impl.report(
        PhDiagnostic::info("No one seen: holding the last pose."));
  if (!present && followed == 0)
    return impl.report(
        PhDiagnostic::info("No one seen: back to the pose under."));

  // Fitted to the points: the joints on what the source has seen, the feet
  // planted where it has not seen them, from the pose just turned.
  std::string fitted;
  if (impl.fit == PhRetargetFit::Points && present) {
    const auto frameOf = [&](PhHumanoidBone b) {
      return phFrameInRoot(*nodes[index(b)], *root);
    };
    // How far apart two joints of the figure can be: along its bones from
    // one to the other, through the bone both hang from.
    const auto reach = [&](PhHumanoidBone a, PhHumanoidBone c) {
      const auto chainFrom = [&](PhHumanoidBone from) {
        std::vector<Vec3d> path;
        std::vector<PhHumanoidBone> bones;
        for (PhHumanoidBone b = from; b != PhHumanoidBone::Count;
             b = phHumanoidParent(b))
          if (nodes[index(b)]) {
            bones.push_back(b);
            path.push_back(frameOf(b).position.toEigen());
          }
        return std::pair{bones, path};
      };
      const auto [aBones, aPath] = chainFrom(a);
      const auto [cBones, cPath] = chainFrom(c);
      double length = 0.0;
      for (size_t k = 0; k < cBones.size(); ++k) {
        const auto common = std::find(aBones.begin(), aBones.end(), cBones[k]);
        if (common == aBones.end())
          continue;
        for (size_t m = 0; m < k; ++m)
          length += (cPath[m + 1] - cPath[m]).norm();
        for (size_t m = 0; m + 1 < aPath.size() &&
                           m < static_cast<size_t>(common - aBones.begin());
             ++m)
          length += (aPath[m + 1] - aPath[m]).norm();
        break;
      }
      return length;
    };

    // The points, trunk outwards; one farther from a point already taken
    // than the figure's bones between them could ever be is a wrong depth
    // (the wall behind a wrist), not where the joint is, and is left out
    // this step.
    std::vector<PhFullBodyGoal> pointGoals;
    int dropped = 0;
    for (PhHumanoidBone b : kPointBones) {
      const size_t i = index(b);
      if (!nodes[i] || !source.has(b) || source[b].confidence <= 0.0f ||
          !impl.holds[i].shown)
        continue;
      const Vec3d at = source[b].now.position.toEigen();
      bool wrong = false;
      for (PhHumanoidBone anchor : pointAnchors(b)) {
        const auto taken = std::find_if(
            pointGoals.begin(), pointGoals.end(),
            [&](const PhFullBodyGoal &g) { return g.bone == anchor; });
        if (taken == pointGoals.end())
          continue;
        wrong = (at - taken->where.position.toEigen()).norm() >
                kOutlierStretch * reach(anchor, b) + kOutlierSlack;
        break;
      }
      if (wrong) {
        ++dropped;
        continue;
      }
      PhFullBodyGoal goal;
      goal.bone = b;
      goal.where.position = source[b].now.position;
      goal.positionWeight = std::clamp(source[b].confidence, 0.2f, 1.0f);
      pointGoals.push_back(goal);
    }
    const size_t points = pointGoals.size();

    // The points, and what holds the rest of the figure, at the size it
    // stands at now.
    const auto goalsAt = [&](double size) {
      std::vector<PhFullBodyGoal> goals = pointGoals;
      // A foot not seen stands on the floor, at the height it stands at
      // rest, turned as it is.
      for (PhHumanoidBone foot :
           {PhHumanoidBone::LeftFoot, PhHumanoidBone::RightFoot}) {
        if (!nodes[index(foot)] || std::any_of(goals.begin(), goals.end(),
                                               [&](const PhFullBodyGoal &g) {
                                                 return g.bone == foot;
                                               }))
          continue;
        PhFullBodyGoal goal;
        goal.bone = foot;
        goal.where = frameOf(foot);
        const Vec3d at = goal.where.position.toEigen();
        const double rest = up.dot(figure.rest[index(foot)].position.toEigen());
        goal.where.position =
            PhVector3d(Vec3d(at + up * (size * rest - up.dot(at))));
        goal.positionWeight = 0.3;
        goal.rotationWeight = 0.3;
        goals.push_back(goal);
      }
      // The hip joints not seen, nothing says how the trunk leans: it keeps
      // the turn just given it (else the hips may go forward under a trunk
      // leaning back as well as under one upright) -- the hips, and the top
      // of the trunk (turned by the shoulders' line already: about the
      // vertical and sideways, not forward).
      if (std::any_of(goals.begin(), goals.end(), [](const PhFullBodyGoal &g) {
            return g.bone == PhHumanoidBone::LeftUpperLeg ||
                   g.bone == PhHumanoidBone::RightUpperLeg;
          }))
        return goals;
      const auto neck = std::find_if(pointGoals.begin(), pointGoals.end(),
                                     [](const PhFullBodyGoal &g) {
                                       return g.bone == PhHumanoidBone::Neck;
                                     });
      for (PhHumanoidBone b : {PhHumanoidBone::Hips, PhHumanoidBone::UpperChest,
                               PhHumanoidBone::Chest, PhHumanoidBone::Spine}) {
        if (!nodes[index(b)])
          continue;
        PhFullBodyGoal goal;
        goal.bone = b;
        goal.where = frameOf(b);
        goal.positionWeight = 0.0;
        goal.rotationWeight = 0.3;
        // The hips where the trunk so turned puts them under the neck seen.
        if (b == PhHumanoidBone::Hips && impl.translateHips &&
            neck != pointGoals.end() && nodes[index(PhHumanoidBone::Neck)]) {
          const Vec3d shift = neck->where.position.toEigen() -
                              frameOf(PhHumanoidBone::Neck).position.toEigen();
          goal.where.position =
              PhVector3d(Vec3d(goal.where.position.toEigen() + shift));
          goal.positionWeight = 0.5;
        }
        goals.push_back(goal);
        if (b != PhHumanoidBone::Hips)
          break;
      }
      return goals;
    };

    PhFullBodySolveOptions options;
    options.moveHips = impl.translateHips;
    options.hipsCost = 1.0; // the points say where the trunk is
    options.maxStretch = impl.maxStretch;
    options.weight = impl.weight;

    // The size, by what fits: now and then, the figure tried a little smaller
    // and bigger, and the one whose joints come nearest the points kept --
    // not by the lengths a tracker learns, which a limb pointing at the
    // camera shortens.
    if (matchSize && points >= kSizePoints &&
        (!impl.sizedAt || now - *impl.sizedAt >= kSizeEvery)) {
      impl.sizedAt = now;
      const double was = impl.size.value_or(1.0);
      const auto miss = [&](double size) {
        resize(size);
        const PhFullBodySolveResult tried = phSolveFullBody3d(
            *root, figure, goalsAt(size), options,
            [](PhNode3d &, const PhQuaternionf &, const PhVector3f *) {});
        double sum = 0.0, weights = 0.0;
        for (size_t g = 0; g < points && g < tried.errors.size(); ++g) {
          sum +=
              pointGoals[g].positionWeight * tried.errors[g] * tried.errors[g];
          weights += pointGoals[g].positionWeight;
        }
        return weights > 0.0 ? std::sqrt(sum / weights) : 0.0;
      };
      const double stays = miss(was);
      double best = was, bestMiss = stays;
      for (double step : kSizeSteps)
        for (double size : {was * step, was / step}) {
          size = std::clamp(size, kSmallest, kBiggest);
          if (const double m = miss(size); m < bestMiss) {
            best = size;
            bestMiss = m;
          }
        }
      // Moved only for a real gain: noise in the points does not set the
      // figure breathing.
      impl.size = bestMiss < stays * 0.97 ? best : was;
      resize(*impl.size);
    }
    const double size = matchSize ? impl.size.value_or(1.0) : 1.0;

    if (points) {
      const std::vector<PhFullBodyGoal> goals = goalsAt(size);
      const PhFullBodySolveResult solved =
          phSolveFullBody3d(*root, figure, goals, options,
                            [&](PhNode3d &node, const PhQuaternionf &rotation,
                                const PhVector3f *position) {
                              if (position)
                                impl.pose.write(node, rotation, *position);
                              else
                                impl.pose.write(node, rotation);
                            });
      // What is shown is the fitted pose: a bone lost later eases back from
      // it.
      const auto inPlay = phFullBodyBonesInPlay(figure, goals);
      for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
        if (!inPlay[b] || !nodes[b])
          continue;
        BoneHold &hold = impl.holds[b];
        hold.displayed = true;
        hold.display = nodes[b]->transform().rotation();
        if (b == index(PhHumanoidBone::Hips) && impl.translateHips) {
          hold.displayMoved = true;
          hold.displayPosition = nodes[b]->transform().position();
        }
      }
      double worst = 0.0;
      for (size_t g = 0; g < points && g < solved.errors.size(); ++g)
        worst = std::max(worst, solved.errors[g]);
      fitted =
          !solved.problem.empty()
              ? ", " + solved.problem
              : std::format(", fitted to {} points ({:.0f} mm at most){}{}",
                            points, worst * 1000.0,
                            dropped ? std::format(", {} left out", dropped)
                                    : std::string(),
                            matchSize ? std::format(", {:.2f}x size", size)
                                      : std::string());
    }
  }
  limitNeckAndHead();
  impl.report(PhDiagnostic::ok(
      std::format("Following {} bones{}{}{}{}.", followed,
                  result.hipsPosition && lowerBody
                      ? std::format(", hips moved at {:.2f}x", result.scale)
                      : std::string(),
                  lowerBody ? std::string() : std::string(", upper body only"),
                  reaching ? std::format(", {} hand{} reaching", reaching,
                                         reaching > 1 ? "s" : "")
                           : std::string(),
                  fitted)));
}

void PhRetargetComponent3d::onLoad() {
  PhComponent3d::onLoad();
  // Taken up where they stand as the scene loads: at rest.
  _impl->targetMap.reset();
  _impl->sourceMap.reset();
}

void PhRetargetComponent3d::peelPose() { _impl->pose.peel(); }

void PhRetargetComponent3d::onUnload() {
  _impl->letGo();
  PhComponent3d::onUnload();
}

void PhRetargetComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->letGo();
}

PH_REGISTRATION {
  PhEnum<PhRetargetLowerBody>("RetargetLowerBody")
      .module("Scene3d")
      .value("Auto", PhRetargetLowerBody::Auto)
      .value("Follow", PhRetargetLowerBody::Follow)
      .value("Ignore", PhRetargetLowerBody::Ignore);

  PhEnum<PhRetargetFit>("RetargetFit")
      .module("Scene3d")
      .value("Turns", PhRetargetFit::Turns)
      .value("Points", PhRetargetFit::Points);

  PhEnum<PhRetargetHipsHeight>("RetargetHipsHeight")
      .module("Scene3d")
      .value("Held", PhRetargetHipsHeight::Held)
      .value("PoseUnder", PhRetargetHipsHeight::PoseUnder);

  PhEnum<PhRetargetWhenLost>("RetargetWhenLost")
      .module("Scene3d")
      .value("Return", PhRetargetWhenLost::Return)
      .value("Hold", PhRetargetWhenLost::Hold);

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
      .property("reachHands", &PhRetargetComponent3d::getReachHands,
                &PhRetargetComponent3d::setReachHands)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "Bend the arms to put the hands where the source's are for this "
            "figure's size, so that hands that meet meet whatever the arms' "
            "length: 0 off, 1 all the way.")
      .property("forearmTwist", &PhRetargetComponent3d::getForearmTwist,
                &PhRetargetComponent3d::setForearmTwist)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much of the hand's roll about the forearm the forearm takes, "
            "the hand turned as it is: 0 all at the wrist (a skin pinched "
            "there), 1 all in the forearm.")
      .property("lowerBody", &PhRetargetComponent3d::getLowerBody,
                &PhRetargetComponent3d::setLowerBody)
      .meta(PhMeta::Description,
            "Whether the hips and legs follow. Auto: while either knee is "
            "seen -- otherwise the hips stay where they are and the legs go to "
            "the pose under, as for someone sitting at a webcam. Follow: "
            "always. Ignore: the upper body only.")
      .property("fit", &PhRetargetComponent3d::getFit,
                &PhRetargetComponent3d::setFit)
      .meta(PhMeta::Description,
            "Turns: each bone turned as the source's turned, the figure in its "
            "own proportions. Points: then the whole figure solved to put its "
            "joints on the points the source has seen (shoulders, elbows, "
            "wrists, neck, hip joints, knees, ankles), the feet planted on the "
            "floor where the legs are not seen. The points are taken in this "
            "node's frame: put it where the device's skeleton is.")
      .property("matchSize", &PhRetargetComponent3d::getMatchSize,
                &PhRetargetComponent3d::setMatchSize)
      .meta(PhMeta::Description,
            "With Points: make the figure the size of who it follows (scaled "
            "about its hips), found by trying it a little smaller and bigger "
            "now and then and keeping what fits the points best. Off: it keeps "
            "its size and gets as near as it can.")
      .property("maxStretch", &PhRetargetComponent3d::getMaxStretch,
                &PhRetargetComponent3d::setMaxStretch)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Description,
            "With Points: how much longer -- or shorter, to its inverse -- a "
            "bone may grow to get onto points it cannot reach by turning (a "
            "figure of other proportions). Dearer than any turn. 1: never.")
      .property("unseenHipsHeight", &PhRetargetComponent3d::getUnseenHipsHeight,
                &PhRetargetComponent3d::setUnseenHipsHeight)
      .meta(PhMeta::Description,
            "How high the hips are while not followed (their points or the "
            "knees out of view), placed across the floor by the neck. Held: as "
            "high as last followed -- the figure stands as it stood. "
            "PoseUnder: as the pose under has them -- a sitting animation "
            "under it sits where the person is.")
      .property("whenLost", &PhRetargetComponent3d::getWhenLost,
                &PhRetargetComponent3d::setWhenLost)
      .meta(PhMeta::Description,
            "When the source shows no one: their trunk (the hips, or both "
            "shoulders) is not seen -- the performer walked out of view. "
            "Return: each bone goes back to the pose under -- an idle "
            "animation, if one plays there. Hold: the last pose, until "
            "someone is seen again. To hide the figure instead, read "
            "`tracking`.")
      .property("lostHold", &PhRetargetComponent3d::getLostHold,
                &PhRetargetComponent3d::setLostHold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 5.0)
      .meta(PhMeta::Description,
            "Seconds a bone the source has lost stays where it was before "
            "going back, and `tracking` stays on after the last bone is lost: "
            "a performer lost for a moment does not set the figure moving.")
      .property("lostFade", &PhRetargetComponent3d::getLostFade,
                &PhRetargetComponent3d::setLostFade)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 5.0)
      .meta(PhMeta::Description,
            "Seconds a bone the source has lost takes to go back to the pose "
            "under; it comes back once seen for a moment.")
      .readonly_property("tracking", &PhRetargetComponent3d::isTracking)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Whether the source shows anyone: their trunk (the hips, or the "
            "spine by both shoulders) is followed, or was less than lostHold "
            "ago. For a graph (Get Property) to hide the "
            "figure or show something else.")
      .readonly_property("status", &PhRetargetComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}

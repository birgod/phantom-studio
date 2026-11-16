#include "scene/3d/PhFullBodySolve3d.hpp"

#include "PhEngine.hpp"
#include "kinematics/PhKinematicsServer.hpp"
#include "scene/3d/PhHumanoid3d.hpp"
#include "scene/3d/PhNode3d.hpp"

#include <cmath>
#include <format>

namespace {

using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;
using Bone = PhHumanoidBone;

size_t index(Bone b) { return static_cast<size_t>(b); }

// How far a bone swings and twists (about its length) from the pose under
// it, and how much moving it costs against the others: the trunk turns a
// little at each joint and readily nowhere, a shoulder blade less, the limbs
// as far as they go; an upper arm swings freely and twists a little.
struct BoneLimit {
  double swing = 0.0; // radians; 0, freely
  double twist = 0.0;
  double weight = 1.0;
};
BoneLimit limitOf(Bone b) {
  switch (b) {
  case Bone::Hips:
    return {0.8, 0.6, 2.0};
  case Bone::Spine:
  case Bone::Chest:
  case Bone::UpperChest:
    return {0.6, 0.35, 1.5};
  case Bone::Neck:
    return {0.6, 0.6, 1.5};
  case Bone::Head:
    return {0.9, 0.8, 1.0};
  case Bone::LeftShoulder:
  case Bone::RightShoulder:
    return {0.3, 0.2, 2.0};
  case Bone::LeftUpperArm:
  case Bone::RightUpperArm:
    return {0.0, 1.3, 1.0};
  case Bone::LeftHand:
  case Bone::RightHand:
    return {1.3, 1.6, 1.0};
  case Bone::LeftUpperLeg:
  case Bone::RightUpperLeg:
    return {1.8, 0.7, 1.0};
  case Bone::LeftFoot:
  case Bone::RightFoot:
    return {1.2, 0.4, 1.0};
  default:
    return {};
  }
}

bool isElbow(Bone b) {
  return b == Bone::LeftLowerArm || b == Bone::RightLowerArm;
}
bool isKnee(Bone b) {
  return b == Bone::LeftLowerLeg || b == Bone::RightLowerLeg;
}

constexpr double kMostBend = 2.7;    // radians from straight: about 155 degrees
constexpr double kStartBend = 0.1;   // a straight hinge's start
constexpr double kStretchCost = 5.0; // a bone's growing, against a turn's 1

} // namespace

PhKinematicPose phFrameInRoot(const PhNode3d &node, const PhNode3d &root) {
  const Eigen::Matrix4d m =
      root.getWorldMatrix().toEigen().cast<double>().inverse() *
      node.getWorldMatrix().toEigen().cast<double>();
  Eigen::Matrix3d r = m.topLeftCorner<3, 3>();
  for (int c = 0; c < 3; ++c)
    if (r.col(c).squaredNorm() > 1e-24)
      r.col(c).normalize();
  return {PhVector3d(Vec3(m.topRightCorner<3, 1>())),
          PhQuaterniond(Quat(r).normalized())};
}

std::array<bool, kPhHumanoidBoneCount>
phFullBodyBonesInPlay(const PhHumanoidFigure3d &figure,
                      const std::vector<PhFullBodyGoal> &goals) {
  std::array<bool, kPhHumanoidBoneCount> inPlay{};
  for (const PhFullBodyGoal &goal : goals)
    for (Bone b = goal.bone; b != Bone::Count; b = phHumanoidParent(b))
      if (figure.nodes[index(b)])
        inPlay[index(b)] = true;
  return inPlay;
}

PhFullBodySolveResult
phSolveFullBody3d(PhNode3d &root, const PhHumanoidFigure3d &figure,
                  const std::vector<PhFullBodyGoal> &goals,
                  const PhFullBodySolveOptions &options,
                  const PhFullBodyWriter &write) {
  const PhHumanoidNodes3d &nodes = figure.nodes;
  PhFullBodySolveResult out;
  if (!nodes[index(Bone::Hips)]) {
    out.problem = "No hips found under this node: name them in a Humanoid "
                  "component.";
    return out;
  }
  if (goals.empty()) {
    out.problem = "Nothing to hold.";
    return out;
  }

  // The bones between the hips and what is held, as they stand. And for each,
  // the next bone down the first chain through it: its length runs that way
  // (the head's chain comes before the hands', so the trunk's runs up the
  // neck).
  std::array<bool, kPhHumanoidBoneCount> inPlay{};
  std::array<int, kPhHumanoidBoneCount> next;
  next.fill(-1);
  for (const PhFullBodyGoal &goal : goals) {
    int below = -1;
    for (Bone b = goal.bone; b != Bone::Count; b = phHumanoidParent(b))
      if (nodes[index(b)]) {
        inPlay[index(b)] = true;
        if (next[index(b)] < 0)
          next[index(b)] = below;
        below = static_cast<int>(index(b));
      }
  }

  std::array<PhKinematicPose, kPhHumanoidBoneCount> at{};
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
    if (inPlay[b])
      at[b] = phFrameInRoot(*nodes[b], root);

  // Which way the figure faces now: its rest's, turned as its hips are.
  const auto &rest = figure.rest;
  Vec3 rightward = rest[index(Bone::RightUpperLeg)].position.toEigen() -
                   rest[index(Bone::LeftUpperLeg)].position.toEigen();
  if (rightward.squaredNorm() < 1e-12)
    rightward = rest[index(Bone::RightUpperArm)].position.toEigen() -
                rest[index(Bone::LeftUpperArm)].position.toEigen();
  if (rightward.squaredNorm() < 1e-12)
    rightward = -Vec3::UnitX();
  const Quat hipsTurn = at[index(Bone::Hips)].rotation.toEigen() *
                        rest[index(Bone::Hips)].rotation.toEigen().inverse();
  const Vec3 right = hipsTurn * rightward.normalized();
  const Vec3 up = hipsTurn * Vec3::UnitY();
  const Vec3 forward = right.cross(up);

  // The model: the hips free to go and turn, then a joint at each bone in
  // play, its zero the pose it stands in.
  PhKinematicModel model;
  std::array<int, kPhHumanoidBoneCount> link;
  link.fill(-1);
  // A bone let to stretch: its slide joint and its length.
  std::array<std::pair<int, double>, kPhHumanoidBoneCount> stretchOf;
  stretchOf.fill({-1, 0.0});
  // Hinges held straight: the solve starts them a little bent, the way they
  // bend -- straight, bending changes nothing to first order, and a solve
  // starting there never finds the knee (it tips the straight leg instead).
  std::vector<int> straightHinges;
  int base = -1;
  if (options.moveHips)
    for (int k = 0; k < 3; ++k) {
      PhKinematicJoint slide;
      slide.name = std::string("hips.") + "xyz"[k];
      slide.type = PhKinematicJointType::Prismatic;
      slide.parent = base;
      slide.axis = PhVector3d(Vec3(Vec3::Unit(k)));
      slide.weight = options.hipsCost;
      base = static_cast<int>(model.joints.size());
      model.joints.push_back(std::move(slide));
    }
  for (size_t i = 0; i < kPhHumanoidBoneCount; ++i) {
    if (!inPlay[i])
      continue;
    const Bone b = static_cast<Bone>(i);
    Bone parentBone = Bone::Count;
    for (Bone p = phHumanoidParent(b); p != Bone::Count;
         p = phHumanoidParent(p))
      if (link[index(p)] >= 0) {
        parentBone = p;
        break;
      }
    PhKinematicJoint joint;
    joint.name = std::string(phHumanoidBoneName(b));
    joint.link = nodes[i]->getName();
    joint.parent = parentBone == Bone::Count ? base : link[index(parentBone)];
    const PhKinematicPose parentFrame =
        parentBone == Bone::Count ? PhKinematicPose{} : at[index(parentBone)];
    joint.origin = parentFrame.inverse() * at[i];
    // Let to stretch: first a slide along the bone (its offset from the bone
    // it hangs from), as far as allowed either way. Only where that bone is
    // its node's parent: its length is then its node's offset.
    if (options.maxStretch > 1.0 && parentBone != Bone::Count &&
        nodes[index(parentBone)] == nodes[i]->getParent()) {
      const Vec3 offset = joint.origin.position.toEigen();
      const double length = offset.norm();
      if (length > 1e-6) {
        PhKinematicJoint slide;
        slide.name = joint.name + ".length";
        slide.type = PhKinematicJointType::Prismatic;
        slide.parent = joint.parent;
        slide.axis = PhVector3d(Vec3(offset / length));
        slide.lower = length * (1.0 / options.maxStretch - 1.0);
        slide.upper = length * (options.maxStretch - 1.0);
        slide.weight = kStretchCost;
        stretchOf[i] = {static_cast<int>(model.joints.size()), length};
        joint.parent = static_cast<int>(model.joints.size());
        model.joints.push_back(std::move(slide));
      }
    }
    const BoneLimit limit = limitOf(b);
    joint.type = PhKinematicJointType::Ball;
    joint.upper = limit.swing;
    joint.twist = limit.twist;
    joint.weight = limit.weight;
    // Its length: to the next bone down, or on from its parent at the ends;
    // the hips', up.
    Vec3 length = up;
    if (next[i] >= 0)
      length = at[next[i]].position.toEigen() - at[i].position.toEigen();
    else if (b != Bone::Hips)
      length = at[i].position.toEigen() - parentFrame.position.toEigen();
    if (length.squaredNorm() < 1e-12)
      length = up;
    joint.axis = PhVector3d(
        Vec3(at[i].rotation.toEigen().inverse() * length.normalized()));

    if (isElbow(b) || isKnee(b)) {
      // A hinge, bending in the plane it bends in -- straight, as such a
      // joint bends: a knee forwards, an elbow back, down and a little out.
      const Bone child = static_cast<Bone>(i + 1); // the hand or the foot
      const Vec3 a = parentFrame.position.toEigen();
      const Vec3 mid = at[i].position.toEigen();
      const Vec3 end = inPlay[index(child)]
                           ? at[index(child)].position.toEigen()
                           : Vec3(mid + (mid - a));
      const Vec3 u = mid - a, v = end - mid;
      const bool left = b == Bone::LeftLowerArm || b == Bone::LeftLowerLeg;
      const Vec3 hint =
          isKnee(b) ? forward
                    : Vec3(-forward - up + 0.5 * (left ? -right : right));
      Vec3 natural = hint.cross(u);
      if (natural.squaredNorm() < 1e-12)
        natural = right;
      natural.normalize();
      const Vec3 n = u.cross(v);
      const double angle = std::atan2(n.norm(), u.dot(v));
      Vec3 axis = natural;
      double bend = 0.0;
      if (n.norm() > std::sin(0.08) * u.norm() * v.norm()) {
        const double side = n.dot(natural) >= 0.0 ? 1.0 : -1.0;
        axis = side * n.normalized();
        bend = side * angle;
      } else
        straightHinges.push_back(static_cast<int>(model.joints.size()));
      joint.type = PhKinematicJointType::Revolute;
      joint.axis = PhVector3d(
          Vec3(at[i].rotation.toEigen().inverse() * axis).normalized());
      joint.lower = -bend;
      joint.upper = kMostBend - bend;
      joint.weight = 1.0;
    }
    link[i] = static_cast<int>(model.joints.size());
    model.joints.push_back(std::move(joint));
  }

  PhIkRequest request;
  request.restarts = 0; // from the pose it stands in, or not at all
  request.maxIterations = 100;
  if (!straightHinges.empty()) {
    request.seed.assign(model.coordinateCount(), 0.0);
    const std::vector<int> first = model.coordinateIndices();
    for (int j : straightHinges)
      request.seed[first[j]] = kStartBend;
  }
  for (const PhFullBodyGoal &goal : goals) {
    if (link[index(goal.bone)] < 0)
      continue;
    PhIkTarget target;
    target.link = link[index(goal.bone)];
    target.position = goal.where.position;
    target.rotation = goal.where.rotation;
    target.positionWeight = goal.positionWeight;
    target.rotationWeight = goal.rotationWeight;
    request.targets.push_back(target);
  }

  auto *server = PhEngine::getInstance().findSubsystem<PhKinematicsServer>();
  auto solver = server ? server->createSolver(model, options.provider)
                       : phCreateDlsKinematicsProvider()->createSolver(model);
  if (!solver) {
    out.problem = std::format("The solver \"{}\" cannot solve the figure.",
                              options.provider);
    return out;
  }
  const PhIkResult result = solver->solve(request);
  const std::vector<PhKinematicPose> frames = model.forward(result.coordinates);
  const std::vector<int> first = model.coordinateIndices();

  // Parents first, each bone turned as solved in the frame its parent now
  // has; the hips moved too.
  const Eigen::Matrix4d rootInverse =
      root.getWorldMatrix().toEigen().cast<double>().inverse();
  const double w = options.weight;
  for (size_t i = 0; i < kPhHumanoidBoneCount; ++i) {
    if (link[i] < 0)
      continue;
    PhNode3d *node = nodes[i];
    const PhKinematicPose &solved = frames[link[i]];
    const PhKinematicPose parentNow =
        node->getParent() && node->getParent() != &root
            ? phFrameInRoot(*node->getParent(), root)
            : PhKinematicPose{};
    const Quat local =
        parentNow.rotation.toEigen().inverse() * solved.rotation.toEigen();
    const Quat under = node->transform().rotation().toEigen().cast<double>();
    const PhQuaternionf rotation(
        Eigen::Quaternionf(under.slerp(w, local).normalized().cast<float>()));
    if (const auto [slide, length] = stretchOf[i]; slide >= 0) {
      // Stretched: its offset from its parent, longer or shorter.
      const double grown = (length + result.coordinates[first[slide]]) / length;
      const PhVector3f position(
          Eigen::Vector3f(node->transform().position().toEigen() *
                          static_cast<float>(1.0 + w * (grown - 1.0))));
      write(*node, rotation, &position);
    } else if (static_cast<Bone>(i) == Bone::Hips && options.moveHips) {
      // In the parent's own space, scale and all.
      const Eigen::Matrix4d parentMatrix =
          node->getParent() && node->getParent() != &root
              ? Eigen::Matrix4d(rootInverse * node->getParent()
                                                  ->getWorldMatrix()
                                                  .toEigen()
                                                  .cast<double>())
              : Eigen::Matrix4d::Identity();
      const Eigen::Vector4d p =
          parentMatrix.inverse() * solved.position.toEigen().homogeneous();
      const Eigen::Vector3f was = node->transform().position().toEigen();
      const Eigen::Vector3f to = p.head<3>().cast<float>();
      const PhVector3f position(Eigen::Vector3f(was + float(w) * (to - was)));
      write(*node, rotation, &position);
    } else {
      write(*node, rotation, nullptr);
    }
  }
  out.reached = result.reached;
  out.positionError = result.positionError;
  out.errors.reserve(goals.size());
  for (const PhFullBodyGoal &goal : goals)
    out.errors.push_back(
        link[index(goal.bone)] < 0
            ? 0.0
            : (frames[link[index(goal.bone)]].position.toEigen() -
               goal.where.position.toEigen())
                  .norm());
  return out;
}

#include "scene/3d/PhKinematics3d.hpp"

#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"

#include <functional>

namespace {

PhVector3d toDouble(const PhVector3f &v) {
  return PhVector3d(Eigen::Vector3d(v.toEigen().cast<double>()));
}

PhQuaterniond toDouble(const PhQuaternionf &q) {
  return PhQuaterniond(Eigen::Quaterniond(q.toEigen().cast<double>()));
}

PhVector3f toFloat(const PhVector3d &v) {
  return PhVector3f(Eigen::Vector3f(v.toEigen().cast<float>()));
}

PhQuaternionf toFloat(const PhQuaterniond &q) {
  return PhQuaternionf(Eigen::Quaternionf(q.toEigen().cast<float>()));
}

} // namespace

const PhTransformf &phZeroTransformOf(const PhNode3d &node) {
  const PhTransformf *saved = node.savedPose();
  return saved ? *saved : node.transform();
}

PhKinematicPose phPoseInFrameOf(const PhNode3d &frame, const PhNode3d &node) {
  const PhTransformf from(frame.getWorldMatrix());
  const PhTransformf to(node.getWorldMatrix());
  const PhQuaterniond back = toDouble(from.rotation()).inverse();
  return {back.rotate(toDouble(to.position()) - toDouble(from.position())),
          (back * toDouble(to.rotation())).normalized()};
}

PhKinematicJoint phKinematicJointOf(const PhJointComponent3d &joint) {
  PhKinematicJoint out;
  out.name = joint.getName();
  switch (joint.getJointType()) {
  case PhPhysicsJointType::Hinge:
    out.type = PhKinematicJointType::Revolute;
    break;
  case PhPhysicsJointType::Slider:
    out.type = PhKinematicJointType::Prismatic;
    break;
  default:
    return out;
  }
  const PhVector3f axis = joint.getAxis();
  out.axis = axis.lengthSquared() > 0.0f ? toDouble(axis.normalized())
                                         : PhVector3d::UnitX();
  out.anchor = toDouble(joint.getAnchor());
  out.lower = joint.getLowerLimit();
  out.upper = joint.getUpperLimit();
  return out;
}

PhKinematicTree3d
phKinematicTreeOf(PhNode3d &root, const PhNode3d *skip,
                  const std::function<bool(const PhNode3d &)> &bone) {
  PhKinematicTree3d tree;
  const std::function<void(PhNode3d &, int, const PhVector3f &)> walk =
      [&](PhNode3d &node, int parent, const PhVector3f &parentScale) {
        if (&node == skip || node.hasFlag(PhNodeFlag::EditorOnly))
          return;
        PhKinematicJoint link;
        for (auto *joint : node.getComponents<PhJointComponent3d>()) {
          link = phKinematicJointOf(*joint);
          if (link.moves())
            break;
        }
        if (!link.moves()) {
          link = {};
          if (bone && bone(node))
            link.type = PhKinematicJointType::Ball;
        }
        link.link = node.getName();
        link.id = node.getId();
        link.parent = parent;
        const PhTransformf &zero = phZeroTransformOf(node);
        if (parent >= 0) {
          link.origin.position = toDouble(PhVector3f(
              Eigen::Vector3f(parentScale.cwiseProduct(zero.position()))));
          link.origin.rotation = toDouble(zero.rotation());
        }
        const int self = static_cast<int>(tree.model.joints.size());
        tree.model.joints.push_back(std::move(link));
        tree.nodes.push_back(&node);
        for (auto *child : node.getChildren())
          walk(*child, self, zero.scale());
      };
  walk(root, -1, PhVector3f::Ones());
  return tree;
}

PhKinematicModel phKinematicModelOf(const PhNode3d &root) {
  // Walked, not changed: the nodes are only read.
  return phKinematicTreeOf(const_cast<PhNode3d &>(root)).model;
}

void phPoseJointNode(PhNode3d &node, const PhVector3f &restPosition,
                     const PhQuaternionf &restRotation,
                     const PhKinematicJoint &joint,
                     std::span<const double> coordinates) {
  const PhKinematicPose motion = joint.motion(coordinates);
  PhTransformf &transform = node.transform();
  transform.setRotation(restRotation * toFloat(motion.rotation));
  transform.setPosition(restPosition +
                        restRotation.rotate(toFloat(motion.position)));
}

void phMeasureJointNode(const PhNode3d &node, const PhVector3f &restPosition,
                        const PhQuaternionf &restRotation,
                        const PhKinematicJoint &joint,
                        std::span<const double> near, std::span<double> out) {
  const PhTransformf &now = node.transform();
  const PhKinematicPose motion{
      toDouble(restRotation.rotateInverse(now.position() - restPosition)),
      toDouble(restRotation.inverse() * now.rotation())};
  joint.coordinatesOf(motion, near, out);
}

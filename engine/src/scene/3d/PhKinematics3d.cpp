#include "PhKinematics3d.hpp"
#include "PhJointComponent3d.hpp"
#include "PhNode3d.hpp"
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

const PhTransformf &zeroOf(const PhNode3d &node) {
  const PhTransformf *saved = node.savedPose();
  return saved ? *saved : node.transform();
}

} // namespace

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

PhKinematicModel phKinematicModelOf(const PhNode3d &root) {
  PhKinematicModel model;
  const std::function<void(const PhNode3d &, int, const PhVector3f &)> walk =
      [&](const PhNode3d &node, int parent, const PhVector3f &parentScale) {
        if (node.hasFlag(PhNodeFlag::EditorOnly))
          return;
        PhKinematicJoint link;
        for (auto *joint : node.getComponents<PhJointComponent3d>()) {
          link = phKinematicJointOf(*joint);
          if (link.moves())
            break;
        }
        if (!link.moves())
          link = {};
        link.link = node.getName();
        link.id = node.getId();
        link.parent = parent;
        const PhTransformf &zero = zeroOf(node);
        if (parent >= 0) {
          link.origin.position = toDouble(PhVector3f(
              Eigen::Vector3f(parentScale.cwiseProduct(zero.position()))));
          link.origin.rotation = toDouble(zero.rotation());
        }
        const int self = static_cast<int>(model.joints.size());
        model.joints.push_back(std::move(link));
        for (auto *child : node.getChildren())
          walk(*child, self, zero.scale());
      };
  walk(root, -1, PhVector3f::Ones());
  return model;
}

void phPoseJointNode(PhNode3d &node, const PhVector3f &restPosition,
                     const PhQuaternionf &restRotation,
                     const PhKinematicJoint &joint, double coordinate) {
  const PhKinematicPose motion = joint.motion(coordinate);
  PhTransformf &transform = node.transform();
  transform.setRotation(restRotation * toFloat(motion.rotation));
  transform.setPosition(restPosition +
                        restRotation.rotate(toFloat(motion.position)));
}

double phMeasureJointNode(const PhNode3d &node, const PhVector3f &restPosition,
                          const PhQuaternionf &restRotation,
                          const PhKinematicJoint &joint, double near) {
  const PhTransformf &now = node.transform();
  const PhKinematicPose motion{
      toDouble(restRotation.rotateInverse(now.position() - restPosition)),
      toDouble(restRotation.inverse() * now.rotation())};
  return joint.coordinateOf(motion, near);
}

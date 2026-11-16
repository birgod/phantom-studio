#include "PhUrdfPhysics.hpp"

#include <core/PhLog.hpp>
#include <core/PhRef.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/physics/PhActuatorComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhJointCouplingComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/3d/components/physics/PhRobotComponent3d.hpp>
#include "PhRosAxes.hpp"
#include "PhUrdfImporter.hpp"
#include "PhUrdfModel.hpp"

#include <algorithm>
#include <format>
#include <memory>
#include <vector>

#include <Eigen/Eigenvalues>
#include <Eigen/Geometry>

namespace {

using Type = PhUrdfJoint::Type;

// A body too light to matter, for a moving link the URDF gives no mass: a
// solver cannot move what weighs nothing.
constexpr float kNominalMass = 1e-3f;
constexpr float kNominalInertia = 1e-6f;

Eigen::Isometry3d toIsometry(const PhUrdfPose &pose) {
  Eigen::Isometry3d result = Eigen::Isometry3d::Identity();
  result.translate(Eigen::Vector3d(pose.xyz.x(), pose.xyz.y(), pose.xyz.z()));
  result.rotate(Eigen::AngleAxisd(pose.rpy.z(), Eigen::Vector3d::UnitZ()) *
                Eigen::AngleAxisd(pose.rpy.y(), Eigen::Vector3d::UnitY()) *
                Eigen::AngleAxisd(pose.rpy.x(), Eigen::Vector3d::UnitX()));
  return result;
}

// Mass, centre and inertia about the centre, in the owning link's frame
// (ROS's axes), summed over the links welded to it.
struct MassProperties {
  double mass = 0.0;
  Eigen::Vector3d center = Eigen::Vector3d::Zero();
  Eigen::Matrix3d inertia = Eigen::Matrix3d::Zero();

  void add(double m, const Eigen::Vector3d &c, const Eigen::Matrix3d &i) {
    if (m <= 0.0)
      return;
    const double total = mass + m;
    const Eigen::Vector3d combined = (mass * center + m * c) / total;
    // Parallel axes: each part's inertia moved to the shared centre.
    const auto shifted = [](double partMass, const Eigen::Vector3d &d) {
      return partMass * (d.squaredNorm() * Eigen::Matrix3d::Identity() -
                         d * d.transpose());
    };
    inertia += shifted(mass, center - combined) + i + shifted(m, c - combined);
    mass = total;
    center = combined;
  }
};

void applyMass(PhRigidBodyComponent3d &body, const MassProperties &mass) {
  body.setMass(static_cast<float>(mass.mass));
  const Eigen::Vector3f center = mass.center.cast<float>();
  body.setCenterOfMass(PhRosAxes::point({center.x(), center.y(), center.z()}));

  // The tensor in the scene's axes, then its principal axes: the body holds
  // a diagonal and the turn onto it.
  const Eigen::Matrix3d axes =
      PhRosAxes::sceneFromRos().toEigen().block<3, 3>(0, 0).cast<double>();
  const Eigen::Matrix3d inertia = axes * mass.inertia * axes.transpose();
  const Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> solver(inertia);
  Eigen::Matrix3d principal = solver.eigenvectors();
  if (principal.determinant() < 0.0)
    principal.col(2) = -principal.col(2);
  const Eigen::Vector3d moments =
      solver.eigenvalues().cwiseMax(static_cast<double>(kNominalInertia));
  body.setInertiaDiagonal({static_cast<float>(moments.x()),
                           static_cast<float>(moments.y()),
                           static_cast<float>(moments.z())});
  body.setInertiaRotation(
      PhQuaternionf(Eigen::Quaternionf(principal.cast<float>())));
}

std::shared_ptr<PhCollisionShapeResource>
makePrimitiveShape(const PhUrdfGeometry &geometry) {
  auto shape = std::make_shared<PhCollisionShapeResource>();
  switch (geometry.type) {
  case PhUrdfGeometry::Type::Box:
    shape->setShapeType(PhCollisionShapeType::Box);
    shape->setHalfExtents(PhRosAxes::extents(geometry.size) * 0.5f);
    return shape;
  case PhUrdfGeometry::Type::Sphere:
    shape->setShapeType(PhCollisionShapeType::Sphere);
    shape->setRadius(geometry.radius);
    return shape;
  case PhUrdfGeometry::Type::Cylinder:
    // Along the link's z, the scene's y: the engine's cylinder axis.
    shape->setShapeType(PhCollisionShapeType::Cylinder);
    shape->setRadius(geometry.radius);
    shape->setHeight(geometry.length);
    return shape;
  default:
    return nullptr;
  }
}

} // namespace

void addUrdfPhysics(const PhUrdfRobot &robot, PhNode3d &root,
                    const std::unordered_map<std::string, PhNode3d *> &links,
                    const PhUrdfContainer3dResource &collisions,
                    const PhUrdfPhysicsOptions &options) {
  std::unordered_map<std::string, std::vector<const PhUrdfJoint *>> jointsFrom;
  for (const PhUrdfJoint &joint : robot.joints)
    jointsFrom[joint.parent].push_back(&joint);

  // Which link's body each link rides on, and where it sits in that link's
  // frame. A fixed joint welds; planar has no joint to stand for it here.
  struct Owner {
    std::string link;
    Eigen::Isometry3d pose = Eigen::Isometry3d::Identity();
  };
  std::unordered_map<std::string, Owner> ownerOf;
  const auto walk = [&](auto &self, const PhUrdfLink &link,
                        const Owner &owner) -> void {
    ownerOf[link.name] = owner;
    const auto it = jointsFrom.find(link.name);
    if (it == jointsFrom.end())
      return;
    for (const PhUrdfJoint *joint : it->second) {
      const PhUrdfLink *child = robot.findLink(joint->child);
      if (joint->type == Type::Planar)
        PH_LOG_WARN("URDF: planar joint '{}' is not supported; '{}' is "
                    "welded to '{}'",
                    joint->name, joint->child, joint->parent);
      if (joint->type == Type::Fixed || joint->type == Type::Planar)
        self(self, *child,
             {owner.link, owner.pose * toIsometry(joint->origin)});
      else
        self(self, *child, {child->name});
    }
  };
  for (const PhUrdfLink *link : robot.rootLinks())
    walk(walk, *link, {link->name});

  // The mass of every welded part on its owner.
  std::unordered_map<std::string, MassProperties> massOf;
  std::unordered_map<std::string, bool> collidesOf;
  for (const PhUrdfLink &link : robot.links) {
    const Owner &owner = ownerOf.at(link.name);
    collidesOf[owner.link] = collidesOf[owner.link] || !link.collisions.empty();
    if (!link.inertial)
      continue;
    const PhUrdfInertial &inertial = *link.inertial;
    const Eigen::Isometry3d frame = owner.pose * toIsometry(inertial.origin);
    Eigen::Matrix3d tensor;
    tensor << inertial.ixx, inertial.ixy, inertial.ixz, //
        inertial.ixy, inertial.iyy, inertial.iyz,       //
        inertial.ixz, inertial.iyz, inertial.izz;
    massOf[owner.link].add(inertial.mass, frame.translation(),
                           frame.linear() * tensor *
                               frame.linear().transpose());
  }

  // A body for every link that moves on its own, and the root's.
  std::unordered_map<std::string, PhRigidBodyComponent3d *> bodyOf;
  for (const PhUrdfLink &link : robot.links) {
    if (ownerOf.at(link.name).link != link.name)
      continue;
    auto body = std::make_shared<PhRigidBodyComponent3d>();
    const bool isRoot = robot.parentJoint(link.name) == nullptr;
    const bool dynamic = !isRoot || !options.fixedBase;
    body->setMotionType(dynamic ? PhPhysicsBodyMotion::Dynamic
                                : PhPhysicsBodyMotion::Static);
    if (const auto mass = massOf.find(link.name);
        mass != massOf.end() && mass->second.mass > 0.0) {
      applyMass(*body, mass->second);
    } else if (dynamic) {
      // No mass to go by: nearly weightless, with the colliders' shape for
      // its inertia when it has any.
      body->setMass(kNominalMass);
      if (!collidesOf[link.name])
        body->setInertiaDiagonal(
            {kNominalInertia, kNominalInertia, kNominalInertia});
    }
    bodyOf[link.name] = body.get();
    links.at(link.name)->addComponent(std::move(body));
  }

  // A joint on each moving link's node, holding it to its parent's body at
  // the link's origin: a URDF joint's frame is its child's.
  std::unordered_map<std::string, PhJointComponent3d *> jointByName;
  for (const PhUrdfJoint &urdfJoint : robot.joints) {
    PhPhysicsJointType type;
    switch (urdfJoint.type) {
    case Type::Revolute:
    case Type::Continuous:
      type = PhPhysicsJointType::Hinge;
      break;
    case Type::Prismatic:
      type = PhPhysicsJointType::Slider;
      break;
    default: // fixed and planar weld; floating is a free body
      continue;
    }
    auto joint = std::make_shared<PhJointComponent3d>();
    joint->setName(urdfJoint.name);
    joint->setJointType(type);
    joint->setConnectedBody(PhRef<PhRigidBodyComponent3d>(
        bodyOf.at(ownerOf.at(urdfJoint.parent).link)));
    joint->setAnchor(PhVector3f::Zero());
    // A hinge's axis says which way round is positive, a slide's which way
    // along: the mirror between the axes treats them differently.
    joint->setAxis(type == PhPhysicsJointType::Hinge
                       ? PhRosAxes::axial(urdfJoint.axis)
                       : PhRosAxes::point(urdfJoint.axis));
    if (urdfJoint.type != Type::Continuous && urdfJoint.hasLimit &&
        urdfJoint.upper > urdfJoint.lower) {
      joint->setLowerLimit(urdfJoint.lower);
      joint->setUpperLimit(urdfJoint.upper);
    }
    joint->setDamping(urdfJoint.damping);
    joint->setFrictionLoss(urdfJoint.friction);
    jointByName[urdfJoint.name] = joint.get();
    PhNode3d *childNode = links.at(urdfJoint.child);
    PhJointComponent3d *added = joint.get();
    // A mimic joint is moved by its coupling; a servo of its own would fight
    // that.
    const bool hasServo = options.servos && urdfJoint.mimic.empty();
    if (hasServo)
      joint->setArmature(options.servoArmature);
    childNode->addComponent(std::move(joint));
    if (hasServo) {
      auto servo = std::make_shared<PhActuatorComponent3d>();
      servo->setName(urdfJoint.name);
      servo->setTargetJoint(PhRef<PhJointComponent3d>(added));
      servo->setActuatorType(PhPhysicsActuatorType::Position);
      servo->setGain(options.servoGain);
      servo->setDamping(options.servoDamping);
      // What the URDF does say: how far it may go, and how hard it pushes.
      if (urdfJoint.type != Type::Continuous && urdfJoint.hasLimit &&
          urdfJoint.upper > urdfJoint.lower) {
        servo->setControlMin(urdfJoint.lower);
        servo->setControlMax(urdfJoint.upper);
      }
      if (urdfJoint.effort > 0.0f) {
        servo->setForceMin(-urdfJoint.effort);
        servo->setForceMax(urdfJoint.effort);
      }
      childNode->addComponent(std::move(servo));
    }

    // Neighbours overlap where they meet, as a CAD model's parts do: they
    // would push each other apart from the first step.
    if (options.selfCollision) {
      auto *child = bodyOf.at(urdfJoint.child);
      auto exclusions = child->getCollisionExclusions();
      exclusions.push_back(
          bodyOf.at(ownerOf.at(urdfJoint.parent).link)->getId());
      child->setCollisionExclusions(std::move(exclusions));
    }
  }

  // Without self-collision, every body leaves every other alone; the robot
  // still meets the floor and whatever else is in the scene.
  if (!options.selfCollision) {
    std::vector<PhRigidBodyComponent3d *> bodies;
    for (const PhUrdfLink &link : robot.links)
      if (const auto it = bodyOf.find(link.name);
          it != bodyOf.end() && ownerOf.at(link.name).link == link.name)
        bodies.push_back(it->second);
    for (size_t a = 0; a < bodies.size(); ++a) {
      std::vector<std::string> exclusions = bodies[a]->getCollisionExclusions();
      for (size_t b = a + 1; b < bodies.size(); ++b)
        exclusions.push_back(bodies[b]->getId());
      bodies[a]->setCollisionExclusions(std::move(exclusions));
    }
  }

  // Where a device takes the servos over: set its device and the robot moves
  // as that device is told.
  if (options.servos)
    root.addComponent(std::make_shared<PhRobotComponent3d>());

  // <mimic>: the coupling's first joint follows its second.
  for (const PhUrdfJoint &urdfJoint : robot.joints) {
    if (urdfJoint.mimic.empty())
      continue;
    const auto follower = jointByName.find(urdfJoint.name);
    const auto leader = jointByName.find(urdfJoint.mimic);
    if (follower == jointByName.end() || leader == jointByName.end()) {
      PH_LOG_WARN("URDF: joint '{}' mimics '{}', which does not move",
                  urdfJoint.name, urdfJoint.mimic);
      continue;
    }
    auto coupling = std::make_shared<PhJointCouplingComponent3d>();
    coupling->setJointA(PhRef<PhJointComponent3d>(follower->second));
    coupling->setJointB(PhRef<PhJointComponent3d>(leader->second));
    coupling->setPolycoef(
        {urdfJoint.mimicOffset, urdfJoint.mimicMultiplier, 0.0f, 0.0f, 0.0f});
    root.addComponent(std::move(coupling));
  }

  // Colliders, each on a node of its own at its origin. A mesh on a moving
  // body collides as its convex hull, which every backend can move; a static
  // one keeps its triangles.
  std::unordered_map<std::string, std::shared_ptr<PhCollisionShapeResource>>
      shapeByKey;
  for (const PhUrdfLink &link : robot.links) {
    const PhRigidBodyComponent3d *owner = bodyOf.at(ownerOf.at(link.name).link);
    const bool moving = owner->getMotionType() != PhPhysicsBodyMotion::Static;
    for (int c = 0; c < static_cast<int>(link.collisions.size()); ++c) {
      const PhUrdfCollision &collision =
          link.collisions[static_cast<size_t>(c)];
      std::shared_ptr<PhCollisionShapeResource> shape;
      if (collision.geometry.type == PhUrdfGeometry::Type::Mesh) {
        auto mesh = collisions.getMesh(
            PhUrdfContainer3dResource::collisionMeshId(link.name, c));
        if (!mesh)
          continue;
        const std::string key =
            std::format("{} {}", static_cast<void *>(mesh.get()), moving);
        auto &shared = shapeByKey[key];
        if (!shared) {
          shared = std::make_shared<PhCollisionShapeResource>();
          shared->setShapeType(moving ? PhCollisionShapeType::ConvexHull
                                      : PhCollisionShapeType::TriangleMesh);
          shared->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
          shared->setSimplifyError(options.collisionSimplifyError);
        }
        shape = shared;
      } else {
        shape = makePrimitiveShape(collision.geometry);
      }
      if (!shape)
        continue;
      auto *node = links.at(link.name)->createChild(
          collision.name.empty() ? "collision_" + std::to_string(c)
                                 : collision.name);
      setUrdfPose(*node, collision.origin);
      auto collider = std::make_shared<PhColliderComponent3d>();
      collider->setShape(PhRef<PhCollisionShapeResource>(shape));
      node->addComponent(std::move(collider));
    }
  }
}

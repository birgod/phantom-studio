#include "PhUsdPhysicsWriter.hpp"

#include "codec/3d/Ph3dClip.hpp"
#include "core/PhMesh3d.hpp"
#include "physics/PhCollisionShapeSize.hpp"
#include "resource/3d/PhCollisionShapeResource.hpp"
#include "resource/3d/PhPhysicsMaterialResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "PhUsdNames.hpp"
#include "PhUsdStageWriter.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>

#include <Eigen/Geometry>
#include <pxr/usd/usdGeom/capsule.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/cylinder.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/plane.h>
#include <pxr/usd/usdGeom/scope.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdPhysics/collisionAPI.h>
#include <pxr/usd/usdPhysics/driveAPI.h>
#include <pxr/usd/usdPhysics/filteredPairsAPI.h>
#include <pxr/usd/usdPhysics/fixedJoint.h>
#include <pxr/usd/usdPhysics/massAPI.h>
#include <pxr/usd/usdPhysics/materialAPI.h>
#include <pxr/usd/usdPhysics/meshCollisionAPI.h>
#include <pxr/usd/usdPhysics/prismaticJoint.h>
#include <pxr/usd/usdPhysics/revoluteJoint.h>
#include <pxr/usd/usdPhysics/rigidBodyAPI.h>
#include <pxr/usd/usdPhysics/scene.h>
#include <pxr/usd/usdPhysics/sphericalJoint.h>
#include <pxr/usd/usdPhysics/tokens.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>

using namespace pxr;

namespace {

constexpr float kDegrees = 180.0f / std::numbers::pi_v<float>;

// The whole of a node's place in the world, in the stage's frame.
Eigen::Matrix4f worldOf(const PhNode3d &node) {
  return phUsdOutOf(node.worldMatrix().toEigen());
}

// The same without its scale.
Eigen::Isometry3f rigidOf(const Eigen::Matrix4f &world) {
  Ph3dPose pose;
  ph3dPose(world.cast<double>(), pose);
  Eigen::Isometry3f rigid = Eigen::Isometry3f::Identity();
  rigid.translate(pose.position.toEigen());
  rigid.rotate(pose.rotation.toEigen());
  return rigid;
}

// The node whose body a node's colliders are of, or null.
const PhNode3d *carrierOf(const PhNode3d &node) {
  for (const PhNode3d *at = &node; at; at = at->parent())
    if (PhUsdPhysicsWriter::isBody(*at))
      return at;
  return nullptr;
}

// Where a collider is under its node's prim, without any scale: that is in the
// measures of its shape, which a scale that is uneven may not stretch.
Eigen::Matrix4f placeOf(const PhNode3d &node,
                        const PhColliderComponent3d &collider) {
  PhTransformf rigid = collider.place();
  rigid.setScale({1.0f, 1.0f, 1.0f});
  const Eigen::Matrix4f placed = phUsdOutOf(rigid.toMatrix().toEigen());
  Eigen::Matrix4f place = worldOf(node).inverse() * placed;
  // Not a scale of nearly one.
  Eigen::Matrix3f axes = place.topLeftCorner<3, 3>();
  if ((axes.transpose() * axes).isIdentity(1.0e-5f))
    place.topLeftCorner<3, 3>() =
        Eigen::Quaternionf(axes).normalized().toRotationMatrix();
  return place;
}

GfVec3f vec(const Eigen::Vector3f &v) { return GfVec3f(v.x(), v.y(), v.z()); }
GfQuatf quat(const Eigen::Quaternionf &q) {
  return GfQuatf(q.w(), q.x(), q.y(), q.z());
}

} // namespace

PhUsdPhysicsWriter::PhUsdPhysicsWriter(UsdStageRefPtr stage, SdfPath root,
                                       std::map<std::string, int> &leftOut)
    : _stage(std::move(stage)), _root(std::move(root)), _leftOut(leftOut) {}

bool PhUsdPhysicsWriter::collides(const PhNode3d &node) {
  return std::ranges::any_of(
      node.getComponents<PhColliderComponent3d>(),
      [](const auto *collider) { return collider->isEnabled(); });
}

bool PhUsdPhysicsWriter::isBody(const PhNode3d &node) {
  const auto *body = node.getComponent<PhRigidBodyComponent3d>();
  return body && body->isEnabled();
}

void PhUsdPhysicsWriter::add(const PhNode3d &node, const SdfPath &path) {
  const UsdPrim prim = _stage->GetPrimAtPath(path);
  if (const auto *world = node.getComponent<PhPhysicsWorldComponent3d>();
      world && world->isEnabled() && !_hasScene) {
    _hasScene = true;
    const auto scene = UsdPhysicsScene::Define(
        _stage, phUsdFreePath(_stage, _root, "PhysicsScene"));
    const Eigen::Vector3f gravity = phUsdOutOf(world->gravity()).cast<float>();
    const float strength = gravity.norm();
    if (strength > 0.0f)
      scene.CreateGravityDirectionAttr().Set(
          vec(Eigen::Vector3f(gravity / strength)));
    scene.CreateGravityMagnitudeAttr().Set(strength);
  }
  if (const auto *body = node.getComponent<PhRigidBodyComponent3d>();
      body && body->isEnabled()) {
    _bodies[body->id()] = path;
    addBody(node, prim);
  }
  for (const auto *collider : node.getComponents<PhColliderComponent3d>())
    if (collider->isEnabled())
      addCollider(node, *collider, path);
  _nodes.emplace_back(&node, path);
}

void PhUsdPhysicsWriter::addBody(const PhNode3d &node, const UsdPrim &prim) {
  const auto &body = *node.getComponent<PhRigidBodyComponent3d>();
  // What never moves is no body in a stage, but only what collides; under one
  // that moves it says so.
  if (body.motionType() == PhPhysicsBodyMotion::Static) {
    if (node.parent() && carrierOf(*node.parent()))
      UsdPhysicsRigidBodyAPI::Apply(prim).CreateRigidBodyEnabledAttr().Set(
          false);
    return;
  }
  const auto api = UsdPhysicsRigidBodyAPI::Apply(prim);
  if (body.motionType() == PhPhysicsBodyMotion::Kinematic)
    api.CreateKinematicEnabledAttr().Set(true);
  if (body.startAsleep())
    api.CreateStartsAsleepAttr().Set(true);
  if (!body.linearVelocity().isZero())
    api.CreateVelocityAttr().Set(vec(phUsdOutOf(body.linearVelocity())));
  if (!body.angularVelocity().isZero())
    api.CreateAngularVelocityAttr().Set(vec(
        Eigen::Vector3f(phUsdTurnOutOf(body.angularVelocity()) * kDegrees)));
  const auto mass = UsdPhysicsMassAPI::Apply(prim);
  mass.CreateMassAttr().Set(body.mass());
  if (!body.inertiaDiagonal().isZero()) {
    // A backend has no scale for it, and a stage has its prim's.
    const Eigen::Matrix4f world = worldOf(node);
    const Eigen::Vector3f center =
        rigidOf(world).linear() * phUsdOutOf(body.centerOfMass());
    mass.CreateCenterOfMassAttr().Set(
        vec(Eigen::Vector3f(world.topLeftCorner<3, 3>().inverse() * center)));
    const PhVector3f diagonal = body.inertiaDiagonal();
    mass.CreateDiagonalInertiaAttr().Set(
        GfVec3f(diagonal.x(), diagonal.y(), diagonal.z()));
    mass.CreatePrincipalAxesAttr().Set(
        quat(phUsdOutOf(body.inertiaRotation())));
  }
}

void PhUsdPhysicsWriter::addCollider(const PhNode3d &node,
                                     const PhColliderComponent3d &collider,
                                     const SdfPath &under) {
  const auto shape = collider.met().shared();
  if (!shape)
    return;
  if (collider.isTrigger()) {
    ++_leftOut["trigger"];
    return;
  }
  const SdfPath path = phUsdFreePath(_stage, under, "Collider");
  Eigen::Matrix4f at = placeOf(node, collider);
  PhCollisionShapeDesc sized;
  sized.type = shape->shapeType();
  sized.halfExtents = shape->halfExtents();
  sized.radius = shape->radius();
  sized.height = shape->height();
  sized.mesh = shape->collisionMesh();
  PhCollisionShapeSize().apply(sized, collider.place().scale());
  UsdGeomGprim prim;
  switch (sized.type) {
  case PhCollisionShapeType::Box: {
    const auto cube = UsdGeomCube::Define(_stage, path);
    cube.CreateSizeAttr().Set(2.0);
    at.topLeftCorner<3, 3>() *= sized.halfExtents.toEigen().asDiagonal();
    prim = cube;
    break;
  }
  case PhCollisionShapeType::Sphere: {
    const auto sphere = UsdGeomSphere::Define(_stage, path);
    sphere.CreateRadiusAttr().Set(double(sized.radius));
    prim = sphere;
    break;
  }
  case PhCollisionShapeType::Capsule: {
    const auto capsule = UsdGeomCapsule::Define(_stage, path);
    capsule.CreateAxisAttr().Set(UsdGeomTokens->y);
    capsule.CreateRadiusAttr().Set(double(sized.radius));
    // A stage's height is without the ends.
    capsule.CreateHeightAttr().Set(
        std::max(0.0, double(sized.height) - 2.0 * sized.radius));
    prim = capsule;
    break;
  }
  case PhCollisionShapeType::Cylinder: {
    const auto cylinder = UsdGeomCylinder::Define(_stage, path);
    cylinder.CreateAxisAttr().Set(UsdGeomTokens->y);
    cylinder.CreateRadiusAttr().Set(double(sized.radius));
    cylinder.CreateHeightAttr().Set(double(sized.height));
    prim = cylinder;
    break;
  }
  case PhCollisionShapeType::Plane: {
    const auto plane = UsdGeomPlane::Define(_stage, path);
    plane.CreateAxisAttr().Set(UsdGeomTokens->y);
    prim = plane;
    break;
  }
  case PhCollisionShapeType::ConvexHull:
  case PhCollisionShapeType::TriangleMesh: {
    const auto &mesh = sized.mesh;
    if (!mesh || !mesh->isValid())
      return;
    const auto made = UsdGeomMesh::Define(_stage, path);
    phUsdWriteFaces(*mesh, made);
    UsdPhysicsMeshCollisionAPI::Apply(made.GetPrim())
        .CreateApproximationAttr()
        .Set(sized.type == PhCollisionShapeType::ConvexHull
                 ? UsdPhysicsTokens->convexHull
                 : UsdPhysicsTokens->none);
    prim = made;
    break;
  }
  default:
    ++_leftOut["collider that is an ellipsoid or a height field"];
    return;
  }
  const PhNode3d *carrier = carrierOf(node);
  // Turned under a node of uneven scale it is sheared there, which not every
  // reader has. What never moves need not be under it.
  Ph3dPose square;
  const bool apart =
      carrier &&
      carrier->getComponent<PhRigidBodyComponent3d>()->motionType() ==
          PhPhysicsBodyMotion::Static &&
      !ph3dPose(at.cast<double>(), square);
  phUsdPlace(prim, apart ? Eigen::Matrix4f(worldOf(node) * at) : at);
  if (apart)
    prim.SetResetXformStack(true);
  if (carrier)
    _colliders[carrier->getComponent<PhRigidBodyComponent3d>()->id()].push_back(
        path);
  prim.CreatePurposeAttr().Set(UsdGeomTokens->guide);
  UsdPhysicsCollisionAPI::Apply(prim.GetPrim());
  if (const auto surface = collider.material().shared())
    bind(prim.GetPrim(), *surface);
  if (collider.layer() != 1u || collider.mask() != 0xffffffffu)
    ++_leftOut["layers of a collider"];
}

void PhUsdPhysicsWriter::bind(const UsdPrim &prim,
                              const PhPhysicsMaterialResource &from) {
  UsdShadeMaterial &material = _surfaces[from.id()];
  if (!material) {
    const SdfPath scope = _root.AppendChild(TfToken("PhysicsMaterials"));
    UsdGeomScope::Define(_stage, scope);
    material = UsdShadeMaterial::Define(
        _stage, phUsdFreePath(_stage, scope, from.name()));
    const auto api = UsdPhysicsMaterialAPI::Apply(material.GetPrim());
    api.CreateStaticFrictionAttr().Set(from.friction());
    api.CreateDynamicFrictionAttr().Set(from.friction());
    api.CreateRestitutionAttr().Set(from.restitution());
  }
  UsdShadeMaterialBindingAPI::Apply(prim).Bind(
      material, UsdShadeTokens->fallbackStrength, TfToken("physics"));
}

void PhUsdPhysicsWriter::finish() {
  for (const auto &[node, path] : _nodes) {
    addJoints(*node, path);
    const auto *body = node->getComponent<PhRigidBodyComponent3d>();
    if (!body || !body->isEnabled())
      continue;
    SdfPathVector passes;
    for (const std::string &id : body->collisionExclusions())
      std::ranges::copy(partsOf(id), std::back_inserter(passes));
    if (passes.empty())
      continue;
    for (const SdfPath &part : partsOf(body->id()))
      UsdPhysicsFilteredPairsAPI::Apply(_stage->GetPrimAtPath(part))
          .CreateFilteredPairsRel()
          .SetTargets(passes);
  }
}

SdfPathVector PhUsdPhysicsWriter::partsOf(const std::string &body) const {
  const auto found = _bodies.find(body);
  if (found == _bodies.end())
    return {};
  if (_stage->GetPrimAtPath(found->second).HasAPI<UsdPhysicsRigidBodyAPI>())
    return {found->second};
  const auto parts = _colliders.find(body);
  return parts == _colliders.end() ? SdfPathVector{} : parts->second;
}

void PhUsdPhysicsWriter::addJoints(const PhNode3d &node, const SdfPath &path) {
  using Type = PhPhysicsJointType;
  const auto actuators = node.getComponents<PhActuatorComponent3d>();
  std::vector<const PhActuatorComponent3d *> used;
  for (const auto *joint : node.getComponents<PhJointComponent3d>()) {
    // One of the scene's, which a reference to it only watches.
    const PhRigidBodyComponent3d *to = joint->connectedBody().get();
    if (!joint->isEnabled() || !to || !to->node() ||
        !node.getComponent<PhRigidBodyComponent3d>())
      continue;
    const auto other = _bodies.find(to->id());
    if (other == _bodies.end()) {
      ++_leftOut["joint to what is not written"];
      continue;
    }
    const Type type = joint->jointType();
    const bool slides = type == Type::Slider;
    const bool turns = type == Type::Hinge;

    // Its frames are at the anchor with X along the axis, and both the same as
    // they stand: that is where backends count from.
    if (joint->initialPosition() != 0.0f)
      ++_leftOut["place a joint starts at"];
    const Eigen::Matrix4f held = worldOf(node);
    const Eigen::Matrix4f holds = worldOf(*to->node());
    const Eigen::Isometry3f rigid = rigidOf(held);
    const Eigen::Vector3f axis =
        (slides ? phUsdOutOf(joint->axis()) : phUsdTurnOutOf(joint->axis()))
            .normalized();
    const Eigen::Quaternionf turned =
        Eigen::Quaternionf::FromTwoVectors(Eigen::Vector3f::UnitX(), axis);
    const Eigen::Vector3f at = rigid * phUsdOutOf(joint->anchor());
    const Eigen::Quaternionf turn = Eigen::Quaternionf(rigid.linear()) * turned;
    const auto placeIn = [](const Eigen::Matrix4f &world,
                            const Eigen::Vector3f &point) {
      return vec(
          Eigen::Vector3f((world.inverse() * point.homogeneous()).head<3>()));
    };

    const SdfPath jointPath = phUsdFreePath(
        _stage, path, joint->name().empty() ? "Joint" : joint->name());
    UsdPhysicsJoint made;
    const float unit = turns ? kDegrees : 1.0f;
    const bool limited = joint->lowerLimit() != joint->upperLimit();
    if (turns) {
      const auto hinge = UsdPhysicsRevoluteJoint::Define(_stage, jointPath);
      hinge.CreateAxisAttr().Set(UsdPhysicsTokens->x);
      if (limited) {
        hinge.CreateLowerLimitAttr().Set(joint->lowerLimit() * unit);
        hinge.CreateUpperLimitAttr().Set(joint->upperLimit() * unit);
      }
      made = hinge;
    } else if (slides) {
      const auto slider = UsdPhysicsPrismaticJoint::Define(_stage, jointPath);
      slider.CreateAxisAttr().Set(UsdPhysicsTokens->x);
      if (limited) {
        slider.CreateLowerLimitAttr().Set(joint->lowerLimit());
        slider.CreateUpperLimitAttr().Set(joint->upperLimit());
      }
      made = slider;
    } else if (type == Type::Ball) {
      made = UsdPhysicsSphericalJoint::Define(_stage, jointPath);
    } else {
      made = UsdPhysicsFixedJoint::Define(_stage, jointPath);
    }
    // As the engine has it, what is held meets what it hangs on where that
    // never moves. A pair that is not to meet says so itself.
    if (to->motionType() == PhPhysicsBodyMotion::Static)
      made.CreateCollisionEnabledAttr().Set(true);
    if (joint->breakForce() > 0.0f)
      made.CreateBreakForceAttr().Set(joint->breakForce());
    if (joint->breakTorque() > 0.0f)
      made.CreateBreakTorqueAttr().Set(joint->breakTorque());
    made.CreateBody0Rel().SetTargets({other->second});
    made.CreateBody1Rel().SetTargets({path});
    made.CreateLocalPos0Attr().Set(placeIn(holds, at));
    made.CreateLocalPos1Attr().Set(placeIn(held, at));
    made.CreateLocalRot0Attr().Set(
        quat((Eigen::Quaternionf(rigidOf(holds).linear()).conjugate() * turn)
                 .normalized()));
    made.CreateLocalRot1Attr().Set(quat(turned));

    // What drives it, or the spring it has itself.
    if (joint->isMotorEnabled())
      ++_leftOut["motor of a joint"];
    if (!turns && !slides)
      continue;
    float stiffness = joint->stiffness();
    float damping = joint->damping();
    float place = joint->springReference();
    float speed = 0.0f;
    float force = 0.0f;
    for (const auto *actuator : actuators) {
      const PhPhysicsActuatorType kind = actuator->actuatorType();
      if (!actuator->isEnabled() || actuator->targetJoint().get() != joint ||
          actuator->gear() != 1.0f ||
          (kind != PhPhysicsActuatorType::Position &&
           kind != PhPhysicsActuatorType::Velocity))
        continue;
      used.push_back(actuator);
      const bool servo = kind == PhPhysicsActuatorType::Position;
      stiffness = servo ? actuator->gain() : 0.0f;
      damping = servo ? actuator->damping() : actuator->gain();
      (servo ? place : speed) = actuator->control();
      force = std::max(-actuator->forceMin(), actuator->forceMax());
      break;
    }
    if (stiffness <= 0.0f && damping <= 0.0f)
      continue;
    const auto drive = UsdPhysicsDriveAPI::Apply(
        made.GetPrim(),
        turns ? UsdPhysicsTokens->angular : UsdPhysicsTokens->linear);
    drive.CreateTypeAttr().Set(UsdPhysicsTokens->force);
    drive.CreateStiffnessAttr().Set(stiffness / unit);
    drive.CreateDampingAttr().Set(damping / unit);
    if (stiffness > 0.0f)
      drive.CreateTargetPositionAttr().Set(place * unit);
    if (speed != 0.0f)
      drive.CreateTargetVelocityAttr().Set(speed * unit);
    if (force > 0.0f)
      drive.CreateMaxForceAttr().Set(force);
  }
  for (const auto *actuator : actuators)
    if (actuator->isEnabled() && !std::ranges::count(used, actuator))
      ++_leftOut["actuator that is not a joint's servo"];
}

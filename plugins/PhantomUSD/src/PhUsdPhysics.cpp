#include "PhUsdPhysics.hpp"

#include "codec/3d/Ph3dClip.hpp"
#include "core/PhLog.hpp"
#include "PhUsdMaterials.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numbers>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include <Eigen/Geometry>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/rotation.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdPhysics/collisionGroup.h>
#include <pxr/usd/usdPhysics/joint.h>
#include <pxr/usd/usdPhysics/massAPI.h>
#include <pxr/usd/usdPhysics/metrics.h>
#include <pxr/usd/usdPhysics/parseUtils.h>
#include <pxr/usd/usdPhysics/rigidBodyAPI.h>
#include <pxr/usd/usdPhysics/tokens.h>

using namespace pxr;

namespace {

using Physics = Ph3dDecodePhysics;
using Type = UsdPhysicsObjectType;

constexpr double kDegree = std::numbers::pi / 180.0;
// Where a limit on one side only has its other: turns or metres enough.
constexpr float kFar = 1.0e4f;
// What a collider's layers have room for beside the one of those in no group.
constexpr size_t kMostGroups = 14;

GfVec3d axisOf(UsdPhysicsAxis axis) {
  return GfVec3d(axis == UsdPhysicsAxis::X, axis == UsdPhysicsAxis::Y,
                 axis == UsdPhysicsAxis::Z);
}

// One of the stage's shapes, in its units and with its scale in its measures --
// all but a mesh's.
struct Shape {
  SdfPath path;
  SdfPath body;
  Type type = Type::Undefined;
  bool enabled = true;
  GfVec3f half{0.0f};
  double radius = 0.0;
  double halfHeight = 0.0; // of a capsule, between its ends' centres
  UsdPhysicsAxis axis = UsdPhysicsAxis::Z;
  TfToken approximation;
  SdfPathVector materials;
  SdfPathVector groups;
  SdfPathVector passes;
};

struct Joint {
  UsdPhysicsJointDesc desc{Type::Undefined};
  // The ways it can move, along or about the axes of its frames.
  struct Way {
    bool turns = false;
    GfVec3d axis{0.0};
    UsdPhysicsJointLimit limit;
    UsdPhysicsJointDrive drive;
  };
  std::vector<Way> ways;
  bool ball = false;
};

// How the mass of a shape lies, at a density of one.
struct Solid {
  double volume = 0.0;
  Eigen::Vector3d center = Eigen::Vector3d::Zero();
  Eigen::Matrix3d inertia = Eigen::Matrix3d::Zero(); // about its centre
};

Eigen::Matrix3d boxInertia(double mass, const Eigen::Vector3d &half) {
  const Eigen::Vector3d s = half.cwiseProduct(half);
  return (mass / 3.0 *
          Eigen::Vector3d(s.y() + s.z(), s.x() + s.z(), s.x() + s.y()))
      .asDiagonal();
}

// Of one that is round about an axis.
Eigen::Matrix3d roundInertia(const GfVec3d &axis, double along, double across) {
  const Eigen::Vector3d a(axis[0], axis[1], axis[2]);
  return across * Eigen::Matrix3d::Identity() +
         (along - across) * a * a.transpose();
}

Solid solidOf(const Ph3dDecodeMesh &mesh, const Eigen::Matrix3d &by) {
  Solid solid;
  Eigen::Vector3d low = Eigen::Vector3d::Constant(DBL_MAX);
  Eigen::Vector3d high = -low;
  const auto pointAt = [&](size_t i) -> Eigen::Vector3d {
    const PhVector3f &p = mesh.vertices[i].position;
    return by * Eigen::Vector3d(p.x(), p.y(), p.z());
  };
  for (size_t i = 0; i < mesh.vertices.size(); ++i) {
    low = low.cwiseMin(pointAt(i));
    high = high.cwiseMax(pointAt(i));
  }
  if (mesh.vertices.empty())
    return solid;
  // Of the tetrahedra from the middle to each triangle.
  const Eigen::Vector3d middle = 0.5 * (low + high);
  Eigen::Vector3d first = Eigen::Vector3d::Zero();
  Eigen::Matrix3d second = Eigen::Matrix3d::Zero();
  const size_t count =
      mesh.indices.empty() ? mesh.vertices.size() : mesh.indices.size();
  const auto cornerAt = [&](size_t i) -> Eigen::Vector3d {
    return pointAt(mesh.indices.empty() ? i : mesh.indices[i]) - middle;
  };
  for (size_t i = 0; i + 2 < count; i += 3) {
    const Eigen::Vector3d a = cornerAt(i);
    const Eigen::Vector3d b = cornerAt(i + 1);
    const Eigen::Vector3d c = cornerAt(i + 2);
    const double volume = a.dot(b.cross(c)) / 6.0;
    const Eigen::Vector3d sum = a + b + c;
    solid.volume += volume;
    first += volume / 4.0 * sum;
    second += volume / 20.0 *
              (a * a.transpose() + b * b.transpose() + c * c.transpose() +
               sum * sum.transpose());
  }
  if (solid.volume < 0.0) {
    solid.volume = -solid.volume;
    first = -first;
    second = -second;
  }
  const Eigen::Vector3d half = 0.5 * (high - low);
  const double box = 8.0 * half.prod();
  if (solid.volume <= box * 1.0e-3) { // open, or with its faces any way round
    solid.volume = box;
    solid.center = middle;
    solid.inertia = boxInertia(box, half);
    return solid;
  }
  const Eigen::Vector3d center = first / solid.volume;
  second -= solid.volume * center * center.transpose();
  solid.inertia = second.trace() * Eigen::Matrix3d::Identity() - second;
  solid.center = middle + center;
  return solid;
}

class PhysicsReader {
public:
  PhysicsReader(const PhUsdPhysicsSource &source, Ph3dDecodeResult &out,
                std::map<std::string, int> &unread)
      : _source(source), _frame(source.frame), _out(out), _unread(unread),
        _transforms(source.time),
        _kilograms(UsdPhysicsGetStageKilogramsPerUnit(source.stage)) {}

  void read() {
    UsdPhysicsLoadStageFromPrimRange(
        _source.stage, {SdfPath::AbsoluteRootPath()},
        [this](Type type, TfSpan<const SdfPath> paths,
               TfSpan<const UsdPhysicsObjectDesc> descs,
               const VtValue &) { take(type, paths.size(), descs.data()); },
        VtValue());
    if (_scenes.empty() && _bodies.empty() && _shapes.empty())
      return;
    addScene();
    nameGroups();
    for (const auto &[path, desc] : _bodies)
      addBody(desc);
    for (const auto &[path, shape] : _shapes)
      if (shape.enabled)
        addCollider(shape);
    for (const Joint &joint : _joints)
      addJoint(joint);
    addPasses();
  }

private:
  template <typename Desc>
  static const Desc *as(const UsdPhysicsObjectDesc *descs) {
    return static_cast<const Desc *>(descs);
  }

  void take(Type type, size_t count, const UsdPhysicsObjectDesc *descs) {
    // Each list is of its own type's descriptions.
    const auto each = [&](auto *of, const auto &use) {
      for (size_t i = 0; i < count; ++i)
        if (of[i].isValid && isPlaced(of[i].primPath))
          use(of[i]);
    };
    const auto shape = [&](const UsdPhysicsShapeDesc &desc) -> Shape & {
      Shape &made = _shapes[desc.primPath];
      made.path = desc.primPath;
      made.body = desc.rigidBody;
      made.type = desc.type;
      made.enabled = desc.collisionEnabled;
      made.materials = desc.GetMaterials();
      made.groups = desc.GetCollisionGroups();
      made.passes = desc.GetFilteredCollisions();
      return made;
    };
    const auto round = [&](const auto &desc) {
      Shape &made = shape(desc);
      made.radius = desc.radius;
      made.halfHeight = desc.halfHeight;
      made.axis = desc.axis;
    };
    // Round about an axis and not the same at its ends: its faces' hull.
    const auto tapered = [&](const auto &desc) { shape(desc); };
    const auto joint = [&](const UsdPhysicsJointDesc &desc) -> Joint * {
      if (!desc.jointEnabled)
        return nullptr;
      _joints.push_back({});
      _joints.back().desc = desc;
      return &_joints.back();
    };
    switch (type) {
    case Type::Scene:
      each(as<UsdPhysicsSceneDesc>(descs),
           [&](const auto &desc) { _scenes.push_back(desc); });
      break;
    case Type::RigidBody:
      each(as<UsdPhysicsRigidBodyDesc>(descs),
           [&](const auto &desc) { _bodies.emplace(desc.primPath, desc); });
      break;
    case Type::RigidBodyMaterial:
      each(as<UsdPhysicsRigidBodyMaterialDesc>(descs),
           [&](const auto &desc) { _materials.emplace(desc.primPath, desc); });
      break;
    case Type::CollisionGroup:
      each(as<UsdPhysicsCollisionGroupDesc>(descs),
           [&](const auto &desc) { _groups.push_back(desc); });
      break;
    case Type::SphereShape:
      each(as<UsdPhysicsSphereShapeDesc>(descs),
           [&](const auto &desc) { shape(desc).radius = desc.radius; });
      break;
    case Type::CubeShape:
      each(as<UsdPhysicsCubeShapeDesc>(descs),
           [&](const auto &desc) { shape(desc).half = desc.halfExtents; });
      break;
    case Type::CapsuleShape:
      each(as<UsdPhysicsCapsuleShapeDesc>(descs), round);
      break;
    case Type::CylinderShape:
      each(as<UsdPhysicsCylinderShapeDesc>(descs), round);
      break;
    case Type::Capsule1Shape:
      each(as<UsdPhysicsCapsule1ShapeDesc>(descs), tapered);
      break;
    case Type::Cylinder1Shape:
      each(as<UsdPhysicsCylinder1ShapeDesc>(descs), tapered);
      break;
    case Type::ConeShape:
      each(as<UsdPhysicsConeShapeDesc>(descs), tapered);
      break;
    case Type::PlaneShape:
      each(as<UsdPhysicsPlaneShapeDesc>(descs),
           [&](const auto &desc) { shape(desc).axis = desc.axis; });
      break;
    case Type::MeshShape:
      each(as<UsdPhysicsMeshShapeDesc>(descs), [&](const auto &desc) {
        shape(desc).approximation = desc.GetApproximation();
      });
      break;
    case Type::SpherePointsShape:
    case Type::CustomShape:
      _unread["collider of points or a kind of its own"] +=
          static_cast<int>(count);
      break;
    case Type::FixedJoint:
      each(as<UsdPhysicsFixedJointDesc>(descs), joint);
      break;
    case Type::RevoluteJoint:
      each(as<UsdPhysicsRevoluteJointDesc>(descs), [&](const auto &desc) {
        if (Joint *made = joint(desc))
          made->ways.push_back(
              {true, axisOf(desc.axis), desc.limit, desc.drive});
      });
      break;
    case Type::PrismaticJoint:
      each(as<UsdPhysicsPrismaticJointDesc>(descs), [&](const auto &desc) {
        if (Joint *made = joint(desc))
          made->ways.push_back(
              {false, axisOf(desc.axis), desc.limit, desc.drive});
      });
      break;
    case Type::SphericalJoint:
      each(as<UsdPhysicsSphericalJointDesc>(descs), [&](const auto &desc) {
        if (Joint *made = joint(desc))
          made->ball = true;
        if (desc.limit.enabled)
          ++_unread["cone limit of a SphericalJoint"];
      });
      break;
    case Type::D6Joint:
      each(as<UsdPhysicsD6JointDesc>(descs), [&](const auto &desc) {
        if (Joint *made = joint(desc); made && !takeWays(desc, *made))
          _joints.pop_back();
      });
      break;
    case Type::DistanceJoint:
      _unread["DistanceJoint"] += static_cast<int>(count);
      break;
    case Type::CustomJoint:
      _unread["joint of a kind of its own"] += static_cast<int>(count);
      break;
    default:
      break;
    }
  }

  // A joint that is what its limits leave of six ways to move. False when they
  // leave all of them.
  bool takeWays(const UsdPhysicsD6JointDesc &desc, Joint &joint) {
    using Dof = UsdPhysicsJointDOF;
    constexpr Dof kAll[] = {Dof::TransX, Dof::TransY, Dof::TransZ,
                            Dof::RotX,   Dof::RotY,   Dof::RotZ};
    int slides = 0;
    bool limited = false;
    for (int i = 0; i < 6; ++i) {
      Joint::Way way;
      way.turns = i >= 3;
      way.axis[i % 3] = 1.0;
      bool locked = false;
      for (const auto &[dof, limit] : desc.jointLimits)
        if (dof == kAll[i] && limit.enabled) {
          way.limit = limit;
          locked = limit.lower >= limit.upper;
        }
      if (locked)
        continue;
      for (const auto &[dof, drive] : desc.jointDrives)
        if (dof == kAll[i])
          way.drive = drive;
      slides += way.turns ? 0 : 1;
      limited |= way.limit.enabled || way.drive.enabled;
      joint.ways.push_back(way);
    }
    for (const auto &[dof, limit] : desc.jointLimits)
      if (dof == Dof::Distance)
        ++_unread["distance limit of a joint"];
    if (joint.ways.size() == 6)
      return false;
    if (slides == 0 && joint.ways.size() == 3 && !limited) {
      joint.ways.clear();
      joint.ball = true;
    }
    return true;
  }

  // Not what an instancer puts about, which is not there itself.
  bool isPlaced(const SdfPath &path) {
    for (UsdPrim prim = _source.stage->GetPrimAtPath(path);
         prim && !prim.IsPseudoRoot(); prim = prim.GetParent())
      if (prim.IsA<UsdGeomPointInstancer>()) {
        ++_unread["physics of a PointInstancer"];
        return false;
      }
    return true;
  }

  Eigen::Matrix4d worldOf(const UsdPrim &prim) {
    return prim ? _frame.transform(_transforms.GetLocalToWorldTransform(prim))
                : Eigen::Matrix4d(Eigen::Matrix4d::Identity());
  }
  Eigen::Isometry3d rigidOf(const UsdPrim &prim) {
    Ph3dPose pose;
    ph3dPose(worldOf(prim), pose);
    Eigen::Isometry3d rigid = Eigen::Isometry3d::Identity();
    rigid.translate(Eigen::Vector3d(pose.position.toEigen().cast<double>()));
    rigid.rotate(pose.rotation.toEigen().cast<double>().normalized());
    return rigid;
  }
  Eigen::Vector3d wayOf(const GfVec3d &v) const {
    return _frame.way(GfVec3f(v)).toEigen().cast<double>();
  }

  void addScene() {
    if (_scenes.empty())
      return;
    if (_scenes.size() > 1)
      _unread["PhysicsScene beside the first"] +=
          static_cast<int>(_scenes.size()) - 1;
    const UsdPhysicsSceneDesc &scene = _scenes.front();
    GfVec3f way = scene.gravityDirection;
    if (way.GetLengthSq() < 1.0e-12f)
      way = -GfVec3f(UsdGeomGetStageUpAxis(_source.stage) == UsdGeomTokens->z
                         ? GfVec3f::ZAxis()
                         : GfVec3f::YAxis());
    const float strength = scene.gravityMagnitude;
    const bool said = std::isfinite(strength) && strength >= 0.0f;
    _out.physics.gravity =
        _frame.way(way.GetNormalized()) *
        (said ? strength * static_cast<float>(_frame.scale()) : 9.80665f);
  }

  void addBody(const UsdPhysicsRigidBodyDesc &desc) {
    const UsdPrim prim = _source.stage->GetPrimAtPath(desc.primPath);
    Physics::Body body;
    body.node = _source.nodeOf(prim);
    body.motion = !desc.rigidBodyEnabled ? PhPhysicsBodyMotion::Static
                  : desc.kinematicBody   ? PhPhysicsBodyMotion::Kinematic
                                         : PhPhysicsBodyMotion::Dynamic;
    body.linearVelocity = _frame.place(desc.linearVelocity);
    body.angularVelocity =
        _frame.way(desc.angularVelocity) * static_cast<float>(kDegree);
    body.startAsleep = desc.startsAsleep;
    if (body.motion == PhPhysicsBodyMotion::Dynamic)
      weigh(prim, body);
    _bodyAt[desc.primPath] = static_cast<int>(_out.physics.bodies.size());
    _out.physics.bodies.push_back(std::move(body));
  }

  void weigh(const UsdPrim &prim, Physics::Body &body) {
    GfVec3f diagonal(0.0f);
    GfVec3f center(0.0f);
    GfQuatf axes(1.0f);
    const float mass = UsdPhysicsRigidBodyAPI(prim).ComputeMassProperties(
        &diagonal, &center, &axes,
        [&](const UsdPrim &part) { return massOf(part, prim); });
    if (std::isfinite(mass) && mass > 0.0f)
      body.mass = static_cast<float>(mass * _kilograms);
    // Not every backend works it out from the colliders. Without any, and
    // without a word of the file's, there is nothing to go by.
    const UsdPhysicsMassAPI said(prim);
    const auto authored = [&](const UsdAttribute &attribute) {
      return attribute && attribute.HasAuthoredValue();
    };
    const bool isSaid = prim.HasAPI<UsdPhysicsMassAPI>() &&
                        (authored(said.GetCenterOfMassAttr()) ||
                         authored(said.GetDiagonalInertiaAttr()));
    if (!isSaid && std::ranges::none_of(_shapes, [&](const auto &each) {
          return each.second.enabled && each.second.body == prim.GetPath() &&
                 each.second.type != Type::PlaneShape;
        }))
      return;
    const float unit =
        static_cast<float>(_kilograms * _frame.scale() * _frame.scale());
    body.centerOfMass = _frame.place(center);
    const PhVector3f turned = _frame.way(diagonal);
    body.inertiaDiagonal =
        PhVector3f(std::abs(turned.x()), std::abs(turned.y()),
                   std::abs(turned.z())) *
        unit;
    Ph3dPose pose;
    ph3dPose(_frame.transform(GfMatrix4d().SetRotate(axes)), pose);
    body.inertiaRotation = pose.rotation;
  }

  // In the stage's units and axes, as ComputeMassProperties wants it.
  UsdPhysicsRigidBodyAPI::MassInformation massOf(const UsdPrim &part,
                                                 const UsdPrim &body) {
    UsdPhysicsRigidBodyAPI::MassInformation out;
    out.volume = 0.0f;
    out.inertia.SetZero();
    out.centerOfMass = GfVec3f(0.0f);
    out.localPos = GfVec3f(0.0f);
    out.localRot = GfQuatf(1.0f);
    const auto found = _shapes.find(part.GetPath());
    if (found == _shapes.end())
      return out;
    const Shape &shape = found->second;
    const GfMatrix4d world = _transforms.GetLocalToWorldTransform(part);
    const GfMatrix4d rigid = world.RemoveScaleShear();

    Solid solid;
    constexpr double kPi = std::numbers::pi;
    const double r = shape.radius;
    const double h = 2.0 * shape.halfHeight;
    switch (shape.type) {
    case Type::SphereShape:
      solid.volume = 4.0 / 3.0 * kPi * r * r * r;
      solid.inertia = 0.4 * solid.volume * r * r * Eigen::Matrix3d::Identity();
      break;
    case Type::CubeShape: {
      const Eigen::Vector3d half(shape.half[0], shape.half[1], shape.half[2]);
      solid.volume = 8.0 * half.prod();
      solid.inertia = boxInertia(solid.volume, half);
      break;
    }
    case Type::CylinderShape:
      solid.volume = kPi * r * r * h;
      solid.inertia =
          roundInertia(axisOf(shape.axis), 0.5 * solid.volume * r * r,
                       solid.volume * (3.0 * r * r + h * h) / 12.0);
      break;
    case Type::CapsuleShape: {
      const double tube = kPi * r * r * h;
      const double ends = 4.0 / 3.0 * kPi * r * r * r;
      solid.volume = tube + ends;
      solid.inertia = roundInertia(
          axisOf(shape.axis), 0.5 * tube * r * r + 0.4 * ends * r * r,
          tube * (3.0 * r * r + h * h) / 12.0 +
              ends * (0.4 * r * r + 0.375 * r * h + 0.25 * h * h));
      break;
    }
    case Type::PlaneShape:
      return out;
    default: {
      const int primitive = _source.meshOf(part);
      if (primitive < 0)
        return out;
      const GfMatrix4d by = world * rigid.GetInverse();
      Eigen::Matrix3d scale;
      for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
          scale(row, column) = by[column][row];
      solid = solidOf(_out.primitives[primitive].mesh, scale);
    }
    }

    out.volume = static_cast<float>(solid.volume);
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 3; ++column)
        out.inertia[row][column] =
            static_cast<float>(solid.inertia(row, column));
    out.centerOfMass =
        GfVec3f(GfVec3d(solid.center.x(), solid.center.y(), solid.center.z()));
    const GfMatrix4d local = rigid * _transforms.GetLocalToWorldTransform(body)
                                         .RemoveScaleShear()
                                         .GetInverse();
    out.localPos = GfVec3f(local.ExtractTranslation());
    out.localRot = GfQuatf(local.ExtractRotationQuat());
    return out;
  }

  // The body a prim is or is part of; one that never moves for what stands
  // about without one.
  int bodyOf(const Shape &shape) {
    const auto found = _bodyAt.find(shape.body);
    if (!shape.body.IsEmpty() && found != _bodyAt.end())
      return found->second;
    return standing(shape.path,
                    _source.nodeOf(_source.stage->GetPrimAtPath(shape.path)));
  }

  int standing(const SdfPath &path, int node) {
    const auto [at, made] =
        _bodyAt.emplace(path, static_cast<int>(_out.physics.bodies.size()));
    if (made) {
      Physics::Body body;
      body.node = node;
      body.motion = PhPhysicsBodyMotion::Static;
      _out.physics.bodies.push_back(std::move(body));
    }
    return at->second;
  }

  // What a joint to no body at all holds on to.
  int ground() {
    const SdfPath root = SdfPath::AbsoluteRootPath();
    if (const auto found = _bodyAt.find(root); found != _bodyAt.end())
      return found->second;
    Ph3dDecodeNode node;
    node.name = "World";
    _out.nodes.push_back(std::move(node));
    return standing(root, static_cast<int>(_out.nodes.size()) - 1);
  }

  void addCollider(const Shape &shape) {
    const UsdPrim prim = _source.stage->GetPrimAtPath(shape.path);
    const int body = bodyOf(shape);
    const SdfPath bodyPath =
        _out.physics.bodies[body].motion == PhPhysicsBodyMotion::Static &&
                !_bodies.contains(shape.body)
            ? shape.path
            : shape.body;
    const UsdPrim bodyPrim = _source.stage->GetPrimAtPath(bodyPath);

    Physics::Collider collider;
    Eigen::Matrix3d inside = Eigen::Matrix3d::Identity();
    std::optional<Physics::Shape> made = shapeOf(shape, prim, inside);
    if (!made)
      return;
    Eigen::Matrix4d local =
        rigidOf(bodyPrim).inverse().matrix() * worldOf(prim);
    Ph3dPose pose;
    ph3dPose(local, pose);
    const auto isOne = [](const PhVector3f &scale) {
      return (scale.toEigen() - Eigen::Vector3f::Ones()).norm() < 1.0e-4f;
    };
    Ph3dPose whole;
    ph3dPose(worldOf(bodyPrim), whole);
    if (isOne(pose.scale) && isOne(whole.scale)) {
      // Where its own node is, so that the two are moved as one.
      collider.node = _source.nodeOf(prim);
      local = Eigen::Matrix4d::Identity();
      pose = Ph3dPose();
    } else {
      collider.node = _out.physics.bodies[body].node;
    }
    collider.position = pose.position;
    collider.rotation = PhQuaternionf(Eigen::Quaternionf(
        pose.rotation.toEigen() * Eigen::Quaternionf(inside.cast<float>())));
    if (made->primitive >= 0) {
      // From the prim's frame to its own, which is turned alone.
      const Eigen::Matrix3d size = pose.rotation.toEigen()
                                       .cast<double>()
                                       .toRotationMatrix()
                                       .transpose() *
                                   local.topLeftCorner<3, 3>();
      if (!size.isIdentity(1.0e-5))
        resize(*made, size, prim);
    }

    collider.shape = static_cast<int>(_out.physics.shapes.size());
    _out.physics.shapes.push_back(*made);
    if (!shape.materials.empty())
      collider.surface = surfaceOf(shape.materials.front());
    if (shape.materials.size() > 1)
      ++_unread["collider with several materials"];
    addGroups(shape, collider);
    _out.physics.colliders.push_back(std::move(collider));
  }

  // A mesh of its own for a shape that is not as large as what is drawn.
  void resize(Physics::Shape &shape, const Eigen::Matrix3d &size,
              const UsdPrim &prim) {
    Ph3dDecodePrimitive own;
    const Ph3dDecodeMesh &from = _out.primitives[shape.primitive].mesh;
    own.mesh.name = prim.GetName().GetString() + " collider";
    own.mesh.vertices = from.vertices;
    own.mesh.indices = from.indices;
    own.key = phUsdKey(prim.GetPath()) + ".collider";
    // The vertices are in the stage's space still, and `size` is out of it.
    Eigen::Matrix3d out;
    for (int axis = 0; axis < 3; ++axis) {
      GfVec3f unit(0.0f);
      unit[axis] = 1.0f;
      out.col(axis) = _frame.way(unit).toEigen().cast<double>();
    }
    const Eigen::Matrix3f by = (out.transpose() * size * out).cast<float>();
    const Eigen::Matrix3f facing =
        std::abs(by.determinant()) > 1.0e-12f
            ? Eigen::Matrix3f(by.inverse().transpose())
            : Eigen::Matrix3f::Identity();
    for (Ph3dDecodeVertex &vertex : own.mesh.vertices) {
      vertex.position =
          PhVector3f(Eigen::Vector3f(by * vertex.position.toEigen()));
      vertex.normal = PhVector3f(
          Eigen::Vector3f((facing * vertex.normal.toEigen()).normalized()));
    }
    if (by.determinant() < 0.0f)
      for (size_t i = 0; i + 2 < own.mesh.indices.size(); i += 3)
        std::swap(own.mesh.indices[i + 1], own.mesh.indices[i + 2]);
    shape.primitive = static_cast<int>(_out.primitives.size());
    _out.primitives.push_back(std::move(own));
  }

  // The engine's shape for one; `inside` is what turns it at its prim.
  std::optional<Physics::Shape> shapeOf(const Shape &shape, const UsdPrim &prim,
                                        Eigen::Matrix3d &inside) {
    const double unit = _frame.scale();
    Physics::Shape out;
    out.name = prim.GetName().GetString();
    out.key = phUsdKey(shape.path);
    const auto along = [&] {
      inside = Eigen::Quaterniond::FromTwoVectors(Eigen::Vector3d::UnitY(),
                                                  wayOf(axisOf(shape.axis)))
                   .toRotationMatrix();
    };
    const auto meshAs =
        [&](PhCollisionShapeType type) -> std::optional<Physics::Shape> {
      out.type = type;
      out.primitive = _source.meshOf(prim);
      return out.primitive < 0 ? std::nullopt : std::optional(out);
    };
    switch (shape.type) {
    case Type::SphereShape:
      out.type = PhCollisionShapeType::Sphere;
      out.radius = static_cast<float>(shape.radius * unit);
      return out;
    case Type::CubeShape: {
      out.type = PhCollisionShapeType::Box;
      const PhVector3f half = _frame.place(shape.half);
      out.halfExtents = PhVector3f(std::abs(half.x()), std::abs(half.y()),
                                   std::abs(half.z()));
      return out;
    }
    case Type::CapsuleShape:
    case Type::CylinderShape: {
      const bool capsule = shape.type == Type::CapsuleShape;
      out.type = capsule ? PhCollisionShapeType::Capsule
                         : PhCollisionShapeType::Cylinder;
      out.radius = static_cast<float>(shape.radius * unit);
      // The engine's height is from end to end.
      out.height = static_cast<float>(
          2.0 * (shape.halfHeight + (capsule ? shape.radius : 0.0)) * unit);
      along();
      return out;
    }
    case Type::PlaneShape:
      out.type = PhCollisionShapeType::Plane;
      along();
      return out;
    case Type::MeshShape:
      break;
    default:
      return meshAs(PhCollisionShapeType::ConvexHull);
    }

    const TfToken &how = shape.approximation;
    if (how == UsdPhysicsTokens->convexHull)
      return meshAs(PhCollisionShapeType::ConvexHull);
    if (how == UsdPhysicsTokens->convexDecomposition) {
      ++_unread["convexDecomposition, taken as one hull or as it is"];
      const auto body = _bodies.find(shape.body);
      return meshAs(body != _bodies.end() && !body->second.kinematicBody
                        ? PhCollisionShapeType::ConvexHull
                        : PhCollisionShapeType::TriangleMesh);
    }
    if (how == UsdPhysicsTokens->boundingCube ||
        how == UsdPhysicsTokens->boundingSphere) {
      // The faces' own hull stands for a box that is not about the middle.
      const auto hull = meshAs(PhCollisionShapeType::ConvexHull);
      if (!hull)
        return hull;
      return bounding(*hull, how == UsdPhysicsTokens->boundingSphere, prim);
    }
    return meshAs(PhCollisionShapeType::TriangleMesh);
  }

  // A mesh's box or ball, as a hull of its own: the engine's shapes are about
  // their middle, and a mesh is where it is.
  Physics::Shape bounding(Physics::Shape shape, bool ball,
                          const UsdPrim &prim) {
    const std::vector<Ph3dDecodeVertex> &vertices =
        _out.primitives[shape.primitive].mesh.vertices;
    Eigen::Vector3f low = Eigen::Vector3f::Constant(FLT_MAX);
    Eigen::Vector3f high = -low;
    for (const Ph3dDecodeVertex &vertex : vertices) {
      low = low.cwiseMin(vertex.position.toEigen());
      high = high.cwiseMax(vertex.position.toEigen());
    }
    const Eigen::Vector3f middle = 0.5f * (low + high);
    float radius = 0.0f;
    for (const Ph3dDecodeVertex &vertex : vertices)
      radius = std::max(radius, (vertex.position.toEigen() - middle).norm());

    Ph3dDecodePrimitive around;
    around.mesh.name = prim.GetName().GetString() + " bounds";
    around.key = phUsdKey(prim.GetPath()) + ".bounds";
    // Columns by rows, whose ends are drawn to a point on a ball.
    const int columns = ball ? 16 : 4;
    const int rows = ball ? 9 : 2;
    for (int row = 0; row < rows; ++row)
      for (int column = 0; column < columns; ++column) {
        Eigen::Vector3f at;
        if (ball) {
          const float down = std::numbers::pi_v<float> * row / (rows - 1);
          const float round =
              2.0f * std::numbers::pi_v<float> * column / columns;
          at = middle +
               radius * Eigen::Vector3f(std::sin(down) * std::cos(round),
                                        std::cos(down),
                                        -std::sin(down) * std::sin(round));
        } else {
          at = Eigen::Vector3f(column == 1 || column == 2 ? high.x() : low.x(),
                               row == 0 ? high.y() : low.y(),
                               column < 2 ? high.z() : low.z());
        }
        Ph3dDecodeVertex vertex;
        vertex.position = PhVector3f(at);
        vertex.normal = PhVector3f(Eigen::Vector3f((at - middle).normalized()));
        around.mesh.vertices.push_back(vertex);
      }
    const auto face = [&](int a, int b, int c) {
      for (const int i : {a, b, c})
        around.mesh.indices.push_back(static_cast<uint32_t>(i));
    };
    for (int row = 0; row + 1 < rows; ++row)
      for (int column = 0; column < columns; ++column) {
        const int next = (column + 1) % columns;
        const int above = row * columns;
        const int below = above + columns;
        face(above + column, below + column, below + next);
        face(above + column, below + next, above + next);
      }
    if (!ball) {
      face(0, 1, 2);
      face(0, 2, 3);
      face(4, 6, 5);
      face(4, 7, 6);
    }
    shape.primitive = static_cast<int>(_out.primitives.size());
    _out.primitives.push_back(std::move(around));
    return shape;
  }

  int surfaceOf(const SdfPath &path) {
    const auto found = _materials.find(path);
    if (found == _materials.end())
      return -1;
    const auto [at, made] = _surfaceAt.emplace(
        path, static_cast<int>(_out.physics.surfaces.size()));
    if (made) {
      const UsdPhysicsRigidBodyMaterialDesc &desc = found->second;
      Physics::Surface surface;
      surface.name = path.GetName();
      surface.key = phUsdKey(path);
      // The engine has one friction, of what slides.
      surface.friction = desc.dynamicFriction;
      surface.restitution = desc.restitution;
      if (desc.density > 0.0f)
        surface.density = static_cast<float>(desc.density * _kilograms /
                                             std::pow(_frame.scale(), 3.0));
      _out.physics.surfaces.push_back(std::move(surface));
    }
    return at->second;
  }

  void nameGroups() {
    std::ranges::sort(_groups, {}, &UsdPhysicsCollisionGroupDesc::primPath);
    if (_groups.size() > kMostGroups) {
      _unread["CollisionGroup beyond the first " +
              std::to_string(kMostGroups)] +=
          static_cast<int>(_groups.size() - kMostGroups);
      _groups.resize(kMostGroups);
    }
    for (const UsdPhysicsCollisionGroupDesc &group : _groups)
      if (!group.mergeGroupName.empty())
        ++_unread["CollisionGroup to be merged"];
  }

  void addGroups(const Shape &shape, Physics::Collider &collider) const {
    if (shape.groups.empty() || _groups.empty())
      return;
    const auto keepsOff = [](const UsdPhysicsCollisionGroupDesc &group,
                             const SdfPath &other) {
      const bool named =
          std::ranges::count(group.GetFilteredGroups(), other) > 0;
      return named != group.invertFilteredGroups;
    };
    uint32_t layer = 0;
    for (size_t i = 0; i < _groups.size(); ++i) {
      if (!std::ranges::count(shape.groups, _groups[i].primPath))
        continue;
      layer |= 2u << i;
      for (size_t other = 0; other < _groups.size(); ++other)
        if (keepsOff(_groups[i], _groups[other].primPath) ||
            keepsOff(_groups[other], _groups[i].primPath))
          collider.mask &= ~(2u << other);
    }
    if (layer != 0)
      collider.layer = layer;
  }

  // Pairs that never meet. The engine says it of bodies.
  void addPasses() {
    const auto bodyAt = [&](const SdfPath &path) {
      const auto shape = _shapes.find(path);
      const auto body =
          _bodyAt.find(shape != _shapes.end() && !shape->second.body.IsEmpty()
                           ? shape->second.body
                           : path);
      return body == _bodyAt.end() ? -1 : body->second;
    };
    std::set<std::pair<int, int>> pairs;
    const auto pass = [&](const SdfPath &path, const SdfPathVector &others) {
      const int body = bodyAt(path);
      for (const SdfPath &other : others)
        if (const int to = bodyAt(other); body >= 0 && to >= 0 && to != body &&
                                          !pairs.contains({to, body}) &&
                                          pairs.insert({body, to}).second)
          _out.physics.bodies[body].passes.push_back(to);
    };
    for (const auto &[path, desc] : _bodies)
      pass(path, desc.GetFilteredCollisions());
    for (const auto &[path, shape] : _shapes)
      pass(path, shape.passes);
    const auto ground = _bodyAt.find(SdfPath::AbsoluteRootPath());
    for (const auto &[body, to] : _joined)
      if ((ground == _bodyAt.end() || ground->second != to) &&
          !pairs.contains({to, body}) && pairs.insert({body, to}).second)
        _out.physics.bodies[body].passes.push_back(to);
  }

  // One end of a joint: where it is and how it is turned, in the stage.
  struct End {
    GfVec3d place{0.0};
    GfRotation turn{GfVec3d::XAxis(), 0.0};
  };
  End endOf(const SdfPath &path, const GfVec3f &place, const GfQuatf &turn) {
    End end;
    end.place = GfVec3d(place);
    end.turn = GfRotation(GfQuatd(turn));
    if (const UsdPrim prim =
            path.IsEmpty() ? UsdPrim() : _source.stage->GetPrimAtPath(path)) {
      const GfMatrix4d world = _transforms.GetLocalToWorldTransform(prim);
      end.place = world.Transform(end.place);
      end.turn = end.turn * world.RemoveScaleShear().ExtractRotation();
    }
    return end;
  }

  void addJoint(const Joint &joint) {
    const UsdPhysicsJointDesc &desc = joint.desc;
    const auto movesAt = [&](const SdfPath &path) {
      const auto found = _bodyAt.find(path);
      return !path.IsEmpty() && found != _bodyAt.end() &&
             _out.physics.bodies[found->second].motion ==
                 PhPhysicsBodyMotion::Dynamic;
    };
    // The one that is held is the second, unless only the first can move.
    const bool turned = !movesAt(desc.body1);
    const SdfPath held = turned ? desc.body0 : desc.body1;
    const SdfPath other = turned ? desc.body1 : desc.body0;
    const SdfPath otherPart = turned ? desc.rel1 : desc.rel0;
    if (!movesAt(held))
      return;
    const int body = _bodyAt.at(held);
    int to = -1;
    for (const SdfPath &path : {other, otherPart})
      if (const auto found = _bodyAt.find(path);
          to < 0 && !path.IsEmpty() && found != _bodyAt.end())
        to = found->second;
    if (to < 0)
      to = ground();
    if (to == body)
      return;
    // In the engine too what a joint holds passes the other, but for one that
    // never moves.
    const bool stands =
        _out.physics.bodies[to].motion == PhPhysicsBodyMotion::Static;
    if (stands && !desc.collisionEnabled)
      _joined.emplace_back(body, to);
    else if (!stands && desc.collisionEnabled)
      ++_unread["joint whose parts collide"];

    // As the file has them, in the prims they name.
    const UsdPhysicsJoint said(_source.stage->GetPrimAtPath(desc.primPath));
    GfVec3f place0(0.0f);
    GfVec3f place1(0.0f);
    GfQuatf turn0(1.0f);
    GfQuatf turn1(1.0f);
    said.GetLocalPos0Attr().Get(&place0, _source.time);
    said.GetLocalPos1Attr().Get(&place1, _source.time);
    said.GetLocalRot0Attr().Get(&turn0, _source.time);
    said.GetLocalRot1Attr().Get(&turn1, _source.time);
    const End first = endOf(desc.rel0, place0, turn0);
    const End second = endOf(desc.rel1, place1, turn1);
    const End &own = turned ? first : second;

    const Eigen::Isometry3d frame =
        rigidOf(_source.stage->GetPrimAtPath(held)).inverse();
    Physics::Joint out;
    out.name = desc.primPath.GetName();
    out.body = body;
    out.to = to;
    out.anchor = PhVector3f(Eigen::Vector3f(
        (frame * Eigen::Vector3d(
                     _frame.place(GfVec3f(own.place)).toEigen().cast<double>()))
            .cast<float>()));
    const auto most = [&](float value, double unit) {
      return value > 0.0f && value < FLT_MAX
                 ? static_cast<float>(value * unit * _kilograms)
                 : 0.0f;
    };
    out.breakForce = most(desc.breakForce, _frame.scale());
    out.breakTorque = most(desc.breakTorque, _frame.scale() * _frame.scale());
    if (joint.ball || joint.ways.empty()) {
      out.type =
          joint.ball ? PhPhysicsJointType::Ball : PhPhysicsJointType::Fixed;
      _out.physics.joints.push_back(std::move(out));
      return;
    }
    for (const Joint::Way &way : joint.ways) {
      Physics::Joint one = out;
      one.type =
          way.turns ? PhPhysicsJointType::Hinge : PhPhysicsJointType::Slider;
      if (joint.ways.size() > 1)
        one.name += way.turns ? " turn" : " slide";
      const Eigen::Vector3d axis =
          frame.linear() * wayOf(own.turn.TransformDir(way.axis));
      one.axis = PhVector3f(
          Eigen::Vector3f((turned ? -axis : axis).normalized().cast<float>()));
      const double unit = way.turns ? kDegree : _frame.scale();
      // Backends count from where the bodies stand.
      double stands = way.turns ? turnBetween(first, second, way.axis)
                                : GfDot(second.place - first.place,
                                        first.turn.TransformDir(way.axis)) *
                                      unit;
      if (std::abs(stands) < 1.0e-6)
        stands = 0.0;
      if (way.limit.enabled) {
        const auto limit = [&](float value) {
          return std::isfinite(value) && std::abs(value) < FLT_MAX
                     ? static_cast<float>(value * unit - stands)
                     : std::copysign(kFar, value);
        };
        one.lowerLimit = limit(way.limit.lower);
        one.upperLimit = limit(way.limit.upper);
        // The same twice is none in the engine, and here no way to move.
        if (one.lowerLimit >= one.upperLimit)
          one.type = PhPhysicsJointType::Fixed;
      }
      if (way.drive.enabled)
        one.drive = driveOf(way);
      if (one.drive && one.drive->stiffness > 0.0f)
        one.drive->target -= static_cast<float>(stands);
      _out.physics.joints.push_back(std::move(one));
    }
  }

  // How far the second end is turned from the first, about their axis.
  static double turnBetween(const End &first, const End &second,
                            const GfVec3d &axis) {
    const GfQuatd turn =
        (second.turn * first.turn.GetInverse()).GetQuat().GetNormalized();
    const double angle =
        2.0 * std::atan2(GfDot(turn.GetImaginary(), axis), turn.GetReal());
    return std::remainder(angle, 2.0 * std::numbers::pi);
  }

  std::optional<Physics::Drive> driveOf(const Joint::Way &way) {
    const UsdPhysicsJointDrive &drive = way.drive;
    if (drive.acceleration) {
      ++_unread["drive that says an acceleration"];
      return std::nullopt;
    }
    if (drive.stiffness <= 0.0f && drive.damping <= 0.0f)
      return std::nullopt;
    const double metre = _frame.scale();
    const double motion = way.turns ? kDegree : metre;
    const double force = _kilograms * metre * (way.turns ? metre : 1.0);
    Physics::Drive out;
    out.stiffness = static_cast<float>(drive.stiffness * force / motion);
    out.damping = static_cast<float>(drive.damping * force / motion);
    out.target = static_cast<float>(
        (out.stiffness > 0.0f ? drive.targetPosition : drive.targetVelocity) *
        motion);
    if (out.stiffness > 0.0f && drive.targetVelocity != 0.0f)
      ++_unread["drive to a place and at a speed"];
    if (std::isfinite(drive.forceLimit) && drive.forceLimit < FLT_MAX)
      out.maxForce = static_cast<float>(drive.forceLimit * force);
    return out;
  }

  const PhUsdPhysicsSource &_source;
  PhUsdFrame _frame;
  Ph3dDecodeResult &_out;
  std::map<std::string, int> &_unread;
  UsdGeomXformCache _transforms;
  double _kilograms;

  std::vector<UsdPhysicsSceneDesc> _scenes;
  std::map<SdfPath, UsdPhysicsRigidBodyDesc> _bodies;
  std::map<SdfPath, Shape> _shapes;
  std::map<SdfPath, UsdPhysicsRigidBodyMaterialDesc> _materials;
  std::vector<UsdPhysicsCollisionGroupDesc> _groups;
  std::vector<Joint> _joints;

  std::map<SdfPath, int> _bodyAt; // in the result
  std::map<SdfPath, int> _surfaceAt;
  std::vector<std::pair<int, int>> _joined; // bodies that a joint keeps apart
};

} // namespace

void phUsdReadPhysics(const PhUsdPhysicsSource &source, Ph3dDecodeResult &out,
                      std::map<std::string, int> &unread) {
  PhysicsReader(source, out, unread).read();
}

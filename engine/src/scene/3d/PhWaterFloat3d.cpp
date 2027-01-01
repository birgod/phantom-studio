#include "scene/3d/PhWaterFloat3d.hpp"

#include "core/PhMesh3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhWaterSurfaceComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <Eigen/Geometry>

namespace {

// Scenes run on threads of their own.
struct Roll {
  std::mutex mutex;
  std::vector<std::pair<const PhScene *, const PhWaterSurfaceComponent3d *>>
      waters;
};
Roll &roll() {
  static Roll roll;
  return roll;
}

// A water surface as something meets it: where it lies just now.
class Water {
public:
  explicit Water(const PhWaterSurfaceComponent3d &water)
      : _water(water), _waves(water.playback().waves()),
        _seconds(water.playback().position()),
        _half(water.ripples().size.toEigen() * 0.5f),
        _depth(water.waves().depth) {
    const Eigen::Matrix4f world = water.node()->worldMatrix().toEigen();
    _toWater = world.inverse();
    _up = world.col(1).head<3>();
    _metre = _up.norm();
    _isThere = _toWater.allFinite() && _metre > 1e-6f;
    _up /= std::max(_metre, 1e-6f);
    _high = _waves.isAny() ? _waves.mostHeight() : 0.0f;
  }

  bool isThere() const { return _isThere; }
  const PhWaterSurfaceComponent3d &of() const { return _water; }
  const Eigen::Vector3f &up() const { return _up; }

  // Where a place of the world is in it.
  Eigen::Vector3f at(const Eigen::Vector3f &place) const {
    return (_toWater * place.homogeneous()).head<3>();
  }
  // Whether something so large there may be in it.
  bool mayHold(const Eigen::Vector3f &in, float reach) const {
    reach /= _metre;
    return std::abs(in.x()) <= _half.x() && std::abs(in.z()) <= _half.y() &&
           in.y() - reach < _high && in.y() + reach > -_high - _depth;
  }
  float levelAt(const Eigen::Vector3f &in, double later = 0.0) const {
    return _high > 0.0f ? _waves.heightAt({in.x(), in.z()}, _seconds + later)
                        : 0.0f;
  }
  // How much is under of what is there, `reach` metres above and below it.
  float under(const Eigen::Vector3f &in, float level, float reach) const {
    if (in.y() < -_depth)
      return 0.0f;
    return std::clamp(0.5f - 0.5f * (in.y() - level) * _metre / reach, 0.0f,
                      1.0f);
  }
  // How fast it rises there, in metres of the world.
  Eigen::Vector3f rises(const Eigen::Vector3f &in, float level) const {
    if (!(_high > 0.0f) || !_water.isPlaying())
      return Eigen::Vector3f::Zero();
    constexpr double kMoment = 1.0 / 60.0;
    const float later = levelAt(in, kMoment);
    return _up *
           ((later - level) * _metre * float(_water.playbackRate() / kMoment));
  }

private:
  const PhWaterSurfaceComponent3d &_water;
  const PhWaterWaves &_waves;
  double _seconds;
  Eigen::Vector2f _half;
  float _depth;
  Eigen::Matrix4f _toWater;
  Eigen::Vector3f _up;
  float _metre = 1.0f;
  float _high = 0.0f;
  bool _isThere = false;
};

// Round the colliders of a body, in its own frame.
struct Box {
  Eigen::AlignedBox3f box;
  uint32_t layers = 0;
  bool isRound = true; // one ball: it has no side to lie on
};

Eigen::AlignedBox3f boxOf(const PhCollisionShapeDesc &shape) {
  Eigen::Vector3f half = shape.halfExtents.toEigen();
  switch (shape.type) {
  case PhCollisionShapeType::Sphere:
    half.setConstant(shape.radius);
    break;
  case PhCollisionShapeType::Capsule:
  case PhCollisionShapeType::Cylinder:
    half = {shape.radius, shape.height * 0.5f, shape.radius};
    break;
  case PhCollisionShapeType::ConvexHull:
  case PhCollisionShapeType::TriangleMesh:
    if (shape.mesh)
      if (const PhAABB &bounds = shape.mesh->localBounds(); bounds.isValid())
        return {bounds.min.toEigen(), bounds.max.toEigen()};
    break;
  case PhCollisionShapeType::Plane:
  case PhCollisionShapeType::HeightField:
    return {};
  default:
    break;
  }
  return {-half, half};
}

using Boxes = std::unordered_map<std::string_view, Box>;

Boxes boxesOf(const PhPhysicsSceneSnapshot &told) {
  std::unordered_map<std::string_view, const PhCollisionShapeDesc *> shapes;
  for (const PhCollisionShapeDesc &shape : told.shapes)
    shapes.emplace(shape.shapeId, &shape);
  Boxes boxes;
  for (const PhPhysicsColliderDesc &collider : told.colliders) {
    if (collider.trigger || collider.bodyId.empty())
      continue;
    const auto shape = shapes.find(collider.shapeId);
    if (shape == shapes.end())
      continue;
    const Eigen::AlignedBox3f one = boxOf(*shape->second);
    if (one.isEmpty())
      continue;
    Box &box = boxes[collider.bodyId];
    box.isRound = box.isRound && box.box.isEmpty() &&
                  shape->second->type == PhCollisionShapeType::Sphere;
    box.layers |= collider.layer;
    const Eigen::Quaternionf turn =
        collider.localTransform.rotation().toEigen();
    const Eigen::Vector3f at = collider.localTransform.position().toEigen();
    for (int i = 0; i < 8; ++i)
      box.box.extend(
          turn * one.corner(static_cast<Eigen::AlignedBox3f::CornerType>(i)) +
          at);
  }
  return boxes;
}

void add(PhPhysicsPull &pull, const Eigen::Vector3f &push, float grip,
         const Eigen::Vector3f &with) {
  pull.push = PhVector3f(pull.push.toEigen() + push);
  pull.grip += grip;
  pull.blow = PhVector3f(pull.blow.toEigen() + grip * with);
}

void floatIn(const Water &water, const Box &box, const Eigen::Vector3f &gravity,
             PhPhysicsBodyDesc &body) {
  // Eight places that turn as easily as the whole box does.
  constexpr float kOut = 0.57735027f;
  const Eigen::Vector3f half =
      (box.box.sizes() * 0.5f).cwiseMax(Eigen::Vector3f::Constant(1e-3f));
  const Eigen::Quaternionf turn = body.worldTransform.rotation().toEigen();
  const Eigen::Matrix3f frame =
      box.isRound ? Eigen::Matrix3f(Eigen::Matrix3f::Identity())
                  : turn.toRotationMatrix();
  const Eigen::Vector3f origin = body.worldTransform.position().toEigen();
  const Eigen::Vector3f middle = origin + turn * box.box.center();
  // Up and down from the middle, as it lies.
  const float reach =
      (water.up().transpose() * frame).cwiseAbs().dot(half.transpose());
  const Eigen::Vector3f in = water.at(middle);
  if (!water.mayHold(in, reach))
    return;
  const float level = water.levelAt(in);

  // Of something small the water is even, but maybe steep.
  const float wide = half.maxCoeff();
  const bool isSmall = wide < 2.0f;
  float steepX = 0.0f, steepZ = 0.0f;
  if (isSmall) {
    const float apart = std::max(wide, 0.05f);
    steepX = (water.levelAt(in + Eigen::Vector3f(apart, 0, 0)) - level) / apart;
    steepZ = (water.levelAt(in + Eigen::Vector3f(0, 0, apart)) - level) / apart;
  }

  const bool isStated = body.inertiaDiagonal.toEigen().minCoeff() > 0.0f;
  const Eigen::Vector3f centre =
      isStated ? Eigen::Vector3f(origin + turn * body.centerOfMass.toEigen())
               : middle;
  const Eigen::Vector3f lift = -gravity * water.of().buoyancy() *
                               std::max(body.buoyancyScale, 0.0f) / 8.0f;
  float under = 0.0f;
  Eigen::Vector3f twist = Eigen::Vector3f::Zero();
  for (int i = 0; i < 8; ++i) {
    const Eigen::Vector3f out =
        frame * Eigen::Vector3f((i & 1 ? kOut : -kOut) * half.x(),
                                (i & 2 ? kOut : -kOut) * half.y(),
                                (i & 4 ? kOut : -kOut) * half.z());
    const Eigen::Vector3f spot = water.at(middle + out);
    const float here = isSmall ? level + steepX * (spot.x() - in.x()) +
                                     steepZ * (spot.z() - in.z())
                               : water.levelAt(spot);
    const float part = water.under(spot, here, reach * kOut);
    under += part / 8.0f;
    twist += (middle + out - centre).cross(lift * part);
  }
  if (!(under > 0.0f))
    return;
  const float grip = water.of().drag() * under;
  add(body.pull, lift * 8.0f * under, grip, water.rises(in, level));
  const Eigen::Vector3f square = half.cwiseProduct(half);
  const Eigen::Vector3f heavy =
      Eigen::Vector3f(square.y() + square.z(), square.x() + square.z(),
                      square.x() + square.y()) /
      3.0f;
  // Its turning dies down as fast as the rest of it, by the same grip.
  body.pull.turn =
      PhVector3f(body.pull.turn.toEigen() +
                 frame * (frame.transpose() * twist).cwiseQuotient(heavy));
}

} // namespace

void PhWaterFloat3d::enter(const PhScene *scene,
                           const PhWaterSurfaceComponent3d *water) {
  leave(water);
  const std::lock_guard lock(roll().mutex);
  roll().waters.emplace_back(scene, water);
}

void PhWaterFloat3d::leave(const PhWaterSurfaceComponent3d *water) {
  const std::lock_guard lock(roll().mutex);
  std::erase_if(roll().waters,
                [water](const auto &entry) { return entry.second == water; });
}

PhWaterFloat3d::PhWaterFloat3d(const PhScene *scene) {
  const std::lock_guard lock(roll().mutex);
  for (const auto &[in, water] : roll().waters)
    if (in == scene && water->floats())
      _waters.push_back(water);
}

void PhWaterFloat3d::pull(PhPhysicsSceneSnapshot &told) const {
  if (_waters.empty())
    return;
  const Boxes boxes = boxesOf(told);
  const Eigen::Vector3f gravity = told.world.gravity.toEigen();
  for (const auto *each : _waters) {
    const Water water(*each);
    if (!water.isThere())
      continue;
    for (PhPhysicsBodyDesc &body : told.bodies) {
      if (body.motion != PhPhysicsBodyMotion::Dynamic)
        continue;
      const auto box = boxes.find(body.bodyId);
      if (box != boxes.end() && (box->second.layers & each->collisionMask()))
        floatIn(water, box->second, gravity, body);
    }
  }
}

void PhWaterFloat3d::pull(PhPhysicsDeformableDesc &soft,
                          const std::vector<PhVector3f> &at,
                          const PhVector3f &gravity) const {
  constexpr float kReach = 0.05f; // metres
  for (const auto *each : _waters) {
    const Water water(*each);
    if (!water.isThere() || !(soft.layer & each->collisionMask()))
      continue;
    for (size_t i = 0; i < at.size(); ++i) {
      const Eigen::Vector3f in = water.at(at[i].toEigen());
      if (!water.mayHold(in, kReach))
        continue;
      const float level = water.levelAt(in);
      const float under = water.under(in, level, kReach);
      if (!(under > 0.0f))
        continue;
      soft.pulls.resize(at.size());
      add(soft.pulls[i], -gravity.toEigen() * each->buoyancy() * under,
          each->drag() * under, water.rises(in, level));
    }
  }
}

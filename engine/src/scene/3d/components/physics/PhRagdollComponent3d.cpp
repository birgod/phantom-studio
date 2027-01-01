#include "scene/3d/components/physics/PhRagdollComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhFigureBodies3d.hpp"
#include "scene/3d/PhHumanoid3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <optional>
#include <set>
#include <utility>

namespace {

using Bone = PhHumanoidBone;
using Vec3 = Eigen::Vector3f;
using Quat = Eigen::Quaternionf;

constexpr float kWater = 1000.0f; // kg a cubic metre
constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;
// As long as this without a result, nobody is working on it.
constexpr double kNoPhysicsSeconds = 1.0;
// As long as this in one place, it stands.
constexpr double kStillSeconds = 0.05;
// Faster than this it was put elsewhere, and did not go there.
constexpr float kFastest = 30.0f;     // m/s
constexpr float kFastestTurn = 25.0f; // radians a second

struct Pose {
  Vec3 position = Vec3::Zero();
  Quat rotation = Quat::Identity();

  Pose towards(const Pose &to, float share) const {
    return {Vec3(position + (to.position - position) * share),
            rotation.slerp(share, to.rotation)};
  }
};

Pose poseOf(const PhNode3d &node) {
  const PhTransformf world(node.worldMatrix());
  return {world.position().toEigen(), world.rotation().toEigen().normalized()};
}

std::optional<Pose> poseIn(const PhPhysicsBodyWriteBack &result) {
  if (!result.hasTransform)
    return std::nullopt;
  const PhTransformf &pose =
      result.transformIsWorld ? result.worldTransform : result.localTransform;
  if (!pose.position().toEigen().allFinite() ||
      !pose.rotation().toEigen().coeffs().allFinite())
    return std::nullopt;
  return Pose{pose.position().toEigen(),
              pose.rotation().toEigen().normalized()};
}

// How a part of it bends on the one above.
struct Bend {
  PhPhysicsJointType type = PhPhysicsJointType::Ball;
  Vec3 axis = Vec3::UnitY(); // in its own frame
  float lower = 0.0f, upper = 0.0f;
  float swing = 45.0f, twist = 20.0f; // degrees
  Quat zero = Quat::Identity();
};

// What a person's joints do, by where they stand at rest: with the arms out or
// down and the legs straight.
Bend bendOf(const PhFigureBodies3d &figure, const PhFigureBody3d &body) {
  const PhFigureBody3d &above = figure.bodies[body.parent];
  const Quat own = body.restRotation.toEigen();
  Bend out;
  out.axis = body.points.toEigen();
  out.zero = (above.restRotation.toEigen().conjugate() * own).normalized();
  if (!figure.isHuman())
    return out;
  const Vec3 up = figure.up.toEigen(), forward = figure.forward.toEigen();
  const Vec3 points = own * out.axis;
  const auto hinge = [&](const Vec3 &bendsTo, float most) {
    const Vec3 about = points.cross(bendsTo);
    if (about.norm() < 0.1f)
      return;
    out.type = PhPhysicsJointType::Hinge;
    out.axis = own.conjugate() * about.normalized();
    out.lower = -3.0f;
    out.upper = most;
  };
  // Further one way than the other: the middle of how far it goes is there.
  const auto lean = [&](const Vec3 &to, float angle) {
    const Vec3 about = points.cross(to);
    if (about.norm() < 0.1f)
      return;
    const Quat turn(Eigen::AngleAxisf(angle * kRadians, about.normalized()));
    out.zero =
        (above.restRotation.toEigen().conjugate() * turn * own).normalized();
  };
  const auto ball = [&](float swing, float twist) {
    out.swing = swing;
    out.twist = twist;
  };
  switch (body.bone) {
  case Bone::Spine:
  case Bone::Chest:
  case Bone::UpperChest:
    ball(22.0f, 15.0f);
    lean(forward, 8.0f);
    break;
  case Bone::Neck:
  case Bone::Head:
    ball(40.0f, 45.0f);
    break;
  case Bone::LeftUpperArm:
  case Bone::RightUpperArm:
    ball(80.0f, 45.0f);
    lean(Vec3(forward - up).normalized(), 25.0f);
    break;
  case Bone::LeftLowerArm:
  case Bone::RightLowerArm:
    hinge(forward, 140.0f);
    break;
  case Bone::LeftHand:
  case Bone::RightHand:
    ball(50.0f, 40.0f);
    break;
  case Bone::LeftUpperLeg:
  case Bone::RightUpperLeg:
    ball(60.0f, 25.0f);
    lean(forward, 35.0f);
    break;
  case Bone::LeftLowerLeg:
  case Bone::RightLowerLeg:
    hinge(-forward, 135.0f);
    break;
  case Bone::LeftFoot:
  case Bone::RightFoot:
    ball(30.0f, 15.0f);
    break;
  default:
    break;
  }
  return out;
}

} // namespace

struct PhRagdollComponent3d::Impl {
  enum class State { Up, Down, Rising };

  bool falls = false;
  float fallsWhenHit = 0.0f;
  float standUpSeconds = 0.6f;
  bool standsUpWhereItLies = true;
  float mass = 0.0f;
  float stiffness = 3.0f;
  float friction = 1.0f;
  bool hitsItself = true;
  bool pushes = true;
  uint32_t layer = 1;
  uint32_t mask = 0xffffffffu;
  uint32_t forceMask = 0;

  // ── What it is made of ─────────────────────────────────────────────────
  PhHumanoidMap3d human;
  PhFigureBodies3d figure;
  uint64_t key = 0;
  uint64_t tree = 0; // the scene's treeRevision
  std::vector<Bend> bends;
  std::set<std::pair<int, int>> apart; // never to meet
  void find(PhNode3d &node, bool isSameTreeEnough);

  // ── What it does ───────────────────────────────────────────────────────
  struct Body {
    std::string id;
    Pose before;
    Pose now;
    Vec3 linear = Vec3::Zero(); // of the centre of mass
    Vec3 angular = Vec3::Zero();
    Vec3 blow = Vec3::Zero(); // N s, that made it fall
  };
  State state = State::Up;
  std::vector<Body> bodies; // as figure.bodies
  uint64_t born = 0;
  bool hasPlace = false; // `now` is where the nodes were the last time
  double sincePlace = 0.0;
  double alone = 0.0;
  float share = 1.0f;
  std::vector<std::pair<int, int>> tangled; // that lay in each other at first

  PhPoseOverride3d pose;
  std::vector<Quat> held; // of each joint, as it fell
  Pose lain;              // the first body, as it began to get up
  double risen = 0.0;

  bool isReplayed = false;
  std::vector<PhRecordedPlaces::Pose> replayed;
  PhStatus status;

  void stand() {
    state = State::Up;
    hasPlace = false;
    alone = 0.0;
    held.clear();
    pose.release();
  }
  void rename(const std::string &owner) {
    ++born;
    for (size_t i = 0; i < bodies.size(); ++i)
      bodies[i].id = std::format("{}#{}.{}", owner, i, born);
  }
  float massOf(size_t i) const {
    const float volume = figure.bodies[i].volume();
    const float all = figure.volume();
    return std::max(mass > 0.0f && all > 0.0f ? mass * volume / all
                                              : volume * kWater,
                    1e-4f);
  }
  Vec3 centreOf(size_t i, const Pose &at) const {
    return at.position + at.rotation * figure.bodies[i].center.toEigen();
  }
  void follow();
  void hold();
  void fall(const std::string &owner);
  void rise(const std::string &owner, PhNode3d &node);
  Pose shown(size_t i) const {
    return bodies[i].before.towards(bodies[i].now, share);
  }
  template <typename PoseOf> void lay(const PoseOf &poseOf);
  // Puts a node there; one that is not moved stays where its parent has it.
  void put(PhNode3d &node, const Pose &to, bool isMoved);
};

void PhRagdollComponent3d::Impl::put(PhNode3d &node, const Pose &to,
                                     bool isMoved) {
  const PhNode3d *parent = node.parent();
  const PhMatrix4f above =
      parent ? parent->worldMatrix() : PhMatrix4f::Identity();
  const Quat turned =
      PhTransformf(above).rotation().toEigen().normalized().conjugate() *
      to.rotation;
  if (!isMoved) {
    pose.write(node, PhQuaternionf(Quat(turned.normalized())));
    return;
  }
  const Eigen::Vector4f at =
      above.toEigen().inverse() * to.position.homogeneous();
  pose.write(node, PhQuaternionf(Quat(turned.normalized())),
             PhVector3f(Vec3(at.head<3>())));
}

void PhRagdollComponent3d::Impl::find(PhNode3d &node, bool isSameTreeEnough) {
  const PhScene *scene = node.scene();
  const uint64_t at =
      scene ? scene->treeRevision() + scene->stateRevision() : 0;
  if (isSameTreeEnough && key && at == tree)
    return;
  tree = at;
  const uint64_t is = phFigureKeyOf(node);
  if (is == key)
    return;
  stand();
  key = is;
  figure = phFigureBodiesOf(node, human);
  bodies.assign(figure.bodies.size(), {});
  bends.clear();
  apart.clear();
  for (size_t i = 0; i < figure.bodies.size(); ++i) {
    const PhFigureBody3d &body = figure.bodies[i];
    bends.push_back(body.parent < 0 ? Bend() : bendOf(figure, body));
    for (size_t k = 0; k < i; ++k) {
      const PhFigureBody3d &other = figure.bodies[k];
      const auto one = body.restEnds(), two = other.restEnds();
      if (body.parent == static_cast<int>(k) || body.parent == other.parent ||
          phCapsuleGap(one[0], one[1], body.radius, two[0], two[1],
                       other.radius) < 0.0f)
        apart.emplace(static_cast<int>(k), static_cast<int>(i));
    }
  }
}

// Where the nodes are, and how fast they came there.
void PhRagdollComponent3d::Impl::follow() {
  std::vector<Pose> places;
  for (const PhFigureBody3d &part : figure.bodies)
    places.push_back(poseOf(*part.node));
  const auto isThere = [&](size_t i) {
    return (places[i].position - bodies[i].now.position).squaredNorm() <
               1e-12f &&
           places[i].rotation.coeffs() == bodies[i].now.rotation.coeffs();
  };
  bool isStill = hasPlace;
  for (size_t i = 0; i < bodies.size() && isStill; ++i)
    isStill = isThere(i);
  // Physics may ask twice before the figure is moved again.
  if (isStill && sincePlace < kStillSeconds)
    return;
  const auto seconds = static_cast<float>(sincePlace);
  for (size_t i = 0; i < bodies.size(); ++i) {
    Body &body = bodies[i];
    const Pose &at = places[i];
    body.linear = body.angular = Vec3::Zero();
    if (hasPlace && seconds > 1e-6f) {
      body.linear = (centreOf(i, at) - centreOf(i, body.now)) / seconds;
      const Eigen::AngleAxisf turn(
          Quat((at.rotation * body.now.rotation.conjugate()).normalized()));
      float angle = turn.angle();
      if (angle > std::numbers::pi_v<float>)
        angle -= 2.0f * std::numbers::pi_v<float>;
      body.angular = turn.axis() * (angle / seconds);
      if (!(body.linear.norm() < kFastest))
        body.linear = body.angular = Vec3::Zero();
      if (const float fast = body.angular.norm(); fast > kFastestTurn)
        body.angular *= kFastestTurn / fast;
    }
    body.before = body.now = at;
  }
  sincePlace = 0.0;
  hasPlace = true;
}

void PhRagdollComponent3d::Impl::hold() {
  held.clear();
  for (const PhFigureBodies3d::Joint &joint : figure.joints)
    held.push_back(joint.node->transform().rotation().toEigen());
}

void PhRagdollComponent3d::Impl::fall(const std::string &owner) {
  float all = 0.0f;
  Vec3 blow = Vec3::Zero();
  for (size_t i = 0; i < bodies.size(); ++i) {
    all += massOf(i);
    blow += bodies[i].blow;
  }
  // Nobody is a stone: what strikes an arm takes the rest of it along.
  for (size_t i = 0; i < bodies.size(); ++i) {
    Body &body = bodies[i];
    body.linear +=
        blow * 0.5f / all + body.blow * 0.5f / (massOf(i) + 0.1f * all);
    body.blow = Vec3::Zero();
    if (const float fast = body.linear.norm(); fast > kFastest)
      body.linear *= kFastest / fast;
  }
  // What lies in each other as it falls would be flung apart.
  tangled.clear();
  for (size_t i = 0; i < bodies.size(); ++i)
    for (size_t k = 0; k < i; ++k) {
      const auto ends = [&](size_t which) {
        const PhFigureBody3d &part = figure.bodies[which];
        const Vec3 middle = centreOf(which, bodies[which].now);
        const Vec3 to =
            bodies[which].now.rotation * part.along.toEigen() * part.half;
        return std::pair(PhVector3f(Vec3(middle - to)),
                         PhVector3f(Vec3(middle + to)));
      };
      const auto [a0, a1] = ends(i);
      const auto [b0, b1] = ends(k);
      const float ra = figure.bodies[i].radius, rb = figure.bodies[k].radius;
      if (phCapsuleGap(a0, a1, ra, b0, b1, rb) < -0.25f * std::min(ra, rb))
        tangled.emplace_back(static_cast<int>(k), static_cast<int>(i));
    }
  if (state == State::Up)
    hold();
  rename(owner);
  state = State::Down;
  alone = 0.0;
  share = 1.0f;
}

void PhRagdollComponent3d::Impl::rise(const std::string &owner,
                                      PhNode3d &node) {
  lain = shown(0);
  hold();
  if (standsUpWhereItLies) {
    pose.peel();
    const Vec3 stands = poseOf(*figure.bodies[0].node).position;
    Vec3 away = lain.position - stands;
    away.y() = 0.0f;
    if (away.allFinite() && away.norm() > 1e-3f) {
      Vec3 to = node.worldMatrix().toEigen().topRightCorner<3, 1>() + away;
      if (const PhNode3d *parent = node.parent())
        to = (parent->worldMatrix().toEigen().inverse() * to.homogeneous())
                 .head<3>();
      node.transform().setPosition(PhVector3f(to));
    }
  }
  rename(owner);
  state = State::Rising;
  risen = 0.0;
  hasPlace = false;
}

// Puts the joints as they were when it fell, and those with a body where that
// is. The bones stay as long as they are: only the first is moved as well.
template <typename PoseOf>
void PhRagdollComponent3d::Impl::lay(const PoseOf &poseOf) {
  for (size_t i = 0; i < figure.joints.size(); ++i) {
    PhNode3d &node = *figure.joints[i].node;
    const int body = figure.joints[i].body;
    if (body < 0) {
      if (i < held.size())
        pose.write(node, PhQuaternionf(held[i]));
      continue;
    }
    put(node, poseOf(static_cast<size_t>(body)), body == 0);
  }
}

PhRagdollComponent3d::PhRagdollComponent3d() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("It can fall once the scene plays.");
}

PhRagdollComponent3d::~PhRagdollComponent3d() = default;

bool PhRagdollComponent3d::falls() const { return _impl->falls; }
void PhRagdollComponent3d::setFalls(bool falls) {
  if (_impl->falls == falls)
    return;
  _impl->falls = falls;
  notifyPropertyChanged("falls");
}

float PhRagdollComponent3d::fallsWhenHit() const { return _impl->fallsWhenHit; }
void PhRagdollComponent3d::setFallsWhenHit(float impulse) {
  impulse = std::max(impulse, 0.0f);
  if (_impl->fallsWhenHit == impulse)
    return;
  _impl->fallsWhenHit = impulse;
  notifyPropertyChanged("fallsWhenHit");
}

float PhRagdollComponent3d::standUpSeconds() const {
  return _impl->standUpSeconds;
}
void PhRagdollComponent3d::setStandUpSeconds(float seconds) {
  seconds = std::max(seconds, 0.0f);
  if (_impl->standUpSeconds == seconds)
    return;
  _impl->standUpSeconds = seconds;
  notifyPropertyChanged("standUpSeconds");
}

bool PhRagdollComponent3d::standsUpWhereItLies() const {
  return _impl->standsUpWhereItLies;
}
void PhRagdollComponent3d::setStandsUpWhereItLies(bool where) {
  if (_impl->standsUpWhereItLies == where)
    return;
  _impl->standsUpWhereItLies = where;
  notifyPropertyChanged("standsUpWhereItLies");
}

float PhRagdollComponent3d::mass() const { return _impl->mass; }
void PhRagdollComponent3d::setMass(float mass) {
  mass = std::max(mass, 0.0f);
  if (_impl->mass == mass)
    return;
  _impl->mass = mass;
  notifyPropertyChanged("mass");
}

float PhRagdollComponent3d::stiffness() const { return _impl->stiffness; }
void PhRagdollComponent3d::setStiffness(float stiffness) {
  stiffness = std::max(stiffness, 0.0f);
  if (_impl->stiffness == stiffness)
    return;
  _impl->stiffness = stiffness;
  notifyPropertyChanged("stiffness");
}

float PhRagdollComponent3d::friction() const { return _impl->friction; }
void PhRagdollComponent3d::setFriction(float friction) {
  friction = std::max(friction, 0.0f);
  if (_impl->friction == friction)
    return;
  _impl->friction = friction;
  notifyPropertyChanged("friction");
}

bool PhRagdollComponent3d::hitsItself() const { return _impl->hitsItself; }
void PhRagdollComponent3d::setHitsItself(bool hits) {
  if (_impl->hitsItself == hits)
    return;
  _impl->hitsItself = hits;
  notifyPropertyChanged("hitsItself");
}

bool PhRagdollComponent3d::pushes() const { return _impl->pushes; }
void PhRagdollComponent3d::setPushes(bool pushes) {
  if (_impl->pushes == pushes)
    return;
  _impl->pushes = pushes;
  notifyPropertyChanged("pushes");
}

uint32_t PhRagdollComponent3d::layer() const { return _impl->layer; }
void PhRagdollComponent3d::setLayer(uint32_t layer) {
  if (_impl->layer == layer)
    return;
  _impl->layer = layer;
  notifyPropertyChanged("layer");
}

uint32_t PhRagdollComponent3d::mask() const { return _impl->mask; }
void PhRagdollComponent3d::setMask(uint32_t mask) {
  if (_impl->mask == mask)
    return;
  _impl->mask = mask;
  notifyPropertyChanged("mask");
}

uint32_t PhRagdollComponent3d::forceMask() const { return _impl->forceMask; }
void PhRagdollComponent3d::setForceMask(uint32_t mask) {
  if (_impl->forceMask == mask)
    return;
  _impl->forceMask = mask;
  notifyPropertyChanged("forceMask");
}

bool PhRagdollComponent3d::isDown() const {
  return _impl->state != Impl::State::Up;
}

int PhRagdollComponent3d::bodyCount() const {
  return static_cast<int>(_impl->bodies.size());
}

PhDiagnostic PhRagdollComponent3d::status() const {
  return _impl->status.get();
}

const PhFigureBodies3d &PhRagdollComponent3d::figure() {
  if (node())
    _impl->find(*node(), false);
  return _impl->figure;
}

void PhRagdollComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  Impl &d = *_impl;
  d.sincePlace += deltaTime;
  d.risen += deltaTime;
  d.alone += deltaTime;
  if (d.key && d.bodies.empty())
    d.status.warning("Nothing to fall: add it to the node that a model with "
                     "bones is under.");
  else if (d.isReplayed)
    d.status.ok("Shown as it was recorded.");
  else if (d.alone > kNoPhysicsSeconds)
    d.status.warning("Nothing moves it: the scene needs a Physics World, and a "
                     "physics plugin to work it out.");
  else
    d.status.ok(std::format("{} of {} parts{}.",
                            d.figure.isHuman() ? "A human figure" : "A figure",
                            d.bodies.size(),
                            d.state == Impl::State::Down     ? ", down"
                            : d.state == Impl::State::Rising ? ", getting up"
                                                             : ""));
}

void PhRagdollComponent3d::peelPose() { _impl->pose.peel(); }

void PhRagdollComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &d = *_impl;
  if (!node() || (d.state == Impl::State::Up && !d.isReplayed))
    return;
  d.find(*node(), true);
  if (d.isReplayed) {
    if (d.replayed.size() != d.bodies.size() || d.replayed.empty() ||
        !d.replayed.front().isThere) {
      d.stand();
      return;
    }
    if (d.held.empty())
      d.hold();
    d.lay([&](size_t i) {
      return Pose{d.replayed[i].position.toEigen(),
                  d.replayed[i].rotation.toEigen()};
    });
    return;
  }
  if (d.state == Impl::State::Down) {
    d.lay([&](size_t i) { return d.shown(i); });
    return;
  }
  if (d.state != Impl::State::Rising)
    return;
  const auto done = static_cast<float>(
      d.standUpSeconds > 0.0f ? std::min(d.risen / d.standUpSeconds, 1.0)
                              : 1.0);
  if (done >= 1.0f) {
    d.stand();
    return;
  }
  const float share = done * done * (3.0f - 2.0f * done);
  const Pose first = poseOf(*d.figure.bodies[0].node);
  for (size_t i = 0; i < d.figure.joints.size(); ++i) {
    PhNode3d &joint = *d.figure.joints[i].node;
    if (d.figure.joints[i].body == 0) {
      d.put(joint, d.lain.towards(first, share), true);
    } else if (i < d.held.size()) {
      d.pose.write(joint, PhQuaternionf(d.held[i].slerp(
                              share, joint.transform().rotation().toEigen())));
    }
  }
}

PhManyBodies3d::Told
PhRagdollComponent3d::describe(const PhPhysicsBodyDesc &around,
                               std::vector<Part>) const {
  using State = Impl::State;
  Impl &d = *_impl;
  Told told;
  PhNode3d *root = node();
  if (!root)
    return told;
  d.find(*root, d.state != State::Up);
  if (d.bodies.empty())
    return told;
  const bool falls = d.falls && !d.isReplayed;
  if (d.state != State::Down) {
    d.follow();
    d.alone = 0.0;
    if (d.bodies.front().id.empty())
      d.rename(id());
    if (falls)
      d.fall(id());
  } else if (!falls) {
    d.rise(id(), *root);
    d.follow();
  }
  const bool isDown = d.state == State::Down;
  if (!isDown && !d.pushes && !(d.fallsWhenHit > 0.0f))
    return told;

  const std::string base = id();
  PhPhysicsMaterialDesc &skin = told.materials.emplace_back();
  skin.materialId = base + "#skin";
  skin.friction = d.friction;
  for (size_t i = 0; i < d.bodies.size(); ++i) {
    const Impl::Body &body = d.bodies[i];
    const PhFigureBody3d &part = d.figure.bodies[i];
    PhPhysicsBodyDesc &desc = told.bodies.emplace_back();
    desc.bodyId = body.id;
    desc.nodeId = around.nodeId;
    desc.motion =
        isDown ? PhPhysicsBodyMotion::Dynamic : PhPhysicsBodyMotion::Kinematic;
    desc.worldTransform = PhTransformf(PhVector3f(body.now.position),
                                       PhQuaternionf(body.now.rotation));
    desc.localTransform = desc.worldTransform;
    desc.linearVelocity = PhVector3f(body.linear);
    desc.angularVelocity = PhVector3f(body.angular);
    desc.mass = d.massOf(i);
    desc.linearDamping = 0.05f;
    desc.angularDamping = 0.1f;
    // An arm is thin, and flies fast.
    desc.continuousCollision = isDown;
    desc.tellHits = !isDown && d.fallsWhenHit > 0.0f;
    // Such as the capsule that the figure is moved about by.
    if (!around.bodyId.empty())
      desc.collisionExclusions.push_back(around.bodyId);
    for (size_t k = 0; k < i; ++k) {
      const std::pair pair(static_cast<int>(k), static_cast<int>(i));
      if (!d.hitsItself || d.apart.contains(pair) ||
          std::ranges::count(d.tangled, pair))
        desc.collisionExclusions.push_back(d.bodies[k].id);
    }

    PhCollisionShapeDesc &shape = told.shapes.emplace_back();
    shape.shapeId = std::format("{}#part{}", base, i);
    const bool isRound = part.half < 0.05f * part.radius;
    shape.type =
        isRound ? PhCollisionShapeType::Sphere : PhCollisionShapeType::Capsule;
    shape.radius = part.radius;
    shape.height = 2.0f * (part.half + part.radius);
    PhPhysicsColliderDesc &collider = told.colliders.emplace_back();
    collider.colliderId = body.id + " collider";
    collider.nodeId = around.nodeId;
    collider.bodyId = body.id;
    collider.shapeId = shape.shapeId;
    collider.materialId = skin.materialId;
    collider.localTransform =
        PhTransformf(part.center, PhQuaternionf(Quat(Quat::FromTwoVectors(
                                      Vec3::UnitY(), part.along.toEigen()))));
    collider.layer = d.layer;
    collider.mask = d.mask;

    if (!isDown || part.parent < 0)
      continue;
    const Bend &bend = d.bends[i];
    PhPhysicsJointDesc &joint = told.joints.emplace_back();
    joint.jointId = body.id + " joint";
    joint.bodyId = body.id;
    joint.connectedBodyId = d.bodies[part.parent].id;
    joint.type = bend.type;
    joint.axis = PhVector3f(bend.axis);
    joint.zero = PhQuaternionf(bend.zero);
    if (bend.type == PhPhysicsJointType::Hinge) {
      joint.lowerLimit = bend.lower * kRadians;
      joint.upperLimit = bend.upper * kRadians;
    } else {
      joint.swingLimit = bend.swing * kRadians;
      joint.twistLimit = bend.twist * kRadians;
    }
    // By what turning it about its end takes.
    const float length = part.half + part.center.norm() + part.radius;
    joint.damping = d.stiffness * desc.mass * length * length / 3.0f;
  }
  return told;
}

PhManyBodies3d::Motion
PhRagdollComponent3d::motionOf(std::string_view bodyId) const {
  if (_impl->state != Impl::State::Down)
    return {};
  for (const Impl::Body &body : _impl->bodies)
    if (body.id == bodyId)
      return {true, PhVector3f(body.linear), PhVector3f(body.angular)};
  return {};
}

void PhRagdollComponent3d::strike(std::span<const Strike> strikes,
                                  const Results &) {
  Impl &d = *_impl;
  if (d.state == Impl::State::Down || !(d.fallsWhenHit > 0.0f) || d.isReplayed)
    return;
  float whole = 0.0f;
  for (const Strike &strike : strikes)
    for (const Impl::Body &body : d.bodies)
      if (body.id == strike.hit->bodyId)
        whole += strike.hit->impulse.norm();
  if (!(whole >= d.fallsWhenHit))
    return;
  for (const Strike &strike : strikes)
    for (Impl::Body &body : d.bodies)
      if (body.id == strike.hit->bodyId)
        body.blow += strike.hit->impulse.toEigen();
  setFalls(true);
}

void PhRagdollComponent3d::apply(
    std::span<const PhPhysicsBodyWriteBack *const> bodies) {
  Impl &d = *_impl;
  if (d.state != Impl::State::Down)
    return;
  bool isAny = false;
  for (const PhPhysicsBodyWriteBack *each : bodies)
    for (Impl::Body &body : d.bodies) {
      // One on its way while it got up, or fell, is another's.
      if (body.id != each->bodyId)
        continue;
      isAny = true;
      body.before = body.now;
      if (const auto pose = poseIn(*each))
        body.now = *pose;
      if (each->hasVelocity) {
        body.linear = each->linearVelocity.toEigen();
        body.angular = each->angularVelocity.toEigen();
      }
      break;
    }
  if (!isAny)
    return;
  d.alone = 0.0;
  d.share = 1.0f;
}

void PhRagdollComponent3d::present(float share) { _impl->share = share; }

// ── Written down and shown again ─────────────────────────────────────────────

uint32_t PhRagdollComponent3d::recordStride() const {
  return PhRecordedPlaces::PoseStride;
}

PhCachedSimulation3d::Record
PhRagdollComponent3d::takeRecord(const PhMatrix4f &fromWorld) {
  Impl &d = *_impl;
  if (node())
    d.find(*node(), true);
  std::vector<int32_t> numbers;
  for (const PhFigureBody3d &body : d.figure.bodies) {
    const Pose at = poseOf(*body.node);
    PhRecordedPlaces::Pose pose;
    pose.isThere = d.state != Impl::State::Up;
    pose.position = PhVector3f(at.position);
    pose.rotation = PhQuaternionf(at.rotation);
    PhRecordedPlaces::addPose(numbers, pose.in(fromWorld));
  }
  return {PhRecordedPlaces::bytesOf(numbers), {}, 0};
}

void PhRagdollComponent3d::setReplayed(bool replayed) {
  Impl &d = *_impl;
  if (d.isReplayed == replayed)
    return;
  d.stand();
  d.isReplayed = replayed;
  d.replayed.clear();
}

bool PhRagdollComponent3d::showRecord(const Replay &replay) {
  Impl &d = *_impl;
  if (!d.isReplayed || replay.from.empty() || !node())
    return false;
  d.find(*node(), true);
  constexpr size_t kPose = PhRecordedPlaces::PoseStride * sizeof(int32_t);
  if (d.bodies.empty() || replay.from.size() / kPose != d.bodies.size())
    return false;
  d.replayed.resize(d.bodies.size());
  for (size_t i = 0; i < d.replayed.size(); ++i)
    d.replayed[i] = PhRecordedPlaces::poseAt(replay, i);
  return true;
}

void PhRagdollComponent3d::onStop() {
  _impl->stand();
  _impl->status.info("It can fall once the scene plays.");
  PhComponent3d::onStop();
}

void PhRagdollComponent3d::onUnload() {
  _impl->stand();
  PhComponent3d::onUnload();
}

void PhRagdollComponent3d::onEnabledChanged(bool enabled) {
  PhComponent3d::onEnabledChanged(enabled);
  _impl->stand();
}

PH_REGISTRATION {
  using C = PhRagdollComponent3d;
  PhType<C>("RagdollComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "Ragdoll")
      .typeMeta(PhMeta::PresetCategory, "Physics")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Lets a person or an animal fall. Add it to the node that the "
                "model is under: its parts are made from its meshes and bones. "
                "While it is up it follows its animation and pushes what is in "
                "its way; down, it is the physics' until it gets up again.")
      .property("falls", &C::falls, &C::setFalls)
      .meta(PhMeta::Description,
            "Down: physics has it. Off again, it gets up into its animation.")
      .property("fallsWhenHit", &C::fallsWhenHit, &C::setFallsWhenHit)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How hard a blow makes it fall, in newton seconds: a ball of 1 kg "
            "that comes with 10 m/s and stops brings 10. 0 for none.")
      .property("standUpSeconds", &C::standUpSeconds, &C::setStandUpSeconds)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Label, "Get Up Time")
      .meta(PhMeta::Description,
            "How long it takes from where it lies into its animation, in "
            "seconds.")
      .property("standsUpWhereItLies", &C::standsUpWhereItLies,
                &C::setStandsUpWhereItLies)
      .meta(PhMeta::Label, "Get Up Where It Lies")
      .meta(PhMeta::Description,
            "Moves the node to where it lies before it gets up. Off, it goes "
            "back to where the node is.")
      .property("mass", &C::mass, &C::setMass)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How heavy all of it is, in kilograms. 0 for what its size makes "
            "it.")
      .property("stiffness", &C::stiffness, &C::setStiffness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 50)
      .meta(PhMeta::Description,
            "How hard its joints are to turn: 0 like a puppet on strings, 10 "
            "like a heavy doll.")
      .property("friction", &C::friction, &C::setFriction)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Description,
            "How little it slides, times that of what it lies on.")
      .property("hitsItself", &C::hitsItself, &C::setHitsItself)
      .meta(PhMeta::Description,
            "Arms and legs stop at the rest of it, rather than go through.")
      .property("pushes", &C::pushes, &C::setPushes)
      .meta(PhMeta::Label, "Push While Up")
      .meta(PhMeta::Description,
            "Others run into it also while it follows its animation.")
      .property("layer", &C::layer, &C::setLayer)
      .meta(PhMeta::Description,
            "Which collision layers it is on, a bit for each.")
      .property("mask", &C::mask, &C::setMask)
      .meta(PhMeta::Description,
            "Which collision layers it runs into, a bit for each.")
      .property("forceMask", &C::forceMask, &C::setForceMask)
      .meta(PhMeta::RequiresFeature, "Forces")
      .meta(PhMeta::Description,
            "Which of the scene's Particle Forces move it while it is down, a "
            "bit for each group; 0 for none.")
      .method("fall", &C::fall)
      .meta(PhMeta::Description, "Lets it fall.")
      .method("standUp", &C::standUp)
      .meta(PhMeta::Description, "Gets it up again.")
      .readOnlyProperty("isDown", &C::isDown)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Physics has it, or it is getting up.")
      .readOnlyProperty("bodyCount", &C::bodyCount)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Transient);
}

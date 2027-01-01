#include "scene/3d/components/PhSwingComponent3d.hpp"

#include "core/PhString.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhForceSampler.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhFigureBodies3d.hpp"
#include "scene/3d/PhHumanoid3d.hpp"
#include "scene/3d/PhKinematics3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhParticleSurroundings3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using Vec3 = Eigen::Vector3f;
using Quat = Eigen::Quaternionf;
using Clock = std::chrono::steady_clock;

constexpr float kGravity = 9.81f;
// A step longer than this (a stall, the first after a long idle) is taken as
// this.
constexpr double kLongestStep = 1.0 / 15.0;
// A time shorter than this waits for the next: how far a bone came in next to
// no time is no speed.
constexpr double kShortestStep = 1.0 / 500.0;
// Faster than this the figure was put elsewhere, and did not go there.
constexpr float kFastest = 60.0f; // m/s
constexpr float kStill = 1e-3f;   // m/s
// Of a bone that hangs on one that swings: with less, each of a row would swing
// further than the one before it.
constexpr float kLeastDamping = 0.7f;

// What bones that swing are mostly called.
constexpr const char *kUsual =
    "*hair*, *tail*, *skirt*, *ribbon*, *cape*, *cloak*, *scarf*, *braid*, "
    "*bangs*, *ahoge*, *tassel*";

// `pattern` in lower case, * for anything.
bool isLike(std::string_view name, std::string_view pattern) {
  size_t n = 0, p = 0, star = std::string_view::npos, after = 0;
  while (n < name.size()) {
    if (p < pattern.size() && pattern[p] == '*') {
      star = p++;
      after = n;
    } else if (p < pattern.size() && pattern[p] == name[n]) {
      ++p;
      ++n;
    } else if (star != std::string_view::npos) {
      p = star + 1;
      n = ++after;
    } else {
      return false;
    }
  }
  while (p < pattern.size() && pattern[p] == '*')
    ++p;
  return p == pattern.size();
}

std::vector<std::string> patternsOf(std::string_view text) {
  std::vector<std::string> out;
  while (!text.empty()) {
    const size_t end = std::min(text.find_first_of(",\n"), text.size());
    std::string_view one = text.substr(0, end);
    while (!one.empty() && PhString::isAsciiSpace(one.front()))
      one.remove_prefix(1);
    while (!one.empty() && PhString::isAsciiSpace(one.back()))
      one.remove_suffix(1);
    if (!one.empty())
      out.push_back(PhString::toLower(std::string(one)));
    text.remove_prefix(std::min(end + 1, text.size()));
  }
  return out;
}

struct Place {
  Vec3 at = Vec3::Zero();
  Quat turn = Quat::Identity();
};

Place placeOf(const PhMatrix4f &world) {
  const PhTransformf t(world);
  return {t.position().toEigen(), t.rotation().toEigen().normalized()};
}

} // namespace

struct PhSwingComponent3d::Impl {
  std::string names;
  PhSwingSettings settings;
  float gravity = 1.0f;
  float lag = 1.0f;
  bool keepsOffBody = true;
  uint32_t collisionMask = 0;
  uint32_t forceMask = 0;

  struct Bone {
    PhNode3d *node = nullptr;
    int parent = -1;            // the bone before it in its chain
    Vec3 axis = Vec3::UnitY();  // to its end, in its own frame
    float length = 0.0f;        // in metres
    Vec3 down = -Vec3::UnitY(); // where down was at rest, in its own frame
    PhSwingEnd end;
    std::vector<PhSwingTouch> body; // by number of `shapes`
    // For a moment: where the pose under has it, and by what it holds.
    Vec3 offset = Vec3::Zero();
    Quat rest = Quat::Identity();
    Place above;    // of a chain's first
    Place wasAbove; // and the last time
    Vec3 head = Vec3::Zero();
    Quat turn = Quat::Identity();
    Vec3 wasHeld = Vec3::Zero(); // where its head was the last time
  };
  std::vector<Bone> bones; // each after the one before it
  size_t chains = 0;
  PhHumanoidMap3d human;
  PhFigureBodies3d figure;
  std::vector<PhSwingShape> shapes;        // of the figure's bodies
  std::vector<std::vector<float>> allowed; // by bone, then by shape
  uint64_t key = 0;
  bool isFound = false;
  bool isPlaced = false; // the ends are somewhere

  PhPoseOverride3d pose;
  Vec3 rootAt = Vec3::Zero();
  bool isPlaying = false;
  double pending = 0.0; // scene time not swung yet
  double left = 0.0;    // too short a time to swing by
  Clock::time_point last{};
  bool isMoving = false;
  PhStatus status;

  void letGo() {
    pose.release();
    bones.clear();
    shapes.clear();
    allowed.clear();
    figure = {};
    isFound = isPlaced = isMoving = false;
  }
  void find(PhNode3d &root);
  void measure(const PhNode3d &root);
  void placeShapes();
};

void PhSwingComponent3d::Impl::find(PhNode3d &root) {
  letGo();
  isFound = true;
  const PhHumanoidFigure3d &person = phHumanoidFigureOf(root, human);
  const std::unordered_set<const PhNode3d *> limbs(person.nodes.begin(),
                                                   person.nodes.end());
  const bool isUsual = patternsOf(names).empty();
  const std::vector<std::string> patterns =
      patternsOf(isUsual ? kUsual : names);
  const auto isBone = [&](const PhNode3d &node) {
    return !node.getComponent<PhSkinComponent3d>() &&
           !(isUsual && limbs.contains(&node));
  };
  // A chain forks where a bone has several under it.
  const auto take = [&](const auto &self, PhNode3d &node, int parent) -> void {
    const int at = static_cast<int>(bones.size());
    Bone &bone = bones.emplace_back();
    bone.node = &node;
    bone.parent = parent;
    for (PhNode3d *child : node.children())
      if (child->isActive() && isBone(*child))
        self(self, *child, at);
  };
  const auto walk = [&](const auto &self, PhNode3d &node) -> void {
    for (PhNode3d *child : node.children()) {
      if (!child->isActive())
        continue;
      const std::string name = PhString::toLower(child->name());
      if (isBone(*child) &&
          std::ranges::any_of(patterns, [&](const std::string &pattern) {
            return isLike(name, pattern);
          })) {
        ++chains;
        take(take, *child, -1);
      } else {
        self(self, *child);
      }
    }
  };
  chains = 0;
  walk(walk, root);
  if (!bones.empty())
    measure(root);
}

// As the model is saved: how long they are, and what of the body they are in.
void PhSwingComponent3d::Impl::measure(const PhNode3d &root) {
  const float scale = std::cbrt(std::abs(
      root.worldMatrix().toEigen().topLeftCorner<3, 3>().determinant()));
  std::unordered_map<const PhNode3d *, Eigen::Matrix4f> known{
      {&root, Eigen::Matrix4f::Identity()}};
  const auto restOf = [&](const auto &self,
                          const PhNode3d &node) -> Eigen::Matrix4f {
    if (const auto found = known.find(&node); found != known.end())
      return found->second;
    const Eigen::Matrix4f rest = self(self, *node.parent()) *
                                 phZeroTransformOf(node).toMatrix().toEigen();
    known.emplace(&node, rest);
    return rest;
  };
  const auto restPlace = [&](const PhNode3d &node) {
    Place place = placeOf(PhMatrix4f(restOf(restOf, node)));
    place.at *= scale;
    return place;
  };
  std::vector<Vec3> ends(bones.size(), Vec3::Zero());
  std::vector<int> children(bones.size());
  for (const Bone &bone : bones)
    if (bone.parent >= 0) {
      ends[bone.parent] += restPlace(*bone.node).at;
      ++children[bone.parent];
    }
  for (size_t i = 0; i < bones.size(); ++i) {
    Bone &bone = bones[i];
    const Place rest = restPlace(*bone.node);
    if (children[i]) {
      ends[i] /= static_cast<float>(children[i]);
    } else {
      // To the far side of what is drawn of it, or on as the bone before it.
      const auto *mesh = bone.node->getComponent<PhMeshComponent3d>();
      const auto resource = mesh ? mesh->mesh() : PhRef<PhMesh3dResource>();
      const PhAABB bounds =
          resource.get() ? resource->mesh()->localBounds() : PhAABB();
      if (bounds.isValid()) {
        const Vec3 middle =
            (bounds.min.toEigen() + bounds.max.toEigen()) * 0.5f;
        const Vec3 to =
            (restOf(restOf, *bone.node) * middle.homogeneous()).head<3>() *
            scale;
        ends[i] = rest.at + (to - rest.at) * 2.0f;
      } else {
        const PhNode3d *before = bone.node->parent();
        ends[i] = before && before != &root
                      ? Vec3(rest.at + (rest.at - restPlace(*before).at) * 0.7f)
                      : rest.at;
      }
    }
    const Vec3 along = rest.turn.conjugate() * (ends[i] - rest.at);
    bone.length = along.norm();
    bone.axis =
        bone.length > 1e-5f ? Vec3(along / bone.length) : Vec3(Vec3::UnitY());
    bone.length = std::max(bone.length, 0.01f);
    ends[i] = rest.at + rest.turn * bone.axis * bone.length;
    bone.down = rest.turn.conjugate() * -Vec3::UnitY();
  }

  shapes.clear();
  allowed.assign(bones.size(), {});
  if (!keepsOffBody)
    return;
  figure = phFigureBodiesOf(const_cast<PhNode3d &>(root), human);
  // What swings is not in its own way.
  std::unordered_set<const PhNode3d *> swinging;
  for (const Bone &bone : bones)
    swinging.insert(bone.node);
  std::erase_if(figure.bodies, [&](const PhFigureBody3d &body) {
    return swinging.contains(body.node);
  });
  shapes.resize(figure.bodies.size());
  for (size_t k = 0; k < shapes.size(); ++k) {
    const PhFigureBody3d &body = figure.bodies[k];
    const Place rest = restPlace(*body.node);
    PhSwingShape shape;
    shape.kind = PhSwingShape::Kind::Capsule;
    shape.size = Vec3(body.radius, body.half, body.radius);
    shape.place.linear() =
        (rest.turn * Quat::FromTwoVectors(Vec3::UnitY(), body.along.toEigen()))
            .toRotationMatrix();
    shape.place.translation() = rest.at + rest.turn * body.center.toEigen();
    shapes[k] = shape;
    Vec3 out;
    for (size_t i = 0; i < bones.size(); ++i)
      allowed[i].push_back(std::min(0.0f, shape.away(ends[i], out) -
                                              std::max(settings.radius, 0.0f)));
  }
}

void PhSwingComponent3d::Impl::placeShapes() {
  for (size_t k = 0; k < shapes.size(); ++k) {
    const PhFigureBody3d &body = figure.bodies[k];
    const Place now = placeOf(body.node->worldMatrix());
    shapes[k].place.linear() =
        (now.turn * Quat::FromTwoVectors(Vec3::UnitY(), body.along.toEigen()))
            .toRotationMatrix();
    shapes[k].place.translation() = now.at + now.turn * body.center.toEigen();
  }
}

PhSwingComponent3d::PhSwingComponent3d() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhSwingComponent3d::~PhSwingComponent3d() { _impl->pose.release(); }

const std::string &PhSwingComponent3d::bones() const { return _impl->names; }
void PhSwingComponent3d::setBones(const std::string &bones) {
  if (_impl->names == bones)
    return;
  _impl->names = bones;
  _impl->letGo();
  notifyPropertyChanged("bones");
}

#define PH_SWING_VALUE(Type, name, Name, field, low)                           \
  Type PhSwingComponent3d::name() const { return _impl->field; }               \
  void PhSwingComponent3d::set##Name(Type value) {                             \
    value = std::max<Type>(value, low);                                        \
    if (_impl->field == value)                                                 \
      return;                                                                  \
    _impl->field = value;                                                      \
    notifyPropertyChanged(#name);                                              \
  }
PH_SWING_VALUE(float, stiffness, Stiffness, settings.stiffness, 0.0f)
PH_SWING_VALUE(float, damping, Damping, settings.damping, 0.0f)
PH_SWING_VALUE(float, mostAngle, MostAngle, settings.mostAngle, 0.0f)
PH_SWING_VALUE(float, radius, Radius, settings.radius, 0.0f)
PH_SWING_VALUE(float, gravity, Gravity, gravity, 0.0f)
PH_SWING_VALUE(float, lag, Lag, lag, 0.0f)
PH_SWING_VALUE(uint32_t, collisionMask, CollisionMask, collisionMask, 0u)
PH_SWING_VALUE(uint32_t, forceMask, ForceMask, forceMask, 0u)
#undef PH_SWING_VALUE

bool PhSwingComponent3d::keepsOffBody() const { return _impl->keepsOffBody; }
void PhSwingComponent3d::setKeepsOffBody(bool keeps) {
  if (_impl->keepsOffBody == keeps)
    return;
  _impl->keepsOffBody = keeps;
  _impl->letGo();
  notifyPropertyChanged("keepsOffBody");
}

int PhSwingComponent3d::boneCount() const {
  return static_cast<int>(_impl->bones.size());
}
PhDiagnostic PhSwingComponent3d::status() const { return _impl->status.get(); }
bool PhSwingComponent3d::hasLiveContent() const { return _impl->isMoving; }
void PhSwingComponent3d::peelPose() { _impl->pose.peel(); }
void PhSwingComponent3d::reset() { _impl->isPlaced = false; }

void PhSwingComponent3d::onUnload() {
  _impl->letGo();
  PhComponent3d::onUnload();
}
void PhSwingComponent3d::onStart() {
  PhComponent3d::onStart();
  _impl->isPlaying = true;
  _impl->isPlaced = false;
  _impl->pending = 0.0;
}
void PhSwingComponent3d::onStop() {
  _impl->isPlaying = false;
  _impl->isPlaced = false;
  _impl->last = {};
  PhComponent3d::onStop();
}
void PhSwingComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  _impl->pending += deltaTime;
}
void PhSwingComponent3d::onEnabledChanged(bool enabled) {
  PhComponent3d::onEnabledChanged(enabled);
  _impl->letGo();
}

void PhSwingComponent3d::lateUpdateContent() {
  Impl &d = *_impl;
  double seconds = 0.0;
  if (d.isPlaying) {
    seconds = std::exchange(d.pending, 0.0);
  } else {
    const auto now = Clock::now();
    if (d.last != Clock::time_point{})
      seconds = std::chrono::duration<double>(now - d.last).count();
    d.last = now;
  }
  sway(seconds);
}

void PhSwingComponent3d::sway(double seconds) {
  Impl &d = *_impl;
  PhNode3d *root = node();
  if (!root)
    return;
  seconds = std::max(seconds, 0.0) + std::exchange(d.left, 0.0);
  if (seconds < kShortestStep && d.isPlaced) {
    d.left = std::exchange(seconds, 0.0);
  }
  const PhScene *scene = root->scene();
  if (const uint64_t key = phFigureKeyOf(*root); !d.isFound || key != d.key) {
    d.key = key;
    d.find(*root);
  }
  if (d.bones.empty()) {
    d.isMoving = false;
    if (d.names.empty())
      d.status.info("No bone is called like hair, a tail or a skirt: write "
                    "the names of those that are to swing.");
    else
      d.status.warning("No bone is called so.");
    return;
  }

  // ── Where the pose under has them ──────────────────────────────────────
  // All of them first: where one is depends on those above it.
  for (const Impl::Bone &bone : d.bones)
    d.pose.under(*bone.node);
  for (Impl::Bone &bone : d.bones) {
    const Place now = placeOf(bone.node->worldMatrix());
    if (bone.parent < 0) {
      const PhNode3d *parent = bone.node->parent();
      bone.above = parent ? placeOf(parent->worldMatrix()) : Place();
    }
    // `head` and `turn` of the one before it are still the pose's.
    const Vec3 heldAt =
        bone.parent < 0 ? bone.above.at : d.bones[bone.parent].head;
    const Quat heldBy =
        bone.parent < 0 ? bone.above.turn : d.bones[bone.parent].turn;
    bone.offset = heldBy.conjugate() * (now.at - heldAt);
    bone.rest = (heldBy.conjugate() * now.turn).normalized();
    bone.head = now.at;
    bone.turn = now.turn;
  }
  const bool isSwung = seconds > 0.0 || !d.isPlaced;
  const Vec3 rootAt = placeOf(root->worldMatrix()).at;
  const auto whole = static_cast<float>(std::min(seconds, kLongestStep));
  // Without a step, how far it went is for the next one.
  const Vec3 went = isSwung ? Vec3(rootAt - std::exchange(d.rootAt, rootAt))
                            : Vec3(Vec3::Zero());
  if (!d.isPlaced || !went.allFinite() ||
      went.norm() > kFastest * std::max(whole, 1.0f / 60.0f)) {
    d.isPlaced = true;
    for (Impl::Bone &bone : d.bones) {
      bone.end.at = bone.head + bone.turn * bone.axis * bone.length;
      bone.end.speed = Vec3::Zero();
      bone.wasAbove = bone.above;
      bone.wasHeld = bone.head;
    }
  } else if (d.lag != 1.0f) {
    // Both ends of it, or it would be turned until its head has come as far.
    const Vec3 along = went * (1.0f - d.lag);
    for (Impl::Bone &bone : d.bones)
      if (bone.parent < 0) {
        bone.end.at += along;
        bone.wasAbove.at += along;
      }
  }

  // ── What acts on them ──────────────────────────────────────────────────
  d.placeShapes();
  std::vector<PhSwingShape> others;
  if (d.collisionMask)
    for (const PhParticleSystem::Collider &collider :
         phCollidersNear(*root, d.collisionMask, PhMatrix4f::Identity())) {
      using Shape = PhParticleSystem::Collider::Shape;
      using Kind = PhSwingShape::Kind;
      if (collider.shape == Shape::Field || collider.shape == Shape::Heights)
        continue;
      PhSwingShape &shape = others.emplace_back();
      shape.kind = collider.shape == Shape::Plane      ? Kind::Plane
                   : collider.shape == Shape::Box      ? Kind::Box
                   : collider.shape == Shape::Cylinder ? Kind::Cylinder
                   : collider.shape == Shape::Capsule  ? Kind::Capsule
                                                       : Kind::Ellipsoid;
      shape.size = collider.size.toEigen();
      const Place place = placeOf(collider.matrix);
      shape.place.linear() = place.turn.toRotationMatrix();
      shape.place.translation() = place.at;
    }
  std::vector<Vec3> push(d.bones.size(), Vec3::Zero());
  if (d.forceMask && scene) {
    const PhForceSampler forces(
        phForcesOn(*root, d.forceMask, PhMatrix4f::Identity()), contentTime());
    for (size_t i = 0; i < d.bones.size(); ++i) {
      const PhSwingEnd &end = d.bones[i].end;
      const PhForceSampler::Pull pull = forces.at(PhVector3f(end.at));
      push[i] =
          pull.push.toEigen() + pull.blow.toEigen() - end.speed * pull.grip;
    }
  }
  std::vector<std::vector<PhSwingTouch>> touches(d.bones.size());
  for (size_t i = 0; i < d.bones.size(); ++i) {
    for (size_t k = 0; k < d.shapes.size(); ++k)
      touches[i].push_back({&d.shapes[k], d.allowed[i][k]});
    for (const PhSwingShape &shape : others)
      touches[i].push_back({&shape, 0.0f});
  }

  // ── On they go ─────────────────────────────────────────────────────────
  const int steps =
      whole > 0.0f
          ? std::max(1,
                     static_cast<int>(std::ceil(whole / kPhSwingStep - 1e-3f)))
          : 0;
  PhSwingSettings calmer = d.settings;
  calmer.damping = std::max(calmer.damping, kLeastDamping);
  // `share` of the way from where the figure was to where it is.
  const auto turnAll = [&](float step, float share) {
    for (size_t i = 0; i < d.bones.size(); ++i) {
      Impl::Bone &bone = d.bones[i];
      const Vec3 heldAt =
          bone.parent >= 0 ? d.bones[bone.parent].head
                           : Vec3(bone.wasAbove.at +
                                  (bone.above.at - bone.wasAbove.at) * share);
      const Quat heldBy =
          bone.parent >= 0 ? d.bones[bone.parent].turn
                           : bone.wasAbove.turn.slerp(share, bone.above.turn);
      bone.head = heldAt + heldBy * bone.offset;
      const Quat rest = heldBy * bone.rest;
      const Vec3 rests = rest * bone.axis;
      if (step > 0.0f) {
        // The first of a row stays behind as the figure moves. The others are
        // taken along by the one before them and turn after it: thrown by it
        // as well, each would swing further than that, and a long row fold up.
        if (bone.parent >= 0)
          bone.end.at += bone.head - bone.wasHeld;
        bone.wasHeld = bone.head;
        // How the model hangs as it was made is what gravity makes of it there.
        const Vec3 pull =
            (-Vec3::UnitY() - rest * bone.down) * (kGravity * d.gravity) +
            push[i];
        phSwing(bone.end, bone.head, rests, bone.length,
                bone.parent < 0 ? d.settings : calmer, pull, touches[i], step);
      }
      const Vec3 to = bone.end.at - bone.head;
      bone.turn =
          to.norm() > 1e-6f
              ? Quat((Quat::FromTwoVectors(rests, to) * rest).normalized())
              : rest;
    }
  };
  if (steps == 0)
    turnAll(0.0f, 1.0f);
  for (int i = 0; i < steps; ++i)
    turnAll(whole / static_cast<float>(steps),
            static_cast<float>(i + 1) / static_cast<float>(steps));
  if (steps > 0)
    for (Impl::Bone &bone : d.bones)
      bone.wasAbove = bone.above;

  float fastest = 0.0f;
  for (Impl::Bone &bone : d.bones) {
    const Quat heldBy =
        bone.parent < 0 ? bone.above.turn : d.bones[bone.parent].turn;
    d.pose.write(
        *bone.node,
        PhQuaternionf(Quat((heldBy.conjugate() * bone.turn).normalized())));
    fastest = std::max(fastest, bone.end.speed.norm());
  }
  if (steps > 0)
    d.isMoving = fastest > kStill;
  d.status.ok(std::format("{} bones swing, in {} {}.", d.bones.size(), d.chains,
                          d.chains == 1 ? "chain" : "chains"));
}

PH_REGISTRATION {
  using C = PhSwingComponent3d;
  PhType<C>("SwingComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "Swinging Parts")
      .typeMeta(PhMeta::PresetCategory, "Kinematics")
      .typeMeta(PhMeta::Description,
                "Swings the bones of a model that hang on it: hair, a tail, a "
                "skirt. Add it to the node that the model is under, and once "
                "more for others that are to swing in another way. A VRM "
                "avatar has its own.")
      .property("bones", &C::bones, &C::setBones)
      .meta(PhMeta::Description,
            "The bones that swing, each with all that is under it, by name: "
            "separated by commas, * for anything, as in Tail, Hair*. Empty for "
            "those that are called like hair, a tail or a skirt.")
      .property("stiffness", &C::stiffness, &C::setStiffness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 10)
      .meta(PhMeta::Description,
            "How strongly they are pulled back: how often they would swing to "
            "and fro, a second. 0 for a string.")
      .property("damping", &C::damping, &C::setDamping)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Description,
            "How soon they stop: at 1 they come back without swinging past.")
      .property("gravity", &C::gravity, &C::setGravity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Description,
            "How much they hang down when the figure leans over. Upright they "
            "hang as the model was made.")
      .property("lag", &C::lag, &C::setLag)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How far they stay behind as the node moves: 0 for not at all, "
            "where it is fast. What the bones do by themselves always counts.")
      .property("mostAngle", &C::mostAngle, &C::setMostAngle)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "degrees")
      .meta(PhMeta::Description,
            "How far each bends from how the animation has it, in degrees.")
      .property("radius", &C::radius, &C::setRadius)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How thick they are to what they hit, in metres.")
      .property("keepsOffBody", &C::keepsOffBody, &C::setKeepsOffBody)
      .meta(PhMeta::Label, "Keep Off The Body")
      .meta(PhMeta::Description,
            "They stay out of the figure, whose shape comes from its meshes.")
      .property("collisionMask", &C::collisionMask, &C::setCollisionMask)
      .meta(PhMeta::Description,
            "The layers of the Colliders they stay out of, a bit for each; 0 "
            "for none. Not out of those that are a mesh or a ground.")
      .property("forceMask", &C::forceMask, &C::setForceMask)
      .meta(PhMeta::Description,
            "Which of the scene's Particle Forces move them, a bit for each "
            "group; 0 for none.")
      .method("reset", &C::reset)
      .meta(PhMeta::Description, "Puts them back to how they rest, still.")
      .method("sway", &C::sway)
      .params({"seconds"})
      .meta(PhMeta::Internal)
      .meta(PhMeta::Description, "On by so many seconds.")
      .readOnlyProperty("boneCount", &C::boneCount)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Transient);
}

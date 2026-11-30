#include "PhVrmSpringBoneComponent3d.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhPoseOverride3d.hpp>
#include "PhVrmComponent3d.hpp"
#include "PhVrmContainer3dResource.hpp"
#include "PhVrmSpring.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <vector>

#include <Eigen/Geometry>

namespace {

using Vec = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;

// A VRM 0.x chain's last bone points on this far past its end.
constexpr double kVirtualTail = 0.07;
// A step longer than this (a stall, the first after a long idle) is taken as
// this: the springs would fly apart.
constexpr double kLongestStep = 1.0 / 20.0;
// Still: no tail moved further than this in a step (metres).
constexpr double kStill = 1e-5;

Eigen::Affine3d worldOf(const PhNode3d &node) {
  return Eigen::Affine3d(node.getWorldMatrix().toEigen().cast<double>());
}

// The rotation of a world matrix, its scale left out.
Quat rotationOf(const Eigen::Affine3d &world) {
  Eigen::Matrix3d m = world.linear();
  for (int c = 0; c < 3; ++c)
    if (m.col(c).norm() > 1e-12)
      m.col(c).normalize();
  return Quat(m).normalized();
}

struct Joint {
  PhRef<PhNode3d> head;
  PhRef<PhNode3d> tail;      // none: VRM 0.x's end, past the head
  PhVrmSpringJoint settings; // the head's
  Vec axis;                  // to the tail, in the head's frame at rest
  double length = 0.0;
  Quat rest;             // the head's own rotation at rest
  Vec current, previous; // the tail, in the chain's centre's frame
};

struct Chain {
  std::vector<Joint> joints;
  std::vector<int> colliders;
  PhRef<PhNode3d> center; // none: the world
};

struct Collider {
  PhRef<PhNode3d> node;
  PhVrmCollider shape;
};

} // namespace

struct PhVrmSpringBoneComponent3d::Impl {
  std::shared_ptr<const PhVrmModel> foundFor;
  std::vector<Chain> chains;
  std::vector<Collider> colliders;
  PhPoseOverride3d pose;
  bool playing = false;
  double pending = 0.0; // scene time not swayed yet
  std::chrono::steady_clock::time_point last{};
  bool moving = false;
  PhStatus status;

  void letGo() {
    pose.release();
    chains.clear();
    colliders.clear();
    foundFor.reset();
    moving = false;
  }

  bool stillThere() const {
    for (const auto &chain : chains)
      for (const auto &joint : chain.joints)
        if (!joint.head.isValid())
          return false;
    return true;
  }

  Eigen::Affine3d centerOf(const Chain &chain) const {
    const PhNode3d *center = chain.center.get();
    return center ? worldOf(*center) : Eigen::Affine3d::Identity();
  }

  void find(PhNode3d &root, const PhVrmContainer3dResource &container,
            const std::shared_ptr<const PhVrmModel> &vrm) {
    letGo();
    foundFor = vrm;
    const auto nodeOf = [&](int source) -> PhNode3d * {
      const std::string path = container.getNodePathOf(source);
      return path.empty() ? nullptr : root.findByPath(path);
    };
    for (const auto &collider : vrm->colliders)
      colliders.push_back({PhRef<PhNode3d>(nodeOf(collider.node)), collider});
    for (const auto &spring : vrm->springs) {
      Chain chain;
      chain.colliders = spring.colliders;
      if (PhNode3d *center = nodeOf(spring.center))
        chain.center = PhRef<PhNode3d>(center);
      for (size_t j = 0; j + 1 < spring.joints.size(); ++j) {
        PhNode3d *head = nodeOf(spring.joints[j].node);
        PhNode3d *tail = nodeOf(spring.joints[j + 1].node);
        if (!head || (!tail && spring.joints[j + 1].node >= 0))
          break;
        Joint joint;
        joint.head = PhRef<PhNode3d>(head);
        joint.tail = PhRef<PhNode3d>(tail);
        joint.settings = spring.joints[j];
        joint.rest = pose.under(*head).toEigen().cast<double>();
        chain.joints.push_back(joint);
      }
      if (!chain.joints.empty())
        chains.push_back(std::move(chain));
    }
    rest();
  }

  // Each tail where its bone rests, still.
  void rest() {
    pose.release();
    for (Chain &chain : chains) {
      const Eigen::Affine3d toCenter = centerOf(chain).inverse();
      for (Joint &joint : chain.joints) {
        PhNode3d *head = joint.head.get();
        const Eigen::Affine3d headWorld = worldOf(*head);
        const Vec headAt = headWorld.translation();
        Vec tailAt;
        if (const PhNode3d *tail = joint.tail.get()) {
          tailAt = worldOf(*tail).translation();
        } else {
          // On past the end, the way the bone before it points.
          const PhNode3d *parent = head->getParent();
          Vec along = parent ? Vec(headAt - worldOf(*parent).translation())
                             : Vec(rotationOf(headWorld) * Vec::UnitY());
          if (along.norm() < 1e-9)
            along = Vec::UnitY();
          tailAt = headAt + along.normalized() * kVirtualTail;
        }
        joint.length = (tailAt - headAt).norm();
        joint.axis = joint.length > 1e-9 ? Vec(rotationOf(headWorld).inverse() *
                                               (tailAt - headAt) / joint.length)
                                         : Vec::UnitY();
        joint.current = joint.previous = toCenter * tailAt;
      }
    }
    moving = false;
  }
};

PhVrmSpringBoneComponent3d::PhVrmSpringBoneComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhVrmSpringBoneComponent3d::~PhVrmSpringBoneComponent3d() {
  _impl->pose.release();
}

PhDiagnostic PhVrmSpringBoneComponent3d::getStatus() const {
  return _impl->status.get();
}

bool PhVrmSpringBoneComponent3d::hasLiveContent() const {
  return _impl->moving;
}

void PhVrmSpringBoneComponent3d::peelPose() { _impl->pose.peel(); }

void PhVrmSpringBoneComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->last = {};
}

void PhVrmSpringBoneComponent3d::onUnload() {
  _impl->letGo();
  PhComponent3d::onUnload();
}

void PhVrmSpringBoneComponent3d::onStart() {
  PhComponent3d::onStart();
  _impl->playing = true;
  _impl->pending = 0.0;
}

void PhVrmSpringBoneComponent3d::onStop() {
  _impl->playing = false;
  _impl->last = {};
  PhComponent3d::onStop();
}

void PhVrmSpringBoneComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  _impl->pending += deltaTime;
}

void PhVrmSpringBoneComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->letGo();
}

void PhVrmSpringBoneComponent3d::lateUpdateContent() {
  Impl &impl = *_impl;
  double dt = 0.0;
  if (impl.playing) {
    dt = impl.pending;
    impl.pending = 0.0;
  } else {
    const auto now = std::chrono::steady_clock::now();
    if (impl.last != std::chrono::steady_clock::time_point{})
      dt = std::chrono::duration<double>(now - impl.last).count();
    impl.last = now;
  }
  sway(std::min(dt, kLongestStep));
}

void PhVrmSpringBoneComponent3d::reset() { _impl->rest(); }

void PhVrmSpringBoneComponent3d::sway(double dt) {
  Impl &impl = *_impl;
  PhNode3d *root = getNode();
  auto *component = root ? root->getComponent<PhVrmComponent3d>() : nullptr;
  auto *container = component ? component->getModel().get() : nullptr;
  const auto vrm = container ? container->getVrm() : nullptr;
  if (!vrm) {
    impl.letGo();
    impl.status.error("No VRM here: this goes on a VRM avatar's root.");
    return;
  }
  if (impl.foundFor != vrm || !impl.stillThere()) {
    impl.find(*root, *container, vrm);
    dt = 0.0; // from rest
  }

  // The colliders where they are now.
  std::vector<PhVrmSpringShape> shapes(impl.colliders.size());
  std::vector<bool> present(impl.colliders.size(), false);
  for (size_t c = 0; c < impl.colliders.size(); ++c) {
    const PhNode3d *node = impl.colliders[c].node.get();
    if (!node)
      continue;
    const Eigen::Affine3d world = worldOf(*node);
    const PhVrmCollider &shape = impl.colliders[c].shape;
    shapes[c].a = world * shape.offset.toEigen().cast<double>();
    shapes[c].b = world * shape.tail.toEigen().cast<double>();
    shapes[c].radius = shape.radius * world.linear().col(0).norm();
    shapes[c].capsule = shape.shape == PhVrmCollider::Shape::Capsule;
    present[c] = true;
  }

  double moved = 0.0;
  size_t joints = 0;
  std::vector<PhVrmSpringShape> touching;
  for (Chain &chain : impl.chains) {
    touching.clear();
    for (int c : chain.colliders)
      if (c >= 0 && static_cast<size_t>(c) < shapes.size() && present[c])
        touching.push_back(shapes[static_cast<size_t>(c)]);
    const Eigen::Affine3d center = impl.centerOf(chain);
    const Eigen::Affine3d toCenter = center.inverse();
    for (Joint &joint : chain.joints) {
      PhNode3d *head = joint.head.get();
      PhNode3d *parent = head->getParent();
      // From where the bones above it ended up this step.
      const Quat parentTurn =
          parent ? rotationOf(worldOf(*parent)) : Quat::Identity();
      const Quat restTurn = parentTurn * joint.rest;
      const Vec headAt = worldOf(*head).translation();
      const Vec current = center * joint.current;
      Vec next = current;
      if (dt > 0.0) {
        next = phVrmSpringStep(headAt, current, center * joint.previous,
                               restTurn * joint.axis, joint.length,
                               joint.settings, dt, touching);
        joint.previous = joint.current;
        joint.current = toCenter * next;
        moved = std::max(moved, (next - current).norm());
      }
      const Vec from = restTurn * joint.axis;
      const Vec to = next - headAt;
      const Quat turned = to.norm() > 1e-12
                              ? Quat::FromTwoVectors(from, to) * restTurn
                              : restTurn;
      impl.pose.under(*head);
      impl.pose.write(
          *head,
          PhQuaternionf(
              Quat(parentTurn.inverse() * turned).normalized().cast<float>()));
      ++joints;
    }
  }
  if (dt > 0.0)
    impl.moving = moved > kStill;
  impl.status.ok(std::format("{} springs, {} bones, {} colliders.",
                             impl.chains.size(), joints,
                             impl.colliders.size()));
}

PH_REGISTRATION {
  PhType<PhVrmSpringBoneComponent3d>("VrmSpringBoneComponent3d")
      .module("VRM")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::RequiresComponents, "VrmComponent3d")
      .type_meta(PhMeta::Unique, true)
      .type_meta(
          PhMeta::Description,
          "Sways a VRM avatar's spring bones -- hair, a skirt, a tail -- "
          "as VRM's own verlet does, kept out of its colliders.")
      .method("reset", &PhVrmSpringBoneComponent3d::reset)
      .meta(PhMeta::Description,
            "Puts every bone back where it rests, still: after the avatar was "
            "moved a long way at once.")
      .method("sway", &PhVrmSpringBoneComponent3d::sway)
      .params({"dt"})
      .meta(PhMeta::Internal, true)
      .meta(PhMeta::Description,
            "Sways the bones on by dt seconds; 0 holds them where they are.")
      .readonly_property("status", &PhVrmSpringBoneComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}

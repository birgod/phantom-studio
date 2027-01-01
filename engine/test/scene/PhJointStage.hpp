#pragma once

#include <physics/PhPhysicsWorld.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// Joints that stop and that drag, as each physics engine has to have them: the
// same way round everywhere, and however the two stand when they are made.
namespace PhJointStage {

using Quat = Eigen::Quaternionf;
using Vec3 = Eigen::Vector3f;
using Make = std::function<std::unique_ptr<PhPhysicsWorld>()>;

inline Quat turned(float angle, const Vec3 &axis) {
  return Quat(Eigen::AngleAxisf(angle, axis.normalized()));
}

// An arm that hangs off a post, each turned some way, without weight.
struct Arm {
  std::shared_ptr<PhPhysicsSceneSnapshot> told =
      std::make_shared<PhPhysicsSceneSnapshot>();
  PhPhysicsWriteBack last;
  const Quat post = turned(0.7f, {1, 2, 3});
  const Quat zero = turned(1.1f, {-2, 1, 0.5f});
  const Vec3 axis = Vec3(1, 1, 0).normalized(); // in the arm's frame

  explicit Arm(PhPhysicsJointType type, const Quat &fromZero) {
    told->world.gravity = {0.0f, 0.0f, 0.0f};
    PhCollisionShapeDesc shape;
    shape.shapeId = "ball";
    shape.type = PhCollisionShapeType::Sphere;
    shape.radius = 0.2f;
    told->shapes.push_back(shape);
    addBody("post", post, PhPhysicsBodyMotion::Static);
    addBody("arm", post * zero * fromZero, PhPhysicsBodyMotion::Dynamic);
    // One is in the other, and not all let what is joined to the ground off.
    arm().collisionExclusions = {"post"};
    PhPhysicsJointDesc joint;
    joint.jointId = "joint";
    joint.bodyId = "arm";
    joint.connectedBodyId = "post";
    joint.type = type;
    joint.axis = PhVector3f(axis);
    joint.zero = PhQuaternionf(zero);
    told->joints.push_back(joint);
  }
  void addBody(const std::string &id, const Quat &rotation,
               PhPhysicsBodyMotion motion, const Vec3 &at = Vec3::Zero()) {
    PhPhysicsBodyDesc body;
    body.bodyId = body.nodeId = id;
    body.motion = motion;
    body.sleepEnabled = false;
    body.worldTransform =
        PhTransformf(PhVector3f(at), PhQuaternionf(Quat(rotation)));
    body.localTransform = body.worldTransform;
    told->bodies.push_back(body);
    PhPhysicsColliderDesc collider;
    collider.colliderId = id + " shape";
    collider.nodeId = collider.bodyId = id;
    collider.shapeId = "ball";
    told->colliders.push_back(collider);
  }
  PhPhysicsJointDesc &joint() { return told->joints.front(); }
  PhPhysicsBodyDesc &arm() { return told->bodies[1]; }

  void spin(const Vec3 &inTheWorld) {
    arm().angularVelocity = PhVector3f(inTheWorld);
    told->kicks = {{"arm", {0.0f, 0.0f, 0.0f}, PhVector3f(inTheWorld)}};
  }
  // The arm's axis, in the world.
  Vec3 worldAxis() const {
    return told->bodies[1].worldTransform.rotation().toEigen() * axis;
  }
  void play(PhPhysicsWorld &solver, double seconds) {
    constexpr double kStep = 1.0 / 60.0;
    for (int i = 0; i < static_cast<int>(seconds / kStep + 0.5); ++i) {
      solver.syncFromScene(*told);
      told->kicks.clear();
      solver.step(kStep);
      last.clear();
      solver.writeBack(last);
      for (const PhPhysicsBodyWriteBack &result : last.bodies)
        for (PhPhysicsBodyDesc &body : told->bodies)
          if (body.bodyId == result.bodyId &&
              body.motion == PhPhysicsBodyMotion::Dynamic) {
            body.worldTransform = result.worldTransform;
            body.localTransform = result.worldTransform;
            body.linearVelocity = result.linearVelocity;
            body.angularVelocity = result.angularVelocity;
          }
    }
  }
  // How the arm is turned from where it stands at 0.
  Quat fromZero() const {
    Quat turn = zero.conjugate() * post.conjugate() *
                told->bodies[1].worldTransform.rotation().toEigen();
    if (turn.w() < 0.0f)
      turn.coeffs() *= -1.0f;
    return turn.normalized();
  }
  float twist() const {
    const Quat turn = fromZero();
    return 2.0f * std::atan2(turn.vec().dot(axis), turn.w());
  }
  float swing() const {
    return std::acos(std::clamp(axis.dot(fromZero() * axis), -1.0f, 1.0f));
  }
};

// Like a knee: it starts bent, and goes as far as its limits either way, also
// once the world was built anew while it was somewhere between.
inline void bendsOneWay(const Make &make) {
  constexpr float kStarts = 0.5f;
  for (const float way : {1.0f, -1.0f}) {
    SCOPED_TRACE(way);
    const auto solver = make();
    Arm arm(PhPhysicsJointType::Hinge,
            turned(kStarts, Vec3(1, 1, 0).normalized()));
    arm.joint().lowerLimit = 0.0f;
    arm.joint().upperLimit = 1.5f;
    arm.spin(arm.worldAxis() * way * 1.0f);
    arm.play(*solver, 0.2);
    EXPECT_NEAR(arm.twist(), kStarts + 0.2f * way, 0.05f);
    arm.addBody("other", Quat::Identity(), PhPhysicsBodyMotion::Static,
                {5, 0, 0});
    for (int again = 0; again < 30; ++again) {
      arm.spin(arm.worldAxis() * way * 2.0f);
      arm.play(*solver, 0.1);
    }
    EXPECT_NEAR(arm.twist(), way > 0.0f ? 1.5f : 0.0f, 0.12f);
    EXPECT_LT(arm.swing(), 0.05f);
  }
}

// Like a shoulder: as far to all sides, and as far about itself.
inline void swingsSoFar(const Make &make, bool hasTwistLimit) {
  const Vec3 axis = Vec3(1, 1, 0).normalized();
  const Vec3 across = Vec3(1, -1, 0).normalized();
  for (const Vec3 &about : {across, Vec3(-across), Vec3(axis.cross(across))}) {
    SCOPED_TRACE(about.transpose());
    const auto solver = make();
    Arm arm(PhPhysicsJointType::Ball, turned(0.3f, about));
    arm.joint().swingLimit = 0.8f;
    arm.joint().twistLimit = 0.4f;
    EXPECT_NEAR(arm.swing(), 0.3f, 1e-3f);
    const auto push = [&] {
      arm.spin(arm.arm().worldTransform.rotation().toEigen() * about * 2.0f);
    };
    push();
    arm.play(*solver, 0.1);
    EXPECT_NEAR(arm.swing(), 0.5f, 0.05f);
    for (int again = 0; again < 20; ++again) {
      push();
      arm.play(*solver, 0.1);
    }
    EXPECT_NEAR(arm.swing(), 0.8f, 0.12f);
  }
  if (!hasTwistLimit)
    return;
  for (const float way : {1.0f, -1.0f}) {
    const auto solver = make();
    Arm arm(PhPhysicsJointType::Ball, Quat::Identity());
    arm.joint().swingLimit = 0.8f;
    arm.joint().twistLimit = 0.4f;
    for (int again = 0; again < 20; ++again) {
      arm.spin(arm.worldAxis() * way * 2.0f);
      arm.play(*solver, 0.1);
    }
    EXPECT_NEAR(arm.twist(), 0.4f * way, 0.1f);
  }
}

// What turns is held back by so much for how fast it turns.
inline void drags(const Make &make) {
  constexpr float kInertia = 0.4f * 1.0f * 0.2f * 0.2f;
  for (const auto type :
       {PhPhysicsJointType::Hinge, PhPhysicsJointType::Ball}) {
    SCOPED_TRACE(static_cast<int>(type));
    for (const float rate : {0.0f, 2.0f}) { // a second
      const auto solver = make();
      Arm arm(type, Quat::Identity());
      arm.joint().damping = rate * kInertia;
      arm.spin(arm.worldAxis() * 1.0f);
      arm.play(*solver, 0.5);
      EXPECT_NEAR(arm.arm().angularVelocity.norm(), std::exp(-rate * 0.5f),
                  0.06f);
    }
  }
}

} // namespace PhJointStage

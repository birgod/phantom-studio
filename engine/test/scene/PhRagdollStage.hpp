#pragma once

#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhRef.hpp>
#include <physics/PhPhysicsWorld.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPhysicsMaterialResource.hpp>
#include <scene/3d/PhFigureBodies3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRagdollComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// A person made of boxes that falls, and a physics engine that works it out:
// what each of the plugins has to come to.
namespace PhRagdollStage {

using Vec3 = Eigen::Vector3f;
using Bone = PhHumanoidBone;

// 1.75 m, arms out, facing -Z as an imported one does: its left is at +X.
struct Person {
  PhNode3d *root = nullptr;
  std::map<std::string, PhNode3d *> bones;
  std::shared_ptr<PhRagdollComponent3d> ragdoll =
      std::make_shared<PhRagdollComponent3d>();

  PhNode3d *bone(const std::string &name, PhNode3d *parent, const Vec3 &at,
                 const Vec3 &from, const Vec3 &to) {
    PhNode3d *node = parent->createChild(name);
    node->transform().setPosition(PhVector3f(at));
    bones[name] = node;
    auto mesh = std::make_shared<PhMeshComponent3d>();
    const Vec3 size = to - from;
    mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z()))));
    PhNode3d *flesh = node->createChild(name + " flesh");
    flesh->transform().setPosition(PhVector3f(Vec3((from + to) * 0.5f)));
    flesh->addComponent(mesh);
    return node;
  }
  explicit Person(PhScene3d &scene, const PhVector3f &at = {0, 0, 0}) {
    root = scene.createNode("Person");
    root->transform().setPosition(at);
    PhNode3d *hips = bone("Hips", root, {0, 0.95f, 0}, {-0.16f, -0.08f, -0.1f},
                          {0.16f, 0.1f, 0.1f});
    PhNode3d *spine = bone("Spine", hips, {0, 0.1f, 0}, {-0.14f, 0, -0.09f},
                           {0.14f, 0.17f, 0.09f});
    PhNode3d *chest = bone("Chest", spine, {0, 0.17f, 0}, {-0.16f, 0, -0.11f},
                           {0.16f, 0.26f, 0.11f});
    PhNode3d *neck = bone("Neck", chest, {0, 0.26f, 0}, {-0.05f, 0, -0.05f},
                          {0.05f, 0.08f, 0.05f});
    bone("Head", neck, {0, 0.08f, 0}, {-0.08f, 0, -0.1f}, {0.08f, 0.2f, 0.1f});
    for (const float side : {1.0f, -1.0f}) {
      const std::string name = side > 0.0f ? "Left" : "Right";
      const auto out = [&](float from, float to, float thick, float y = 0.0f) {
        return std::pair(
            Vec3(std::min(side * from, side * to), y - thick, -thick),
            Vec3(std::max(side * from, side * to), y + thick, thick));
      };
      const auto [a0, a1] = out(0.0f, 0.27f, 0.045f);
      PhNode3d *upper =
          bone(name + "UpperArm", chest, {side * 0.19f, 0.2f, 0}, a0, a1);
      const auto [b0, b1] = out(0.0f, 0.25f, 0.035f);
      PhNode3d *lower =
          bone(name + "LowerArm", upper, {side * 0.27f, 0, 0}, b0, b1);
      const auto [c0, c1] = out(0.0f, 0.16f, 0.025f);
      bone(name + "Hand", lower, {side * 0.25f, 0, 0}, c0, c1);
      PhNode3d *thigh = bone(name + "UpperLeg", hips, {side * 0.1f, -0.05f, 0},
                             {-0.07f, -0.42f, -0.07f}, {0.07f, 0, 0.07f});
      PhNode3d *shin = bone(name + "LowerLeg", thigh, {0, -0.42f, 0},
                            {-0.05f, -0.4f, -0.05f}, {0.05f, 0, 0.05f});
      bone(name + "Foot", shin, {0, -0.4f, 0}, {-0.045f, -0.08f, -0.18f},
           {0.045f, 0, 0.06f});
    }
    root->addComponent(ragdoll);
  }
  Vec3 at(const std::string &name) const {
    return bones.at(name)->worldMatrix().toEigen().topRightCorner<3, 1>();
  }
  // How far a knee or an elbow is bent, by where the bones point: more than 0
  // the way it should, by which way the figure faces.
  float bent(const std::string &side, bool isLeg) const {
    const std::string part = isLeg ? "Leg" : "Arm";
    const Vec3 upper = at(side + "Lower" + part) - at(side + "Upper" + part);
    const Vec3 lower =
        at(side + (isLeg ? "Foot" : "Hand")) - at(side + "Lower" + part);
    // Across the upper one, as it is turned: forward is -Z in its frame.
    const Vec3 forward = bones.at(side + "Upper" + part)
                             ->worldMatrix()
                             .toEigen()
                             .topLeftCorner<3, 3>() *
                         Vec3(0, 0, -1);
    const Vec3 along = upper.normalized();
    return std::atan2(lower.dot(isLeg ? Vec3(-forward) : forward),
                      lower.dot(along));
  }
};

struct Stage {
  std::shared_ptr<PhScene3d> scene = std::make_shared<PhScene3d>();
  std::shared_ptr<PhPhysicsWorldComponent3d> world =
      std::make_shared<PhPhysicsWorldComponent3d>();
  PhPhysicsWriteBack last;
  double longest = 0.0, whole = 0.0;
  int steps = 0;

  Stage() { scene->createNode("World")->addComponent(world); }

  std::shared_ptr<PhRigidBodyComponent3d>
  add(PhCollisionShapeType type, const PhVector3f &size, const PhVector3f &at,
      PhPhysicsBodyMotion motion, float mass = 1.0f) {
    PhNode3d *node = scene->createNode("Thing");
    node->transform().setPosition(at);
    auto shape = std::make_shared<PhCollisionShapeResource>();
    shape->setShapeType(type);
    shape->setRadius(size.x() * 0.5f);
    shape->setHalfExtents(size * 0.5f);
    auto collider = std::make_shared<PhColliderComponent3d>();
    collider->setShape(PhRef<PhCollisionShapeResource>(shape));
    auto body = std::make_shared<PhRigidBodyComponent3d>();
    body->setMotionType(motion);
    body->setMass(mass);
    node->addComponent(body);
    node->addComponent(collider);
    return body;
  }
  void ground() {
    add(PhCollisionShapeType::Box, {40.0f, 1.0f, 40.0f}, {0.0f, -0.5f, 0.0f},
        PhPhysicsBodyMotion::Static)
        ->node()
        ->getComponent<PhColliderComponent3d>()
        ->setMaterial(PhRef<PhPhysicsMaterialResource>(
            std::make_shared<PhPhysicsMaterialResource>()));
  }
  template <typename Each>
  void play(PhPhysicsWorld &solver, double seconds, const Each &each) {
    constexpr double kStep = 1.0 / 60.0;
    if (!scene->isRunning())
      scene->start();
    for (int i = 0; i < static_cast<int>(seconds / kStep + 0.5); ++i) {
      each(i * kStep);
      scene->step(kStep);
      const auto told = scene->buildPhysicsSnapshot(world.get());
      const auto from = std::chrono::steady_clock::now();
      solver.syncFromScene(told);
      solver.step(kStep);
      last.clear();
      solver.writeBack(last);
      const double took = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - from)
                              .count();
      longest = std::max(longest, took);
      whole += took;
      ++steps;
      scene->applyPhysicsWriteBack(last);
      scene->updateContent();
    }
  }
  void play(PhPhysicsWorld &solver, double seconds) {
    play(solver, seconds, [](double) {});
  }
};

// It goes down and comes to rest, in one piece and with no joint bent the wrong
// way.
// Suddenly, it is as fast as it was thrown over.
inline void fallsDown(PhPhysicsWorld &solver, bool suddenly) {
  Stage stage;
  stage.ground();
  Person person(*stage.scene, {1, 0, 2});
  stage.play(solver, 0.2);
  EXPECT_EQ(person.ragdoll->bodyCount(), 16);
  EXPECT_NEAR(person.at("Head").y(), 1.56f, 1e-3f);
  // Leaning, or it might stand.
  person.root->transform().setRotation(PhQuaternionf(
      Eigen::Quaternionf(Eigen::AngleAxisf(0.15f, Vec3::UnitX()))));
  if (!suddenly)
    stage.play(solver, 0.2);
  person.ragdoll->fall();
  float least = 1e9f, most = -1e9f;
  for (int i = 0; i < 30; ++i) {
    stage.play(solver, 0.1);
    for (const char *side : {"Left", "Right"})
      for (const bool isLeg : {true, false}) {
        const float bent = person.bent(side, isLeg);
        least = std::min(least, bent);
        most = std::max(most, bent);
      }
  }
  // An arm may still be on its way down by then, or not, as the numbers fall.
  stage.play(solver, 2.0);
  std::printf("  down: head at %.2f, hips at %.2f, bent %.2f to %.2f, %.2f ms "
              "a step, %.2f at most\n",
              person.at("Head").y(), person.at("Hips").y(), least, most,
              stage.whole / stage.steps, stage.longest);
  EXPECT_GT(least, -0.35f);
  EXPECT_LT(most, 2.7f);
  EXPECT_LT(person.at("Hips").y(), 0.45f);
  EXPECT_LT(person.at("Head").y(), 0.6f);
  ASSERT_GE(stage.last.bodies.size(), 16u);
  for (const PhPhysicsBodyWriteBack &body : stage.last.bodies) {
    const Vec3 at = body.worldTransform.position().toEigen();
    ASSERT_TRUE(at.allFinite());
    if (body.bodyId.find('#') == std::string::npos)
      continue;
    EXPECT_GT(at.y(), -0.05f);
    EXPECT_LT(std::hypot(at.x() - 1.0f, at.z() - 2.0f), 2.5f);
    EXPECT_LT(body.linearVelocity.norm(), 0.5f);
  }
  // What shows is where the bodies are.
  const auto &figure = person.ragdoll->figure();
  for (size_t i = 0; i < figure.bodies.size(); ++i)
    for (const PhPhysicsBodyWriteBack &body : stage.last.bodies)
      if (body.bodyId.find("#" + std::to_string(i) + ".") !=
          std::string::npos) {
        const Vec3 shown = figure.bodies[i]
                               .node->worldMatrix()
                               .toEigen()
                               .topRightCorner<3, 1>();
        EXPECT_LT((shown - body.worldTransform.position().toEigen()).norm(),
                  0.06f);
      }
  stage.scene->stop();
  EXPECT_FALSE(person.ragdoll->isDown());
  EXPECT_NEAR((person.at("Head") - person.at("Hips")).norm(), 0.61f, 0.01f);
}

// Up, it is in the way; struck hard enough it goes down the way it is pushed.
inline void fallsWhenHit(PhPhysicsWorld &solver, bool hard) {
  Stage stage;
  stage.ground();
  Person person(*stage.scene);
  person.ragdoll->setFallsWhenHit(20.0f);
  const float speed = hard ? 12.0f : 3.0f;
  const auto ball =
      stage.add(PhCollisionShapeType::Sphere, {0.25f, 0.25f, 0.25f},
                {0.0f, 1.3f, -1.0f}, PhPhysicsBodyMotion::Dynamic, 5.0f);
  ball->setLinearVelocity({0.0f, 0.0f, speed});
  ball->setGravityScale(0.0f);
  stage.play(solver, 1.0);
  EXPECT_EQ(person.ragdoll->falls(), hard);
  EXPECT_LT(ball->node()->transform().position().z(), 0.0f);
  if (!hard) {
    EXPECT_NEAR(person.at("Head").y(), 1.56f, 1e-3f);
    return;
  }
  EXPECT_GT(person.at("Chest").z(), 0.3f);
  EXPECT_LT(person.at("Head").y(), 1.2f);
}

// Moving as it falls it goes on so, all of it; then it gets up where it lies.
inline void goesOnAndGetsUp(PhPhysicsWorld &solver) {
  Stage stage;
  stage.ground();
  Person person(*stage.scene, {0, 1, 0});
  const auto run = [&](double) {
    PhVector3f at = person.root->transform().position();
    at.x() += 3.0f / 60.0f;
    person.root->transform().setPosition(at);
  };
  stage.play(solver, 0.5, run);
  EXPECT_NEAR(person.at("Hips").x(), 1.5f, 1e-3f);
  person.ragdoll->fall();
  stage.play(solver, 0.3);
  EXPECT_NEAR(person.at("Hips").x(), 2.4f, 0.15f);
  EXPECT_NEAR(person.at("Chest").x(), 2.4f, 0.2f);
  EXPECT_NEAR(person.at("LeftFoot").x(), 2.5f, 0.25f);
  stage.play(solver, 2.0);
  const Vec3 lies = person.at("Hips");
  EXPECT_LT(lies.y(), 0.5f);

  person.ragdoll->standUp();
  stage.play(solver, 1.0 / 60.0);
  EXPECT_TRUE(person.ragdoll->isDown());
  EXPECT_LT((person.at("Hips") - lies).norm(), 0.05f);
  stage.play(solver, 1.0);
  EXPECT_FALSE(person.ragdoll->isDown());
  const Vec3 stands = person.at("Hips");
  EXPECT_NEAR(stands.y(), 1.95f, 1e-3f); // as high as its node
  EXPECT_NEAR(stands.x(), lies.x(), 0.02f);
  EXPECT_NEAR(stands.z(), lies.z(), 0.02f);
  EXPECT_NEAR(person.at("Head").y(), 2.56f, 1e-3f);
  EXPECT_NEAR(person.bent("Left", true), 0.0f, 1e-3f);

  // And once more. It may come down on its feet.
  person.ragdoll->fall();
  stage.play(solver, 1.5);
  EXPECT_LT(person.at("Hips").y(), 1.2f);
}

} // namespace PhRagdollStage

#pragma once

#include <core/PhBreakPattern.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhRef.hpp>
#include <physics/PhPhysicsWorld.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRebuildComponents3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhCopyBodiesComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Joints that give way and pieces that are glued, and a physics engine that
// works them out: what each of the plugins has to come to.
namespace PhBreakStage {

using Motion = PhPhysicsBodyMotion;
using JointType = PhPhysicsJointType;
constexpr float kPi = 3.14159265f;

struct Thing {
  PhNode3d *node = nullptr;
  std::shared_ptr<PhRigidBodyComponent3d> body;
  PhVector3f at() const { return node->transform().position(); }
};

struct Stage {
  std::shared_ptr<PhScene3d> scene = std::make_shared<PhScene3d>();
  std::shared_ptr<PhPhysicsWorldComponent3d> world =
      std::make_shared<PhPhysicsWorldComponent3d>();
  PhPhysicsWriteBack last;
  double longest = 0.0;

  Stage() { scene->createNode("World")->addComponent(world); }

  Thing add(PhCollisionShapeType type, const PhVector3f &sizes,
            const PhVector3f &at, Motion motion = Motion::Dynamic,
            float mass = 1.0f) {
    Thing thing;
    thing.node = scene->createNode("Thing");
    thing.node->transform().setPosition(at);
    auto shape = std::make_shared<PhCollisionShapeResource>();
    shape->setShapeType(type);
    shape->setRadius(sizes.x() * 0.5f);
    shape->setHalfExtents(sizes * 0.5f);
    auto collider = std::make_shared<PhColliderComponent3d>();
    collider->setShape(PhRef<PhCollisionShapeResource>(shape));
    thing.body = std::make_shared<PhRigidBodyComponent3d>();
    thing.body->setMotionType(motion);
    thing.body->setMass(mass);
    thing.node->addComponent(thing.body);
    thing.node->addComponent(collider);
    return thing;
  }
  Thing ground() {
    return add(PhCollisionShapeType::Box, {40.0f, 1.0f, 40.0f},
               {0.0f, -0.5f, 0.0f}, Motion::Static);
  }
  static std::shared_ptr<PhJointComponent3d> join(const Thing &thing,
                                                  const Thing &to,
                                                  JointType type,
                                                  const PhVector3f &anchor) {
    auto joint = std::make_shared<PhJointComponent3d>();
    joint->setJointType(type);
    joint->setConnectedBody(PhRef<PhRigidBodyComponent3d>(to.body));
    joint->setAnchor(anchor);
    joint->setAxis({0.0f, 0.0f, 1.0f});
    thing.node->addComponent(joint);
    return joint;
  }

  void play(PhPhysicsWorld &solver, double seconds) {
    constexpr double kStep = 1.0 / 60.0;
    if (!scene->isRunning())
      scene->start();
    const int steps = static_cast<int>(seconds / kStep + 0.5);
    for (int i = 0; i < steps; ++i) {
      scene->step(kStep);
      const auto told = scene->buildPhysicsSnapshot(world.get());
      const auto from = std::chrono::steady_clock::now();
      solver.syncFromScene(told);
      solver.step(kStep);
      last.clear();
      solver.writeBack(last);
      longest = std::max(longest, std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - from)
                                      .count());
      scene->applyPhysicsWriteBack(last);
    }
  }
};

// ── Joints ───────────────────────────────────────────────────────────────

// Hung on something it takes what the thing weighs, and gives way when that is
// more than it can.
inline void givesWayToWeight(PhPhysicsWorld &solver, JointType type) {
  SCOPED_TRACE(static_cast<int>(type));
  Stage stage;
  const Thing hook = stage.add(PhCollisionShapeType::Sphere, {0.1f, 0.1f, 0.1f},
                               {0, 3, 0}, Motion::Static);
  const Thing ball = stage.add(PhCollisionShapeType::Sphere, {0.2f, 0.2f, 0.2f},
                               {0, 2.5f, 0}, Motion::Dynamic, 2.0f);
  const auto joint = Stage::join(ball, hook, type, {0.0f, 0.5f, 0.0f});
  joint->setBreakForce(40.0f);
  stage.play(solver, 1.0);
  ASSERT_EQ(stage.last.joints.size(), 1u);
  EXPECT_NEAR(stage.last.joints[0].force, 2.0f * 9.81f, 1.0f);
  EXPECT_FALSE(joint->isBroken());
  EXPECT_NEAR(ball.at().y(), 2.5f, 0.02f);

  joint->setBreakForce(10.0f);
  stage.play(solver, 0.5);
  EXPECT_TRUE(joint->isBroken());
  EXPECT_LT(ball.at().y(), 2.0f);
  stage.scene->stop();
  EXPECT_FALSE(joint->isBroken());
}

// Held out at an end, it is bent by what that weighs.
inline void givesWayToBending(PhPhysicsWorld &solver) {
  Stage stage;
  const Thing wall = stage.add(PhCollisionShapeType::Box, {0.1f, 1, 1},
                               {-0.6f, 2, 0}, Motion::Static);
  const Thing beam =
      stage.add(PhCollisionShapeType::Box, {1, 0.1f, 0.1f}, {0, 2, 0});
  const auto joint =
      Stage::join(beam, wall, JointType::Fixed, {-0.5f, 0.0f, 0.0f});
  joint->setBreakTorque(20.0f);
  stage.play(solver, 1.0);
  EXPECT_FALSE(joint->isBroken());
  joint->setBreakTorque(2.0f);
  stage.play(solver, 0.5);
  EXPECT_TRUE(joint->isBroken());
  EXPECT_LT(beam.at().y(), 1.8f);
}

// Where one of a chain gives way, the others go on from where they are, and
// know how far they may still go.
inline void leavesTheOthersAsTheyAre(PhPhysicsWorld &solver) {
  Stage stage;
  const Thing hook = stage.add(PhCollisionShapeType::Sphere, {0.1f, 0.1f, 0.1f},
                               {0, 3, 0}, Motion::Static);
  const Thing one =
      stage.add(PhCollisionShapeType::Box, {0.8f, 0.05f, 0.05f}, {0.5f, 3, 0});
  const Thing two =
      stage.add(PhCollisionShapeType::Box, {0.8f, 0.05f, 0.05f}, {1.5f, 3, 0});
  const auto first =
      Stage::join(one, hook, JointType::Hinge, {-0.5f, 0.0f, 0.0f});
  first->setLowerLimit(-0.5f);
  first->setUpperLimit(0.5f);
  first->setDamping(1.0f);
  const auto second =
      Stage::join(two, one, JointType::Hinge, {-0.5f, 0.0f, 0.0f});
  // Not all of them damp a hinge that may turn all the way round.
  two.body->setAngularDamping(3.0f);
  stage.play(solver, 3.0);
  const float before = one.at().y();
  EXPECT_NEAR(before, 3.0f - 0.5f * std::sin(0.5f), 0.02f);

  second->breakNow();
  stage.play(solver, 0.5);
  EXPECT_LT(two.at().y(), 1.7f);
  EXPECT_NEAR(one.at().y(), before, 0.02f);

  // It holds again where it is by now, and not where it was.
  const PhVector3f fallen = two.at();
  second->mend();
  stage.play(solver, 1.0 / 60.0);
  EXPECT_LT((two.at() - fallen).norm(), 0.4f);
}

// Joined, two go through each other; no more once that is broken.
inline void whatBrokeOffIsMet(PhPhysicsWorld &solver) {
  Stage stage;
  stage.ground();
  const Thing table = stage.add(PhCollisionShapeType::Box, {1, 0.5f, 1},
                                {0, 0.25f, 0}, Motion::Dynamic, 20.0f);
  const Thing ball =
      stage.add(PhCollisionShapeType::Box, {0.2f, 0.2f, 0.2f}, {0, 1.5f, 0});
  const auto joint =
      Stage::join(ball, table, JointType::Fixed, {0.0f, -1.0f, 0.0f});
  stage.play(solver, 0.5);
  EXPECT_NEAR(ball.at().y(), 1.5f, 0.05f);
  joint->breakNow();
  stage.play(solver, 1.5);
  EXPECT_NEAR(ball.at().y(), 0.6f, 0.05f);
}

// ── Glue ─────────────────────────────────────────────────────────────────

struct Whole : Stage {
  std::shared_ptr<PhMeshFractureComponent3d> fracture =
      std::make_shared<PhMeshFractureComponent3d>();
  std::shared_ptr<PhMeshCopiesComponent3d> copies =
      std::make_shared<PhMeshCopiesComponent3d>();
  std::shared_ptr<PhCopyBodiesComponent3d> bodies =
      std::make_shared<PhCopyBodiesComponent3d>();
  std::shared_ptr<PhRigidBodyComponent3d> rigid =
      std::make_shared<PhRigidBodyComponent3d>();
  PhNode3d *source = nullptr;
  PhNode3d *node = nullptr;

  // In pieces, each of `mass`.
  Whole(const PhVector3f &sizes, const PhVector3f &at, PhBreakKind kind,
        int count, float mass) {
    source = scene->createNode("Source");
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(sizes.x(), sizes.y(), sizes.z()))));
    source->addComponent(mesh);
    fracture->changePattern(&PhBreakPattern::kind, kind, "pattern");
    fracture->changePattern(&PhBreakPattern::count, count, "count");
    source->addComponent(fracture);
    source->transform().setPosition(at);
    node = scene->createNode("Pieces");
    node->transform().setPosition(at);
    copies->change(&PhMeshCopySettings::layout, PhMeshCopyLayout::Pieces,
                   "layout");
    copies->setSource(PhRef<PhNode3d>(source));
    node->addComponent(copies);
    rigid->setMass(mass);
    node->addComponent(rigid);
    bodies->setShape(PhCopyBodyShape::Hull);
    node->addComponent(bodies);
  }
  void tell(const char *what) const {
    std::printf("  %s: %d pieces in %d lumps, %.2f ms at most a step\n", what,
                bodies->bodyCount(), bodies->lumpCount(), longest);
  }
  // Those in the world, by how far they fell.
  int fallenBelow(float y) const {
    const auto drawn = bodies->drawn();
    return drawn
               ? static_cast<int>(std::ranges::count_if(
                     *drawn,
                     [&](const PhMeshCopy &copy) { return copy.rows[7] < y; }))
               : 0;
  }
};

// A wall that a ball is shot at at 12 m/s: too weak a blow leaves it whole, and
// one that breaks it goes on through it, at `left` or more.
inline void aBallGoesThroughAWall(PhPhysicsWorld &solver, bool breaks,
                                  float left = 4.0f) {
  Whole stage({2, 1, 0.1f}, {0, 0.5f, 0}, PhBreakKind::Even, 60, 0.5f);
  stage.ground();
  stage.bodies->setHold(PhCopyBodyHold::Bottom);
  stage.bodies->setStrength(breaks ? 8.0f : 4000.0f);
  const Thing ball = stage.add(PhCollisionShapeType::Sphere, {0.3f, 0.3f, 0.3f},
                               {0, 0.6f, 1.5f}, Motion::Dynamic, 4.0f);
  ball.body->setLinearVelocity({0.0f, 0.0f, -12.0f});
  stage.play(solver, 1.0 / 60.0);
  EXPECT_EQ(stage.bodies->lumpCount(), 1);
  EXPECT_GT(stage.bodies->bodyCount(), 50);
  stage.play(solver, 0.4);
  stage.tell(breaks ? "broken" : "whole");
  std::printf("  the ball is at %.2f with %.2f m/s\n", ball.at().z(),
              ball.body->linearVelocity().z());
  if (!breaks) {
    EXPECT_EQ(stage.bodies->lumpCount(), 1);
    EXPECT_GT(ball.at().z(), 0.1f);
    return;
  }
  EXPECT_GT(stage.bodies->lumpCount(), 5);
  EXPECT_LT(stage.bodies->lumpCount(), stage.bodies->bodyCount());
  EXPECT_LT(ball.at().z(), -0.05f - 0.2f * left);
  EXPECT_LT(ball.body->linearVelocity().z(), -left);
}

// Let fall, it is one body until it meets the ground.
inline void breaksWhereItFalls(PhPhysicsWorld &solver, bool breaks) {
  Whole stage({0.6f, 0.6f, 0.6f}, {0, 2.5f, 0}, PhBreakKind::Even, 30, 0.2f);
  stage.ground();
  stage.bodies->setStrength(breaks ? 3.0f : 1000.0f);
  stage.play(solver, 0.5);
  EXPECT_EQ(stage.bodies->lumpCount(), 1);
  // As far as anything falls in half a second.
  EXPECT_GT(stage.fallenBelow(2.6f), 0);
  stage.play(solver, 1.5);
  stage.tell(breaks ? "broken" : "whole");
  if (breaks)
    EXPECT_GT(stage.bodies->lumpCount(), 5);
  else
    EXPECT_EQ(stage.bodies->lumpCount(), 1);
  // None went through the ground, or away.
  const auto drawn = stage.bodies->drawn();
  ASSERT_TRUE(drawn);
  for (const PhMeshCopy &copy : *drawn) {
    EXPECT_GT(copy.rows[7], -0.1f);
    EXPECT_LT(std::hypot(copy.rows[3], copy.rows[11]), 10.0f);
  }
}

// All of it at once, by a word.
inline void shatters(PhPhysicsWorld &solver) {
  Whole stage({1, 1, 0.1f}, {0, 2, 0}, PhBreakKind::Glass, 40, 0.1f);
  stage.bodies->setHold(PhCopyBodyHold::Rim);
  stage.bodies->setStrength(50.0f);
  stage.play(solver, 0.5);
  EXPECT_EQ(stage.bodies->lumpCount(), 1);
  EXPECT_EQ(stage.fallenBelow(1.3f), 0);
  stage.bodies->shatter();
  stage.play(solver, 0.6);
  EXPECT_EQ(stage.bodies->lumpCount(), stage.bodies->bodyCount());
  EXPECT_GT(stage.fallenBelow(1.3f), stage.bodies->bodyCount() / 2);
}

} // namespace PhBreakStage

#pragma once

#include <core/PhMeshModify.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhRef.hpp>
#include <physics/PhPhysicsWorld.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/3d/components/physics/PhSoftBodyComponent3d.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A scene with a mesh made soft, and a physics engine that works it out: what
// each of the plugins has to come to.
namespace PhSoftBodyStage {

struct Stage {
  std::shared_ptr<PhScene3d> scene = std::make_shared<PhScene3d>();
  std::shared_ptr<PhPhysicsWorldComponent3d> world =
      std::make_shared<PhPhysicsWorldComponent3d>();
  PhNode3d *node = nullptr;
  std::shared_ptr<PhMeshComponent3d> mesh =
      std::make_shared<PhMeshComponent3d>();
  std::shared_ptr<PhSoftBodyComponent3d> soft =
      std::make_shared<PhSoftBodyComponent3d>();

  explicit Stage(std::shared_ptr<PhMesh3d> geometry) {
    scene->createNode("World")->addComponent(world);
    node = scene->createNode("Soft");
    mesh->setMesh(PhRef<PhMesh3dResource>(
        std::make_shared<PhMesh3dResource>(std::move(geometry))));
    node->addComponent(mesh);
    node->addComponent(soft);
  }
  PhNode3d *add(PhCollisionShapeType type, const PhVector3f &at,
                PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static) {
    PhNode3d *made = scene->createNode("Thing");
    made->transform().setPosition(at);
    auto shape = std::make_shared<PhCollisionShapeResource>();
    shape->setShapeType(type);
    shape->setRadius(0.3f);
    auto collider = std::make_shared<PhColliderComponent3d>();
    collider->setShape(PhRef<PhCollisionShapeResource>(shape));
    auto body = std::make_shared<PhRigidBodyComponent3d>();
    body->setMotionType(motion);
    made->addComponent(body);
    made->addComponent(collider);
    return made;
  }
  // `each` before every step.
  template <typename Each>
  void play(PhPhysicsWorld &solver, double seconds, const Each &each) {
    constexpr double kStep = 1.0 / 60.0;
    if (!scene->isRunning())
      scene->start();
    double spent = 0.0;
    const int steps = static_cast<int>(seconds / kStep + 0.5);
    for (int i = 0; i < steps; ++i) {
      each(i * kStep);
      scene->step(kStep);
      const auto told = scene->buildPhysicsSnapshot(world.get());
      const auto from = std::chrono::steady_clock::now();
      solver.syncFromScene(told);
      solver.step(kStep);
      spent += std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - from)
                   .count();
      PhPhysicsWriteBack back;
      solver.writeBack(back);
      scene->applyPhysicsWriteBack(back);
    }
    std::printf("  %s: %.2f ms a step\n", soft->status().message.c_str(),
                spent / steps);
  }
  void play(PhPhysicsWorld &solver, double seconds) {
    play(solver, seconds, [](double) {});
  }
  PhAABB bounds() const {
    PhAABB box;
    for (const PhVector3f &at : soft->worldVertices())
      box.expand(at);
    return box;
  }
  void tell(const char *what) const {
    const PhAABB box = bounds();
    std::printf("  %s: %.3f %.3f %.3f to %.3f %.3f %.3f\n", what, box.min.x(),
                box.min.y(), box.min.z(), box.max.x(), box.max.y(),
                box.max.z());
  }
};

inline std::shared_ptr<PhMesh3d> curtain() {
  return PhPrimitiveMesh3d::makeQuadGeometry(1.0f, 1.0f);
}

// Held at its upper edge it hangs there, hardly longer than it is.
inline void hangs(PhPhysicsWorld &solver, PhSoftBodyKind kind, float longest) {
  Stage stage(curtain());
  stage.soft->setKind(kind);
  stage.node->transform().setPosition({0.0f, 2.0f, 0.0f});
  stage.play(solver, 3.0);
  stage.tell("hangs");
  const PhAABB box = stage.bounds();
  EXPECT_NEAR(box.max.y(), 2.5f, 0.02f);
  EXPECT_LT(box.min.y(), 1.52f);
  EXPECT_GT(box.min.y(), 2.5f - longest);
}

// What is held goes with the node, and the rest comes after it.
inline void followsWhatHoldsIt(PhPhysicsWorld &solver) {
  Stage stage(curtain());
  stage.soft->setDamping(1.0f);
  stage.node->transform().setPosition({0.0f, 2.0f, 0.0f});
  stage.play(solver, 1.0);
  float least = 0.0f;
  stage.play(solver, 1.0, [&](double time) {
    stage.node->transform().setPosition(
        {0.0f, 2.0f, 2.0f * static_cast<float>(time)});
    const PhAABB box = stage.bounds();
    least = std::min(least, box.min.z() - 2.0f * static_cast<float>(time));
  });
  stage.tell("moved");
  EXPECT_LT(least, -0.1f) << "it moved as one piece";
  const PhAABB box = stage.bounds();
  EXPECT_NEAR(box.max.z(), 2.0f, 0.6f);
  stage.play(solver, 4.0);
  stage.tell("at rest");
  EXPECT_NEAR(stage.bounds().max.y(), 2.5f, 0.03f);
  // To either side: a cloth that nothing slows swings on and on.
  EXPECT_NEAR(stage.bounds().min.z(), 2.0f, 0.3f);
  EXPECT_NEAR(stage.bounds().max.z(), 2.0f, 0.3f);
}

// Let go over a ball it lies on it, and hangs down round it.
inline void drapes(PhPhysicsWorld &solver, float below) {
  Stage stage(PhPrimitiveMesh3d::makePlaneGeometry(1.2f, 1.2f));
  stage.soft->setHold(PhSoftBodyHold::Nothing);
  stage.node->transform().setPosition({0.0f, 1.4f, 0.0f});
  stage.add(PhCollisionShapeType::Sphere, {0.0f, 1.0f, 0.0f});
  // No longer: it may slide off to a side.
  stage.play(solver, 0.8);
  stage.tell("drapes");
  const PhAABB box = stage.bounds();
  EXPECT_GT(box.max.y(), 1.27f) << "it fell through the ball";
  EXPECT_LT(box.max.y(), 1.4f);
  EXPECT_LT(box.min.y(), below) << "it is stiff as a board";
}

// It falls on the ground, gives a little, and is as high as before again.
inline void bounces(PhPhysicsWorld &solver, PhSoftBodyKind kind,
                    float leastHeight) {
  Stage stage(PhPrimitiveMesh3d::makeBoxGeometry(0.6f, 0.3f, 0.6f));
  stage.soft->setKind(kind);
  stage.soft->setHold(PhSoftBodyHold::Nothing);
  stage.node->transform().setPosition({0.0f, 1.0f, 0.0f});
  stage.add(PhCollisionShapeType::Plane, {0.0f, 0.0f, 0.0f});
  float flattest = 1.0f;
  stage.play(solver, 3.0, [&](double) {
    if (const PhAABB box = stage.bounds(); box.isValid())
      flattest = std::min(flattest, box.max.y() - box.min.y());
  });
  stage.tell("lies");
  std::printf("  flattest %.3f\n", flattest);
  const PhAABB box = stage.bounds();
  EXPECT_NEAR(box.min.y(), 0.0f, 0.03f);
  EXPECT_GT(box.max.y() - box.min.y(), leastHeight);
  EXPECT_LT(box.max.y() - box.min.y(), 0.35f);
}

// Another body in the scene has the engine build its world anew, which is
// nothing to the cloth.
inline void goesOnWhenABodyIsAdded(PhPhysicsWorld &solver) {
  Stage stage(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  stage.soft->setHold(PhSoftBodyHold::Nothing);
  stage.node->transform().setPosition({0.0f, 5.0f, 0.0f});
  stage.play(solver, 0.5);
  const float before = stage.bounds().max.y();
  EXPECT_LT(before, 4.2f);
  stage.add(PhCollisionShapeType::Sphere, {9.0f, 1.0f, 0.0f});
  stage.play(solver, 0.1);
  // It falls on as fast as it did.
  EXPECT_LT(stage.bounds().max.y(), before - 0.3f);
}

inline void ropeSwings(PhPhysicsWorld &solver) {
  Stage stage(PhPrimitiveMesh3d::makeCylinderGeometry(0.02f, 2.0f));
  stage.soft->setKind(PhSoftBodyKind::Rope);
  // Lying, held at one end.
  stage.node->transform().setPosition({0.0f, 3.0f, 0.0f});
  stage.node->transform().setRotation(PhQuaternionf(
      Eigen::Quaternionf(Eigen::AngleAxisf(-1.5f, Eigen::Vector3f::UnitZ()))));
  stage.play(solver, 0.6);
  stage.tell("falls");
  EXPECT_LT(stage.bounds().min.y(), 2.2f);
  stage.play(solver, 2.0);
  stage.tell("swings");
  float length = 0.0f;
  const auto line = stage.soft->worldVertices();
  for (size_t i = 0; i + 1 < line.size(); ++i)
    length += (line[i + 1] - line[i]).norm();
  EXPECT_NEAR(length, 2.0f, 0.04f);
}

} // namespace PhSoftBodyStage

#include <scene/3d/components/PhMeshModifierComponents3d.hpp>
#include "PhSoftBodyStage.hpp"

#include <cmath>
#include <utility>

// A mesh made soft: what the scene tells a solver of it, and what becomes of
// its answer.
namespace {

using PhSoftBodyStage::Stage;

constexpr double kStep = 1.0 / 60.0;

PhPhysicsSceneSnapshot step(Stage &stage) {
  stage.scene->step(kStep);
  return stage.scene->buildPhysicsSnapshot(stage.world.get());
}

// As a solver would that moves what is not held by `by`.
void answer(Stage &stage, const PhPhysicsSceneSnapshot &told,
            const PhVector3f &by) {
  PhPhysicsWriteBack out;
  for (const auto &shape : told.deformables) {
    auto &back = out.deformables.emplace_back();
    back.deformableId = shape.deformableId;
    back.nodeId = shape.nodeId;
    for (const PhVector3f &at : shape.vertices)
      back.worldVertices.push_back(
          PhVector3f(at + shape.worldTransform.position() + by));
    for (const auto &pin : shape.pins)
      back.worldVertices[pin.vertex] =
          PhVector3f(back.worldVertices[pin.vertex] - by);
  }
  stage.scene->applyPhysicsWriteBack(out);
}

} // namespace

TEST(PhSoftBody, IsToldOfWhereItsNodeStands) {
  Stage stage(PhSoftBodyStage::curtain());
  stage.node->transform().setPosition({5.0f, 2.0f, 0.0f});
  stage.node->transform().setScale({2.0f, 1.0f, 1.0f});
  stage.scene->start();
  const auto told = step(stage);
  ASSERT_EQ(told.deformables.size(), 1u);
  const auto &shape = told.deformables[0];
  EXPECT_EQ(shape.dimension, 2);
  EXPECT_EQ(shape.worldTransform.position(), PhVector3f(5.0f, 2.0f, 0.0f));
  const PhAABB box = stage.bounds();
  EXPECT_NEAR(box.min.x(), 4.0f, 1e-4f);
  EXPECT_NEAR(box.max.x(), 6.0f, 1e-4f);
  EXPECT_NEAR(box.max.y(), 2.5f, 1e-4f);
  // 0.2 kg for each of its two square metres.
  EXPECT_NEAR(shape.mass, 0.4f, 1e-3f);
  // Its upper edge, by a body of its own that goes where the node does.
  ASSERT_FALSE(shape.pins.empty());
  ASSERT_EQ(told.bodies.size(), 1u);
  EXPECT_EQ(told.bodies[0].motion, PhPhysicsBodyMotion::Kinematic);
  for (const auto &pin : shape.pins) {
    EXPECT_EQ(pin.bodyId, told.bodies[0].bodyId);
    EXPECT_NEAR(shape.vertices[pin.vertex].y(), 0.5f, 1e-4f);
    EXPECT_NEAR(pin.localAnchor.y(), 0.5f, 1e-4f);
  }
}

TEST(PhSoftBody, IsTheSameToTheSolverWhileItsNodeMoves) {
  Stage stage(PhSoftBodyStage::curtain());
  stage.scene->start();
  const auto before = step(stage);
  answer(stage, before, {0.0f, -0.1f, 0.0f});
  stage.node->transform().setPosition({3.0f, 0.0f, 0.0f});
  const auto after = step(stage);
  ASSERT_EQ(after.deformables.size(), 1u);
  EXPECT_EQ(after.deformables[0].deformableId,
            before.deformables[0].deformableId);
  EXPECT_EQ(after.deformables[0].vertices, before.deformables[0].vertices);
  EXPECT_EQ(after.deformables[0].worldTransform.position(),
            before.deformables[0].worldTransform.position());
  EXPECT_EQ(after.bodies[0].bodyId, before.bodies[0].bodyId);
  EXPECT_EQ(after.bodies[0].worldTransform.position(),
            PhVector3f(3.0f, 0.0f, 0.0f));
}

TEST(PhSoftBody, IsDrawnWhereTheSolverHasItAndAsItWasOnceStopped) {
  Stage stage(PhSoftBodyStage::curtain());
  const PhMesh3dResource *given = stage.mesh->mesh().get();
  stage.scene->start();
  EXPECT_EQ(stage.mesh->drawnMesh(), given);
  const auto told = step(stage);
  answer(stage, told, {0.0f, 0.0f, 1.0f});
  const PhMesh3dResource *drawn = stage.mesh->drawnMesh();
  ASSERT_NE(drawn, given);
  EXPECT_NEAR(drawn->localBounds().max.z(), 1.0f, 1e-4f);
  EXPECT_NEAR(drawn->localBounds().min.z(), 0.0f, 1e-4f);
  EXPECT_EQ(stage.mesh->mesh().get(), given);

  // Not touched where the node went, while it is where it was in the world.
  stage.node->transform().setPosition({0.0f, 0.0f, 1.0f});
  answer(stage, told, {0.0f, 0.0f, 1.0f});
  EXPECT_NEAR(stage.mesh->drawnMesh()->localBounds().max.z(), 0.0f, 1e-4f);

  stage.scene->stop();
  EXPECT_EQ(stage.mesh->drawnMesh(), given);
}

TEST(PhSoftBody, AResultFromBeforeItWasStartedAgainIsNotIts) {
  Stage stage(PhSoftBodyStage::curtain());
  stage.scene->start();
  const auto before = step(stage);
  stage.soft->reset();
  const auto after = step(stage);
  EXPECT_NE(after.deformables[0].deformableId,
            before.deformables[0].deformableId);
  answer(stage, before, {0.0f, 0.0f, 1.0f});
  EXPECT_EQ(stage.soft->deformedMesh(), nullptr);
  answer(stage, after, {0.0f, 0.0f, 1.0f});
  EXPECT_NE(stage.soft->deformedMesh(), nullptr);
}

TEST(PhSoftBody, HoldsWhatIsInTheBox) {
  Stage stage(PhSoftBodyStage::curtain());
  PhNode3d *box = stage.scene->createNode("Box");
  box->transform().setPosition({0.5f, 0.0f, 0.0f});
  stage.soft->setHold(PhSoftBodyHold::Area);
  stage.soft->setHoldWhere(PhRef<PhNode3d>(box));
  stage.soft->setHoldSize({0.1f, 9.0f, 1.0f});
  PhNode3d *pole = stage.scene->createNode("Pole");
  pole->transform().setPosition({0.0f, 7.0f, 0.0f});
  stage.soft->setHeldBy(PhRef<PhNode3d>(pole));
  stage.scene->start();
  const auto told = step(stage);
  ASSERT_EQ(told.deformables.size(), 1u);
  const auto &shape = told.deformables[0];
  ASSERT_FALSE(shape.pins.empty());
  EXPECT_LT(shape.pins.size(), shape.vertices.size() / 4);
  for (const auto &pin : shape.pins) {
    EXPECT_GE(shape.vertices[pin.vertex].x(), 0.449f);
    EXPECT_NEAR(pin.localAnchor.y(), shape.vertices[pin.vertex].y() - 7.0f,
                1e-4f);
  }
  EXPECT_EQ(told.bodies[0].worldTransform.position(),
            PhVector3f(0.0f, 7.0f, 0.0f));
}

TEST(PhSoftBody, SaysWhatIsWrong) {
  Stage stage(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  stage.scene->start();
  step(stage);
  stage.scene->step(kStep);
  // It lies, so all of it is its upper edge.
  EXPECT_EQ(stage.soft->status().severity, PhSeverity::Warning);
  stage.soft->setHold(PhSoftBodyHold::Nothing);
  step(stage);
  stage.scene->step(kStep);
  EXPECT_EQ(stage.soft->status().severity, PhSeverity::Ok);
  // Nothing answers.
  for (int i = 0; i < 90; ++i)
    step(stage);
  EXPECT_EQ(stage.soft->status().severity, PhSeverity::Warning);
  stage.mesh->setMesh({});
  EXPECT_TRUE(step(stage).deformables.empty());
  EXPECT_EQ(stage.soft->status().severity, PhSeverity::Info);
}

TEST(PhSoftBody, WhatChangesTheMeshIsDoneToWhatIsDrawn) {
  Stage stage(PhSoftBodyStage::curtain());
  stage.node->addComponent(std::make_shared<PhMeshSmoothComponent3d>());
  stage.scene->start();
  answer(stage, step(stage), {0.0f, 0.0f, 1.0f});
  stage.scene->step(kStep);
  EXPECT_GT(stage.mesh->drawnMesh()->localBounds().max.z(), 0.8f);
}

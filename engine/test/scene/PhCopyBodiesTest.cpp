#include <PhEngine.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <core/PhRef.hpp>
#include <physics/PhPhysicsProvider.hpp>
#include <physics/PhPhysicsWorld.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRebuildComponents3d.hpp>
#include <scene/3d/components/PhParticleForceComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhCopyBodiesComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <chrono>
#include <cmath>
#include <memory>
#include <numbers>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Copies of a mesh as bodies of their own: what the scene tells a solver of
// them, and what becomes of its answer.
namespace {

using S = PhMeshCopySettings;
using Motion = PhPhysicsBodyMotion;

constexpr double kStep = 1.0 / 60.0;

PhVector3f placeOf(const PhMeshCopy &copy) {
  return {copy.rows[3], copy.rows[7], copy.rows[11]};
}

PhVector3f through(const PhMatrix4f &matrix, const PhVector3f &p) {
  const auto at = matrix * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
  return {at(0), at(1), at(2)};
}

void expectNear(const PhVector3f &is, const PhVector3f &wanted,
                float within = 1e-4f) {
  EXPECT_NEAR(is.x(), wanted.x(), within);
  EXPECT_NEAR(is.y(), wanted.y(), within);
  EXPECT_NEAR(is.z(), wanted.z(), within);
}

// Three boxes of 1 x 2 x 1 m in a line, 2 m from each to the next.
struct Stage {
  std::shared_ptr<PhScene3d> scene = std::make_shared<PhScene3d>();
  PhNode3d *node = nullptr;
  std::shared_ptr<PhMeshCopiesComponent3d> copies =
      std::make_shared<PhMeshCopiesComponent3d>();
  std::shared_ptr<PhCopyBodiesComponent3d> bodies =
      std::make_shared<PhCopyBodiesComponent3d>();
  std::shared_ptr<PhPhysicsWorldComponent3d> world =
      std::make_shared<PhPhysicsWorldComponent3d>();

  Stage() {
    scene->createNode("World")->addComponent(world);
    node = scene->createNode("Copies");
    node->transform().setPosition({0.0f, 5.0f, 0.0f});
    copies->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 2.0f, 1.0f))));
    copies->change(&S::layout, PhMeshCopyLayout::Line, "layout");
    copies->change(&S::count, 3, "count");
    copies->change(&S::lineEnd, PhVector3f(4.0f, 0.0f, 0.0f), "lineEnd");
    copies->change(&S::align, false, "align");
    node->addComponent(copies);
    node->addComponent(bodies);
  }

  std::shared_ptr<PhRigidBodyComponent3d> addRigid(Motion motion) {
    auto rigid = std::make_shared<PhRigidBodyComponent3d>();
    rigid->setMotionType(motion);
    node->addComponent(rigid);
    return rigid;
  }
  std::shared_ptr<PhColliderComponent3d>
  addCollider(PhCollisionShapeType type) {
    auto shape = std::make_shared<PhCollisionShapeResource>();
    shape->setShapeType(type);
    shape->setHalfExtents({0.5f, 1.0f, 0.25f});
    shape->setRadius(0.5f);
    shape->setHeight(2.0f);
    auto collider = std::make_shared<PhColliderComponent3d>();
    collider->setShape(PhRef<PhCollisionShapeResource>(shape));
    node->addComponent(collider);
    return collider;
  }
  void give(PhMeshCopyData data) {
    copies->setData(std::make_shared<const PhMeshCopyData>(std::move(data)));
  }

  PhPhysicsSceneSnapshot step() {
    scene->step(kStep);
    return told();
  }
  PhPhysicsSceneSnapshot told() const {
    return scene->buildPhysicsSnapshot(world.get());
  }
  // As a solver would that moves each of them by `by`.
  void answer(const PhPhysicsSceneSnapshot &told, const PhVector3f &by) {
    PhPhysicsWriteBack out;
    for (const PhPhysicsBodyDesc &body : told.bodies) {
      PhPhysicsBodyWriteBack &back = out.bodies.emplace_back();
      back.bodyId = body.bodyId;
      back.nodeId = body.nodeId;
      back.hasTransform = back.transformIsWorld = back.hasVelocity = true;
      back.worldTransform = body.worldTransform;
      back.worldTransform.setPosition(body.worldTransform.position() + by);
      back.linearVelocity = by;
    }
    scene->applyPhysicsWriteBack(out);
  }
};

} // namespace

TEST(PhCopyBodies, EachCopyIsABodyWhereItStands) {
  Stage stage;
  stage.scene->start();
  const auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  ASSERT_EQ(told.colliders.size(), 3u);
  ASSERT_EQ(told.shapes.size(), 1u); // all of a size
  std::set<std::string> ids;
  for (int i = 0; i < 3; ++i) {
    const PhPhysicsBodyDesc &body = told.bodies[i];
    ids.insert(body.bodyId);
    EXPECT_EQ(PhCopyBodiesComponent3d::ownerOf(body.bodyId),
              stage.bodies->id());
    EXPECT_EQ(body.nodeId, stage.node->id());
    EXPECT_EQ(body.motion, Motion::Dynamic);
    EXPECT_FLOAT_EQ(body.mass, 1.0f);
    expectNear(body.worldTransform.position(), {2.0f * i, 5.0f, 0.0f});
    EXPECT_EQ(told.colliders[i].bodyId, body.bodyId);
    EXPECT_EQ(told.colliders[i].shapeId, told.shapes[0].shapeId);
  }
  EXPECT_EQ(ids.size(), 3u);
  EXPECT_EQ(told.shapes[0].type, PhCollisionShapeType::Box);
  expectNear(told.shapes[0].halfExtents, {0.5f, 1.0f, 0.5f});
  EXPECT_EQ(stage.bodies->bodyCount(), 3);
}

TEST(PhCopyBodies, TheScenesForcesPullEachWhereItIs) {
  using F = PhParticleForce;
  Stage stage;
  auto force = std::make_shared<PhParticleForceComponent3d>();
  force->change(&F::strength, 5.0f, "strength");
  force->change(&F::area, PhFalloffArea::Everywhere, "area");
  // In the middle of the three.
  PhNode3d *node = stage.scene->createNode("Force");
  node->transform().setPosition({2.0f, 5.0f, 0.0f});
  node->addComponent(force);
  stage.scene->start();
  for (const PhPhysicsBodyDesc &body : stage.step().bodies)
    EXPECT_FALSE(body.pull.isAny());
  stage.addRigid(Motion::Dynamic)->setForceMask(1);
  const auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  expectNear(told.bodies[0].pull.push, {5.0f, 0.0f, 0.0f}, 1e-3f);
  expectNear(told.bodies[1].pull.push, {0.0f, 0.0f, 0.0f}, 1e-3f);
  expectNear(told.bodies[2].pull.push, {-5.0f, 0.0f, 0.0f}, 1e-3f);
}

TEST(PhCopyBodies, OneThatEndsIsNoMoreAndTheOthersGoOn) {
  Stage stage;
  stage.scene->start();
  const auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  stage.bodies->end(told.bodies[1].bodyId);
  stage.bodies->end("another's");
  EXPECT_EQ(stage.bodies->bodyCount(), 2);
  // What the solver still says of it is of nothing.
  stage.answer(told, {0.0f, -1.0f, 0.0f});
  const auto after = stage.step();
  ASSERT_EQ(after.bodies.size(), 2u);
  ASSERT_EQ(after.colliders.size(), 2u);
  EXPECT_EQ(after.bodies[0].bodyId, told.bodies[0].bodyId);
  EXPECT_EQ(after.bodies[1].bodyId, told.bodies[2].bodyId);
  auto drawn = stage.bodies->drawn();
  ASSERT_TRUE(drawn);
  for (const float part : (*drawn)[1].rows)
    EXPECT_EQ(part, 0.0f);
  expectNear(placeOf((*drawn)[2]), {4.0f, 4.0f, 0.0f});
  // Nor does another place for it bring it back.
  stage.copies->change(&S::lineEnd, PhVector3f(6.0f, 0.0f, 0.0f), "lineEnd");
  EXPECT_EQ(stage.step().bodies.size(), 2u);
  EXPECT_EQ(stage.bodies->bodyCount(), 2);
  stage.bodies->reset();
  EXPECT_EQ(stage.step().bodies.size(), 3u);
}

TEST(PhCopyBodies, TheRigidBodyAndTheColliderAreEachCopysAndNotTheNodes) {
  Stage stage;
  const auto rigid = stage.addRigid(Motion::Dynamic);
  rigid->setMass(3.0f);
  rigid->setLinearVelocity({0.0f, 0.0f, 2.0f});
  const auto collider = stage.addCollider(PhCollisionShapeType::Box);
  stage.scene->start();
  const auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  ASSERT_EQ(told.colliders.size(), 3u);
  ASSERT_EQ(told.shapes.size(), 1u);
  expectNear(told.shapes[0].halfExtents, {0.5f, 1.0f, 0.25f});
  for (const PhPhysicsBodyDesc &body : told.bodies) {
    EXPECT_NE(body.bodyId, rigid->id());
    EXPECT_FLOAT_EQ(body.mass, 3.0f);
    expectNear(body.linearVelocity, {0.0f, 0.0f, 2.0f});
  }

  // Without it, or with it turned off, the node is a body as it always was.
  stage.bodies->setEnabled(false);
  const auto plain = stage.step();
  ASSERT_EQ(plain.bodies.size(), 1u);
  EXPECT_EQ(plain.bodies[0].bodyId, rigid->id());
  ASSERT_EQ(plain.colliders.size(), 1u);
  EXPECT_EQ(plain.colliders[0].colliderId, collider->id());
}

TEST(PhCopyBodies, ALargerCopyIsHeavierAndCollidesAsLarge) {
  Stage stage;
  stage.addRigid(Motion::Dynamic)->setMass(1.0f);
  stage.give({.scales = {{1.0f, 1.0f, 1.0f}, {2.0f, 2.0f, 2.0f}}});
  stage.scene->start();
  auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  EXPECT_NEAR(told.bodies[0].mass, 1.0f, 1e-4f);
  EXPECT_NEAR(told.bodies[1].mass, 8.0f, 1e-3f);
  ASSERT_EQ(told.shapes.size(), 2u); // the first and the third share one
  expectNear(told.shapes[1].halfExtents, {1.0f, 2.0f, 1.0f});
  EXPECT_EQ(told.colliders[1].shapeId, told.shapes[1].shapeId);

  // The node's own scale is in the box round the mesh, which is drawn as large,
  // and as with any body not in how heavy it is.
  stage.bodies->reset();
  stage.node->transform().setScale({0.5f, 0.5f, 0.5f});
  told = stage.step();
  ASSERT_EQ(told.shapes.size(), 2u);
  expectNear(told.shapes[0].halfExtents, {0.25f, 0.5f, 0.25f});
  EXPECT_NEAR(told.bodies[0].mass, 1.0f, 1e-3f);
  EXPECT_NEAR(told.bodies[1].mass, 8.0f, 1e-2f);
}

TEST(PhCopyBodies, AHullIsAsLargeAsItsCopy) {
  Stage stage;
  stage.bodies->setShape(PhCopyBodyShape::Hull);
  stage.give({.scales = {{2.0f, 1.0f, 1.0f}}});
  stage.scene->start();
  const auto told = stage.step();
  ASSERT_EQ(told.shapes.size(), 1u);
  EXPECT_EQ(told.shapes[0].type, PhCollisionShapeType::ConvexHull);
  ASSERT_TRUE(told.shapes[0].mesh);
  expectNear(told.shapes[0].mesh->localBounds().max, {1.0f, 1.0f, 0.5f});
  // The same one the step after, or the solver would build it anew.
  EXPECT_EQ(stage.step().shapes[0].mesh, told.shapes[0].mesh);
}

// Each is as large as the one of the shapes that it is, all its meshes
// together.
TEST(PhCopyBodies, EachOfSeveralShapesHasItsOwn) {
  Stage stage;
  const auto show = [&](PhNode3d *on, const PhVector3f &size) {
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z()))));
    on->addComponent(mesh);
  };
  const auto add = [&](PhNode3d *under) {
    return under->addChild(std::make_unique<PhNode3d>("One"));
  };
  PhNode3d *all = stage.scene->createNode("Shapes");
  all->setActive(false);
  PhNode3d *large = add(all);
  show(large, {1.0f, 1.0f, 1.0f});
  large->transform().setScale({2.0f, 1.0f, 1.0f});
  PhNode3d *model = add(all);
  show(add(model), {1.0f, 1.0f, 1.0f});
  PhNode3d *top = add(model);
  show(top, {1.0f, 1.0f, 1.0f});
  top->transform().setPosition({0.0f, 2.0f, 0.0f});
  stage.copies->setShapes(PhRef<PhNode3d>(all));
  stage.scene->start();
  auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  ASSERT_EQ(told.colliders.size(), 3u);
  ASSERT_EQ(told.shapes.size(), 2u);
  EXPECT_EQ(told.colliders[0].shapeId, told.shapes[0].shapeId);
  EXPECT_EQ(told.colliders[1].shapeId, told.shapes[1].shapeId);
  EXPECT_EQ(told.colliders[2].shapeId, told.shapes[0].shapeId);
  expectNear(told.shapes[0].halfExtents, {1.0f, 0.5f, 0.5f});
  expectNear(told.shapes[1].halfExtents, {0.5f, 1.5f, 0.5f});
  expectNear(told.colliders[1].localTransform.position(), {0.0f, 1.0f, 0.0f});

  stage.bodies->setShape(PhCopyBodyShape::Hull);
  told = stage.step();
  ASSERT_EQ(told.shapes.size(), 2u);
  ASSERT_TRUE(told.shapes[1].mesh);
  const PhAABB box = told.shapes[1].mesh->localBounds();
  expectNear(box.min, {-0.5f, -0.5f, -0.5f});
  expectNear(box.max, {0.5f, 2.5f, 0.5f});
  // Still the same mesh: it is not to be worked out anew.
  EXPECT_EQ(stage.step().shapes[1].mesh, told.shapes[1].mesh);

  // Told to be another it collides as that.
  PhMeshCopyData data;
  data.shapes = {1};
  stage.give(data);
  told = stage.step();
  ASSERT_EQ(told.colliders.size(), 3u);
  EXPECT_EQ(told.shapes.size(), 1u);
}

TEST(PhCopyBodies, TheAnswerMovesTheCopiesAndNotTheNode) {
  Stage stage;
  stage.addRigid(Motion::Dynamic);
  stage.give({.scales = {{1.0f, 1.0f, 1.0f}, {2.0f, 2.0f, 2.0f}}});
  stage.scene->start();
  auto told = stage.step();
  EXPECT_FALSE(stage.bodies->drawn()); // nothing has moved them yet
  stage.answer(told, {0.0f, -1.0f, 0.0f});
  auto drawn = stage.bodies->drawn();
  ASSERT_TRUE(drawn);
  ASSERT_EQ(drawn->size(), 3u);
  for (int i = 0; i < 3; ++i)
    expectNear(placeOf((*drawn)[i]), {2.0f * i, 4.0f, 0.0f});
  EXPECT_NEAR((*drawn)[1].rows[0], 2.0f, 1e-4f); // as large as before
  expectNear(stage.node->transform().position(), {0.0f, 5.0f, 0.0f});

  // Told where they are and how fast, for a solver that starts anew.
  const auto next = stage.step();
  EXPECT_EQ(next.bodies[2].bodyId, told.bodies[2].bodyId);
  expectNear(next.bodies[2].worldTransform.position(), {4.0f, 4.0f, 0.0f});
  expectNear(next.bodies[2].linearVelocity, {0.0f, -1.0f, 0.0f});

  // Between the two steps, for a picture that comes in between.
  stage.bodies->present(0.25f);
  expectNear(placeOf((*stage.bodies->drawn())[0]), {0.0f, 4.75f, 0.0f});

  // Moving the node does not move those that are on their way.
  stage.node->transform().setPosition({0.0f, 50.0f, 0.0f});
  expectNear(stage.step().bodies[0].worldTransform.position(),
             {0.0f, 4.0f, 0.0f});

  stage.scene->stop();
  EXPECT_FALSE(stage.bodies->drawn());
  EXPECT_TRUE(stage.told().bodies.empty());
}

TEST(PhCopyBodies, ThoseThatFillAMeshFallApart) {
  Stage stage;
  // Not under the node: it is theirs, and not what they fill.
  PhNode3d *block = stage.scene->createNode("Block");
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 4.0f, 1.0f))));
  block->addComponent(mesh);
  block->transform().setPosition({10.0f, 0.0f, 0.0f});
  stage.copies->setSource(PhRef<PhNode3d>(block));
  stage.copies->change(&S::layout, PhMeshCopyLayout::Volume, "layout");
  stage.copies->change(&S::spacing, PhVector3f(1.0f, 2.0f, 1.0f), "spacing");
  stage.addRigid(Motion::Dynamic);
  stage.scene->start();
  auto told = stage.step();
  for (int i = 0; i < 400 && told.bodies.empty(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    told = stage.step();
  }
  ASSERT_EQ(told.bodies.size(), 4u);
  for (int i = 0; i < 4; ++i)
    expectNear(told.bodies[i].worldTransform.position(),
               {9.5f + float(i % 2), float(i / 2) * 2.0f - 1.0f, 0.0f});
  stage.answer(told, {0.0f, -1.0f, 0.0f});
  ASSERT_TRUE(stage.bodies->drawn());
  expectNear(placeOf((*stage.bodies->drawn())[3]), {10.5f, 0.0f, 0.0f});
  stage.scene->stop();
}

TEST(PhCopyBodies, WhatIsBrokenFallsApart) {
  Stage stage;
  stage.node->transform().setRotation(
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.0f, 1.0f, 0.0f)));
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 4.0f, 1.0f))));
  stage.node->addComponent(mesh);
  auto fracture = std::make_shared<PhMeshFractureComponent3d>();
  fracture->changePattern(&PhBreakPattern::count, 12, "count");
  stage.node->addComponent(fracture);
  stage.copies->change(&S::layout, PhMeshCopyLayout::Pieces, "layout");
  stage.bodies->setShape(PhCopyBodyShape::Hull);
  stage.addRigid(Motion::Dynamic);
  stage.scene->start();
  const auto told = stage.step();
  const auto pieces = PhMeshModifierComponent3d::piecesOn(*stage.node);
  ASSERT_TRUE(pieces);
  ASSERT_GE(told.bodies.size(), 10u);
  ASSERT_EQ(told.bodies.size(), pieces->places.size());
  EXPECT_EQ(told.shapes.size(), pieces->shapes.size()) << "each its own hull";
  // Each where it was in the whole, turned with the node.
  for (size_t i = 0; i < told.bodies.size(); ++i)
    expectNear(told.bodies[i].worldTransform.position(),
               through(stage.node->worldMatrix(), pieces->places[i]));
  stage.answer(told, {0.0f, -1.0f, 0.0f});
  ASSERT_TRUE(stage.bodies->drawn());
  expectNear(placeOf((*stage.bodies->drawn())[3]),
             told.bodies[3].worldTransform.position() +
                 PhVector3f(0.0f, -1.0f, 0.0f));
  stage.scene->stop();
}

TEST(PhCopyBodies, AMirroredOrSkewedCopyIsDrawnAsItWas) {
  Stage stage;
  stage.node->transform().setScale({-1.0f, 2.0f, 1.0f});
  const float half = 0.5f * std::numbers::pi_v<float> * 0.5f;
  stage.give({.rotations = {PhQuaternionf(std::cos(half * 0.5f), 0.0f, 0.0f,
                                          std::sin(half * 0.5f))}});
  stage.scene->start();
  const auto told = stage.step();
  const auto stood = stage.copies->places().copies;
  stage.answer(told, {0.0f, 0.0f, 0.0f});
  const auto drawn = stage.bodies->drawn();
  ASSERT_TRUE(drawn);
  for (size_t i = 0; i < stood.size(); ++i)
    for (int at = 0; at < 12; ++at)
      EXPECT_NEAR((*drawn)[i].rows[at], stood[i].rows[at], 1e-4f) << i << at;
}

TEST(PhCopyBodies, AMirroredOneCollidesWhereItIsDrawn) {
  // From 0 to 1 along x rather than about the middle.
  Stage stage;
  auto mesh = std::make_shared<PhMesh3d>(
      *PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 2.0f, 1.0f));
  std::vector<PhMesh3d::Vertex> vertices(mesh->vertices().begin(),
                                         mesh->vertices().end());
  for (PhMesh3d::Vertex &vertex : vertices)
    vertex.position.x() += 0.5f;
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      mesh->vertexCount());
  stage.copies->setMesh(
      PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(mesh)));
  stage.node->transform().setScale({-2.0f, 1.0f, 1.0f});
  stage.scene->start();
  auto told = stage.step();
  ASSERT_EQ(told.colliders.size(), 3u);
  const auto centre = [&](const PhVector3f &local) {
    return PhVector3f(told.bodies[0].worldTransform.rotation().rotate(local) +
                      told.bodies[0].worldTransform.position());
  };
  expectNear(centre(told.colliders[0].localTransform.position()),
             {-1.0f, 5.0f, 0.0f});
  stage.bodies->setShape(PhCopyBodyShape::Hull);
  told = stage.step();
  const PhAABB box = told.shapes[0].mesh->localBounds();
  expectNear(centre(PhVector3f((box.min + box.max) * 0.5f)),
             {-1.0f, 5.0f, 0.0f}, 0.03f);
}

TEST(PhCopyBodies, KinematicOnesStayWhereTheyAreToldTo) {
  Stage stage;
  stage.addRigid(Motion::Kinematic);
  stage.scene->start();
  auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  EXPECT_EQ(told.bodies[0].motion, Motion::Kinematic);
  const std::string id = told.bodies[0].bodyId;
  stage.answer(told, {0.0f, -1.0f, 0.0f});
  EXPECT_FALSE(stage.bodies->drawn());

  stage.give({.positions = {{0.0f, 0.0f, 3.0f}}});
  told = stage.step();
  expectNear(told.bodies[1].worldTransform.position(), {2.0f, 5.0f, 3.0f});
  stage.node->transform().setPosition({0.0f, 7.0f, 0.0f});
  told = stage.step();
  expectNear(told.bodies[1].worldTransform.position(), {2.0f, 7.0f, 3.0f});
  EXPECT_EQ(told.bodies[0].bodyId, id);
}

TEST(PhCopyBodies, OneThatComesToBeShownStartsWhereItStands) {
  Stage stage;
  stage.give({.shown = {1, 0, 1}});
  stage.scene->start();
  auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 2u);
  stage.answer(told, {0.0f, -2.0f, 0.0f});
  const std::string first = told.bodies[0].bodyId;
  const auto before = told;

  stage.give({.shown = {1, 1, 0}});
  told = stage.step();
  ASSERT_EQ(told.bodies.size(), 2u);
  EXPECT_EQ(told.bodies[0].bodyId, first);
  expectNear(told.bodies[0].worldTransform.position(), {0.0f, 3.0f, 0.0f});
  expectNear(told.bodies[1].worldTransform.position(), {2.0f, 5.0f, 0.0f});

  // Hidden and shown again it is another body, and an answer about the one
  // before does not move it.
  stage.give({.shown = {1, 1, 1}});
  told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  EXPECT_NE(told.bodies[2].bodyId, before.bodies[1].bodyId);
  stage.answer(before, {0.0f, -9.0f, 0.0f});
  expectNear(stage.told().bodies[2].worldTransform.position(),
             {4.0f, 5.0f, 0.0f});
}

// Three boxes side by side, each against the next: one body until one of them
// is struck harder than the glue can take.
TEST(PhCopyBodies, GluedOnesAreOneBodyUntilTheyBreak) {
  Stage stage;
  stage.copies->change(&S::lineEnd, PhVector3f(2.0f, 0.0f, 0.0f), "lineEnd");
  stage.addRigid(Motion::Dynamic);
  stage.bodies->setStrength(10.0f);
  stage.bodies->setSpread(0.0f);
  stage.scene->start();
  const auto whole = stage.step();
  ASSERT_EQ(whole.bodies.size(), 1u);
  EXPECT_EQ(whole.colliders.size(), 3u);
  EXPECT_FLOAT_EQ(whole.bodies[0].mass, 3.0f);
  EXPECT_TRUE(whole.bodies[0].tellHits);
  expectNear(whole.bodies[0].worldTransform.position(), {1.0f, 5.0f, 0.0f});
  EXPECT_EQ(stage.bodies->bodyCount(), 3);
  EXPECT_EQ(stage.bodies->lumpCount(), 1);

  // On top of the first, and what that made of its speed.
  const auto strike = [&](float impulse) {
    PhPhysicsWriteBack out;
    PhPhysicsBodyWriteBack &back = out.bodies.emplace_back();
    back.bodyId = whole.bodies[0].bodyId;
    back.nodeId = whole.bodies[0].nodeId;
    back.hasTransform = back.transformIsWorld = back.hasVelocity = true;
    back.worldTransform = whole.bodies[0].worldTransform;
    back.linearVelocity = {0.0f, -impulse / 3.0f, 0.0f};
    out.hits.push_back({whole.bodies[0].bodyId,
                        "elsewhere",
                        {0.0f, 6.0f, 0.0f},
                        {0.0f, -impulse, 0.0f}});
    stage.scene->applyPhysicsWriteBack(out);
    return stage.step();
  };
  EXPECT_EQ(strike(9.0f).bodies.size(), 1u);
  const auto told = strike(30.0f);
  ASSERT_EQ(told.bodies.size(), 2u);
  EXPECT_EQ(stage.bodies->lumpCount(), 2);
  EXPECT_EQ(told.colliders.size(), 3u);
  EXPECT_FLOAT_EQ(told.bodies[0].mass + told.bodies[1].mass, 3.0f);
  const PhPhysicsBodyDesc &one = told.bodies[0].mass < told.bodies[1].mass
                                     ? told.bodies[0]
                                     : told.bodies[1];
  EXPECT_FLOAT_EQ(one.mass, 1.0f);
  EXPECT_FALSE(one.tellHits); // there is nothing more to break
  expectNear(one.worldTransform.position(), {0.0f, 5.0f, 0.0f});
  EXPECT_NE(one.bodyId, whole.bodies[0].bodyId);
  // The glue handed on what it could take, of what was 3 m/s before.
  EXPECT_NEAR(one.linearVelocity.y(), -3.0f - 7.0f / 3.0f, 1e-3f);

  stage.scene->stop();
  stage.scene->start();
  EXPECT_EQ(stage.step().bodies.size(), 1u);
}

TEST(PhCopyBodies, GluedOnesEndTogether) {
  Stage stage;
  stage.copies->change(&S::lineEnd, PhVector3f(2.0f, 0.0f, 0.0f), "lineEnd");
  stage.addRigid(Motion::Dynamic);
  stage.bodies->setStrength(10.0f);
  stage.scene->start();
  const auto whole = stage.step();
  ASSERT_EQ(whole.bodies.size(), 1u);
  stage.bodies->end(whole.bodies[0].bodyId);
  EXPECT_EQ(stage.bodies->bodyCount(), 0);
  EXPECT_EQ(stage.bodies->lumpCount(), 0);
  stage.answer(whole, {0.0f, -1.0f, 0.0f});
  const auto after = stage.step();
  EXPECT_TRUE(after.bodies.empty());
  EXPECT_TRUE(after.colliders.empty());
  const auto drawn = stage.bodies->drawn();
  ASSERT_TRUE(drawn);
  for (const PhMeshCopy &copy : *drawn)
    for (const float part : copy.rows)
      EXPECT_EQ(part, 0.0f);

  // Of those that came apart, only the one.
  stage.bodies->reset();
  ASSERT_EQ(stage.step().bodies.size(), 1u);
  stage.bodies->shatter();
  const auto apart = stage.step();
  ASSERT_EQ(apart.bodies.size(), 3u);
  stage.bodies->end(apart.bodies[1].bodyId);
  const auto left = stage.step();
  ASSERT_EQ(left.bodies.size(), 2u);
  EXPECT_EQ(left.colliders.size(), 2u);
  EXPECT_EQ(left.bodies[0].bodyId, apart.bodies[0].bodyId);
  EXPECT_EQ(left.bodies[1].bodyId, apart.bodies[2].bodyId);
}

// Held at the bottom, what is in one piece with that stands still.
TEST(PhCopyBodies, GluedOnesAreHeldUntilTheyShatter) {
  Stage stage;
  stage.copies->change(&S::lineEnd, PhVector3f(0.0f, 4.0f, 0.0f), "lineEnd");
  stage.addRigid(Motion::Dynamic);
  stage.bodies->setStrength(10.0f);
  stage.bodies->setHold(PhCopyBodyHold::Bottom);
  stage.scene->start();
  const auto whole = stage.step();
  ASSERT_EQ(whole.bodies.size(), 1u);
  EXPECT_EQ(whole.bodies[0].motion, Motion::Static);
  stage.bodies->shatter();
  const auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  std::set<float> heights;
  for (const PhPhysicsBodyDesc &body : told.bodies) {
    EXPECT_EQ(body.motion, Motion::Dynamic);
    EXPECT_FLOAT_EQ(body.worldTransform.rotation().toEigen().norm(), 1.0f);
    heights.insert(std::round(body.worldTransform.position().y()));
  }
  EXPECT_EQ(heights, (std::set<float>{5.0f, 7.0f, 9.0f}));
}

TEST(PhCopyBodies, ResetPutsThemBack) {
  Stage stage;
  stage.scene->start();
  const auto before = stage.step();
  stage.answer(before, {0.0f, -2.0f, 0.0f});
  stage.bodies->reset();
  EXPECT_FALSE(stage.bodies->drawn());
  stage.answer(before, {0.0f, -3.0f, 0.0f}); // was on its way
  EXPECT_FALSE(stage.bodies->drawn());
  const auto told = stage.step();
  ASSERT_EQ(told.bodies.size(), 3u);
  expectNear(told.bodies[0].worldTransform.position(), {0.0f, 5.0f, 0.0f});
  EXPECT_NE(told.bodies[0].bodyId, before.bodies[0].bodyId);
}

TEST(PhCopyBodies, ThereAreAsManyAsCopiesAndNoMoreThanTheMost) {
  Stage stage;
  stage.scene->start();
  auto told = stage.step();
  stage.copies->change(&S::count, 5, "count");
  EXPECT_EQ(stage.step().bodies.size(), 5u);
  stage.copies->change(&S::count, 2, "count");
  EXPECT_EQ(stage.step().bodies.size(), 2u);
  stage.copies->change(&S::count, PhCopyBodiesComponent3d::MostBodies + 10,
                       "count");
  EXPECT_EQ(stage.step().bodies.size(),
            static_cast<size_t>(PhCopyBodiesComponent3d::MostBodies));
  EXPECT_EQ(stage.bodies->status().severity, PhSeverity::Warning);
}

TEST(PhCopyBodies, SaysWhyNothingMoves) {
  Stage stage;
  stage.scene->start();
  stage.step();
  EXPECT_EQ(stage.bodies->status().severity, PhSeverity::Ok);
  for (int i = 0; i < 90; ++i)
    stage.step();
  EXPECT_EQ(stage.bodies->status().severity, PhSeverity::Warning);
  stage.answer(stage.told(), {0.0f, 0.0f, 0.0f});
  stage.step();
  EXPECT_EQ(stage.bodies->status().severity, PhSeverity::Ok);

  stage.copies->change(&S::layout, PhMeshCopyLayout::Surface, "layout");
  EXPECT_TRUE(stage.step().bodies.empty());
  EXPECT_EQ(stage.bodies->status().severity, PhSeverity::Warning);
}

namespace {

// All it is told of fall 5 cm a step.
class FallingWorld : public PhPhysicsWorld {
public:
  void rebuild(const PhPhysicsSceneSnapshot &told) override { take(told); }
  void syncFromScene(const PhPhysicsSceneSnapshot &told) override {
    take(told);
  }
  void step(double) override { _fallen += 0.05f; }
  void writeBack(PhPhysicsWriteBack &out) override {
    for (const PhPhysicsBodyDesc &body : _bodies) {
      PhPhysicsBodyWriteBack &back = out.bodies.emplace_back();
      back.bodyId = body.bodyId;
      back.nodeId = body.nodeId;
      back.hasTransform = back.transformIsWorld = true;
      back.worldTransform = body.worldTransform;
      back.worldTransform.setPosition(body.worldTransform.position() -
                                      PhVector3f(0.0f, _fallen, 0.0f));
    }
  }
  PhPhysicsRaycastResult raycast(const PhPhysicsRaycastQuery &) override {
    return {};
  }
  std::vector<PhPhysicsContactEvent> drainContactEvents() override {
    return {};
  }

private:
  void take(const PhPhysicsSceneSnapshot &told) {
    if (_bodies.size() != told.bodies.size())
      _bodies = told.bodies;
  }
  std::vector<PhPhysicsBodyDesc> _bodies;
  float _fallen = 0.0f;
};

class FallingProvider : public PhPhysicsProvider {
public:
  std::string name() const override { return "falling"; }
  PhPhysicsCapabilities capabilities() const override {
    return PhPhysicsCapabilities{}.add(PhPhysicsFeature::RigidBodies);
  }
  std::unique_ptr<PhPhysicsWorld>
  createWorld(const PhPhysicsWorldDesc &) override {
    return std::make_unique<FallingWorld>();
  }
};

} // namespace

TEST(PhCopyBodiesRuntime, FallWhileTheSceneRunsAndNeverBack) {
  auto providers = std::make_unique<PhProviderServer>();
  providers->add(std::make_shared<FallingProvider>());
  PhEngine::instance().registerSubsystem(std::move(providers));
  {
    Stage stage;
    stage.world->setProviderName("falling");
    PhSceneRuntime runtime(stage.scene);
    runtime.start();
    float before = 5.0f;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (before > 4.0f && std::chrono::steady_clock::now() < deadline) {
      runtime.update();
      if (const auto drawn = stage.bodies->drawn()) {
        const float now = placeOf((*drawn)[1]).y();
        EXPECT_LE(now, before + 1e-4f);
        before = now;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    EXPECT_LE(before, 4.0f);
    expectNear(stage.node->transform().position(), {0.0f, 5.0f, 0.0f});
    runtime.stop();
    EXPECT_FALSE(stage.bodies->drawn());
  }
  PhEngine::instance().finalize();
}

// What is drawn and what a finger meets is where physics has them.
TEST(PhCopyBodiesRender, AreDrawnAndTouchedWhereTheyAre) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";
  {
    Stage stage;
    stage.scene->start();
    const auto told = stage.step();
    stage.scene->updateContent();
    const PhPictureRay3d high{{2.0f, 5.0f, -9.0f}, {0.0f, 0.0f, 1.0f}};
    const PhPictureRay3d low{{2.0f, 1.0f, -9.0f}, {0.0f, 0.0f, 1.0f}};
    EXPECT_EQ(stage.copies->touch(high).copy, 1);
    EXPECT_LT(stage.copies->touch(low).t, 0.0f);

    stage.answer(told, {0.0f, -4.0f, 0.0f});
    stage.scene->updateContent();
    EXPECT_LT(stage.copies->touch(high).t, 0.0f);
    EXPECT_EQ(stage.copies->touch(low).copy, 1);
    const auto shown = stage.copies->readCopies();
    ASSERT_EQ(shown.size(), 3u);
    expectNear(placeOf(shown[2]), {4.0f, 1.0f, 0.0f});
    expectNear(stage.copies->worldBounds().min, {-0.5f, 0.0f, -0.5f}, 1e-3f);
    expectNear(stage.copies->worldBounds().max, {4.5f, 2.0f, 0.5f}, 1e-3f);

    stage.scene->stop();
    stage.scene->updateContent();
    EXPECT_EQ(stage.copies->touch(high).copy, 1);
    EXPECT_LT(stage.copies->touch(low).t, 0.0f);
  }
  PhEngine::instance().finalize();
}

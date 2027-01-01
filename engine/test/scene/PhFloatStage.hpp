#pragma once

#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/geometry/PhGeometryNodes.hpp>
#include <graph/nodes/geometry/PhGeometryTerrainNodes.hpp>
#include <render/PhHeightField.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <scene/3d/components/PhGeometryGraphComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhWaterSurfaceComponent3d.hpp>
#include <PhBreakStage.hpp>

#include <Eigen/Geometry>

// Things in water and on ground that a graph makes, and a physics engine that
// works them out: what each of the plugins has to come to.
namespace PhFloatStage {

using PhBreakStage::Motion;
using PhBreakStage::Stage;
using PhBreakStage::Thing;
using Shape = PhCollisionShapeType;

inline std::shared_ptr<PhWaterSurfaceComponent3d> pour(Stage &stage,
                                                       float level) {
  auto water = std::make_shared<PhWaterSurfaceComponent3d>();
  PhNode3d *node = stage.scene->createNode("Water");
  node->transform().setPosition({0.0f, level, 0.0f});
  node->addComponent(water);
  water->change(&PhWaterSurfaceComponent3d::Ripples::size,
                PhVector2f(100.0f, 100.0f), "size");
  water->change(&PhWaterSurfaceComponent3d::Waves::wind, 0.0f, "wind");
  return water;
}

inline float leanOf(const Thing &thing) {
  const PhVector3f up =
      thing.node->transform().rotation() * PhVector3f(0.0f, 1.0f, 0.0f);
  return std::acos(std::clamp(up.y(), -1.0f, 1.0f));
}

// What is pushed up by twice its weight lies half under, however heavy it is,
// and stays there; what is not sinks.
inline void floatsHalfUnder(PhPhysicsWorld &solver) {
  Stage stage;
  pour(stage, 1.0f);
  const Thing light = stage.add(Shape::Box, {1, 0.4f, 1}, {0, 2, 0});
  const Thing heavy =
      stage.add(Shape::Sphere, {1, 1, 1}, {4, 0, 0}, Motion::Dynamic, 1000.0f);
  const Thing stone = stage.add(Shape::Box, {1, 1, 1}, {-4, 2, 0});
  stone.body->setBuoyancyScale(0.0f);
  const Thing outside = stage.add(Shape::Box, {1, 1, 1}, {60, 2, 0});
  stage.play(solver, 10.0);
  EXPECT_NEAR(light.at().y(), 1.0f, 0.03f);
  EXPECT_NEAR(heavy.at().y(), 1.0f, 0.03f);
  EXPECT_LT(leanOf(light), 0.03f);
  EXPECT_LT(stone.at().y(), -5.0f);
  EXPECT_LT(outside.at().y(), stone.at().y());
  EXPECT_NEAR(light.at().x(), 0.0f, 0.01f);
}

// A raft that is put in askew comes to lie flat.
inline void rightsItself(PhPhysicsWorld &solver) {
  Stage stage;
  pour(stage, 0.0f);
  const Thing raft = stage.add(Shape::Box, {3.0f, 0.3f, 1.5f}, {0, 0.5f, 0},
                               Motion::Dynamic, 40.0f);
  raft.node->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(0.6f, Eigen::Vector3f(1, 0, 1).normalized()))));
  stage.play(solver, 0.1);
  EXPECT_GT(leanOf(raft), 0.4f);
  stage.play(solver, 8.0);
  EXPECT_LT(leanOf(raft), 0.03f);
  EXPECT_NEAR(raft.at().y(), 0.0f, 0.03f);
}

// On a sea it goes up and down with the waves.
inline void ridesTheWaves(PhPhysicsWorld &solver) {
  Stage stage;
  const auto water = pour(stage, 0.0f);
  water->change(&PhWaterSurfaceComponent3d::Waves::wind, 9.0f, "wind");
  water->change(&PhWaterSurfaceComponent3d::Waves::reach, 1e5f, "openWater");
  const Thing buoy = stage.add(Shape::Sphere, {0.6f, 0.6f, 0.6f}, {0, 0, 0});
  stage.play(solver, 3.0);
  float most = 0.0f, off = 0.0f;
  for (int i = 0; i < 120; ++i) {
    stage.play(solver, 0.1);
    const float level = water->heightAt(buoy.at());
    most = std::max(most, std::abs(level));
    off = std::max(off, std::abs(buoy.at().y() - level));
  }
  EXPECT_GT(most, 0.4f);
  EXPECT_LT(off, 0.25f);
}

// Ground from a graph is there from the first step on, as high as it is drawn.
inline void standsOnTheGround(PhPhysicsWorld &solver) {
  PhGraph graph;
  graph.setFamily(PhGeometryGraphResource::kFamily);
  const auto terrain = std::make_shared<PhGeometryTerrainNode>();
  const auto noise = std::make_shared<PhGeometryTerrainNoiseNode>();
  const auto output = std::make_shared<PhGeometryOutputNode>();
  graph.addNode(terrain);
  graph.addNode(noise);
  graph.addNode(output);
  terrain->setSize({40.0f, 40.0f});
  terrain->setCells(80);
  noise->set(&PhGeometryTerrainNoiseNode::Noise::height, 6.0f, "height");
  noise->set(&PhGeometryTerrainNoiseNode::Noise::size, 30.0f, "size");
  ASSERT_TRUE(graph.connect(terrain->findOutput("geometry"),
                            noise->findInput("geometry")));
  ASSERT_TRUE(graph.connect(noise->findOutput("geometry"),
                            output->findInput("geometry")));
  const auto resource = std::make_shared<PhGeometryGraphResource>();
  resource->setModel(PhGraphArchive::saveGraph(graph));

  Stage stage;
  PhNode3d *node = stage.scene->createNode("Ground");
  node->transform().setPosition({0.0f, 3.0f, 0.0f});
  node->addComponent(std::make_shared<PhMeshComponent3d>());
  auto shown = std::make_shared<PhGeometryGraphComponent3d>();
  shown->setGraph(PhRef<PhGeometryGraphResource>(resource));
  node->addComponent(shown);
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setDrawnMesh(PhDrawnCollision::Surface);
  node->addComponent(collider);
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(Motion::Static);
  node->addComponent(body);

  // Flat boxes that rub too well to slide off, a little above it.
  std::vector<Thing> things;
  for (const float x : {-12.0f, -4.0f, 5.0f, 13.0f})
    things.push_back(stage.add(Shape::Box, {0.6f, 0.2f, 0.6f},
                               {x, 12.0f, 0.5f * x}, Motion::Dynamic, 5.0f));
  stage.play(solver, 4.0);
  const auto met = collider->met();
  ASSERT_TRUE(met.get());
  ASSERT_TRUE(met->heightField());
  float low = 100.0f, high = -100.0f;
  for (const Thing &thing : things) {
    const float ground =
        3.0f + met->heightField()->at(thing.at().x(), thing.at().z());
    EXPECT_NEAR(thing.at().y(), ground + 0.1f, 0.12f);
    low = std::min(low, ground);
    high = std::max(high, ground);
  }
  EXPECT_GT(high - low, 0.5f) << "it is to be hills";
}

} // namespace PhFloatStage

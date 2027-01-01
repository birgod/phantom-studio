#include <core/PhGeometryModify.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <graph/PhGeometryMaker.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/geometry/PhGeometryNodes.hpp>
#include <graph/nodes/geometry/PhGeometryTerrainNodes.hpp>
#include <graph/run/PhGraphParts.hpp>
#include <render/PhHeightField.hpp>
#include <render/PhTerrain.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhGeometryGraphComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numeric>
#include <vector>

#include <gtest/gtest.h>

// Ground: what is done to it, and that things stand on it.
namespace {

using PhTerrain::Ground;
using Part = PhGeometryPart;

Ground flat(float side, int cells) {
  return *PhTerrain::read(*PhGeometryModify::grid(side, side, cells, cells));
}
Ground hills(int cells) {
  Ground ground = flat(200.0f, cells);
  PhTerrain::addNoise(
      ground,
      {.kind = PhTerrain::Rough::Ridges, .height = 60.0f, .size = 110.0f}, {});
  return ground;
}
double sumOf(const Ground &ground) {
  return std::accumulate(ground.heights.begin(), ground.heights.end(), 0.0);
}
float heightOn(const Ground &ground, float x, float z) {
  const PhVector2f at = ground.placeOf(x, z);
  return ground.heights[ground.index(int(std::lround(at.x())),
                                     int(std::lround(at.y())))];
}
// The steepest side there is, from one point to the next.
float steepest(const Ground &ground) {
  float most = 0.0f;
  for (int z = 0; z < ground.rows; ++z)
    for (int x = 0; x + 1 < ground.columns; ++x)
      most = std::max(most, std::abs(ground.heights[ground.index(x + 1, z)] -
                                     ground.heights[ground.index(x, z)]) /
                                ground.step.x());
  return most;
}

} // namespace

TEST(PhTerrain, IsAGridThatGoesUpAndDown) {
  const auto grid = PhGeometryModify::grid(20.0f, 10.0f, 8, 4);
  auto ground = PhTerrain::read(*grid);
  ASSERT_TRUE(ground);
  EXPECT_EQ(ground->columns, 9);
  EXPECT_EQ(ground->rows, 5);
  EXPECT_FLOAT_EQ(ground->step.x(), 2.5f);
  EXPECT_FLOAT_EQ(ground->first.y(), -5.0f);
  // A slope along x: it faces up and back.
  for (int z = 0; z < 5; ++z)
    for (int x = 0; x < 9; ++x)
      ground->heights[ground->index(x, z)] = 2.5f * float(x);
  const auto made = PhTerrain::write(grid, *ground);
  const auto again = PhTerrain::read(*made);
  ASSERT_TRUE(again);
  EXPECT_EQ(again->heights, ground->heights);
  const auto *normals = made->find<PhVector3f>(Part::Points, "normal");
  ASSERT_TRUE(normals);
  EXPECT_NEAR((*normals)[20].x(), -std::sqrt(0.5f), 1e-4f);
  EXPECT_NEAR((*normals)[20].y(), std::sqrt(0.5f), 1e-4f);

  // Pulled sideways, or something else altogether, it is none.
  std::vector<PhVector3f> places(made->positions().begin(),
                                 made->positions().end());
  places[20].x() += 1.0f;
  EXPECT_FALSE(PhTerrain::read(*PhGeometryModify::moved(made, places)));
  EXPECT_FALSE(PhTerrain::read(*PhGeometryModify::circle(1.0f, 12, false)));
  EXPECT_FALSE(PhTerrain::read(PhGeometry()));
}

TEST(PhTerrain, NoiseIsTheSameLandAtAnyDetail) {
  const PhTerrain::Noise noise{.height = 30.0f, .size = 60.0f, .seed = 4};
  Ground coarse = flat(200.0f, 32), fine = flat(200.0f, 128);
  PhTerrain::addNoise(coarse, noise, {});
  PhTerrain::addNoise(fine, noise, {});
  float most = 0.0f;
  for (int z = 0; z < coarse.rows; ++z)
    for (int x = 0; x < coarse.columns; ++x) {
      EXPECT_NEAR(coarse.heights[coarse.index(x, z)],
                  fine.heights[fine.index(4 * x, 4 * z)], 1e-2f);
      most = std::max(most, std::abs(coarse.heights[coarse.index(x, z)]));
    }
  EXPECT_GT(most, 5.0f);
  EXPECT_LT(most, 30.0f);
  // The offset is the land beside it.
  Ground beside = flat(200.0f, 32);
  PhTerrain::Noise moved = noise;
  moved.offset = {200.0f, 0.0f};
  PhTerrain::addNoise(beside, moved, {});
  EXPECT_NEAR(beside.heights[beside.index(0, 7)],
              coarse.heights[coarse.index(32, 7)], 1e-2f);
  // None of it where none is asked for.
  std::vector<float> much(coarse.count(), 0.0f);
  Ground still = flat(200.0f, 32);
  PhTerrain::addNoise(still, noise, much);
  EXPECT_EQ(sumOf(still), 0.0);
}

TEST(PhTerrain, TerracesAreFlatAndSteep) {
  Ground ground = flat(100.0f, 100);
  for (int z = 0; z < ground.rows; ++z)
    for (int x = 0; x < ground.columns; ++x)
      ground.heights[ground.index(x, z)] = 0.2f * float(x); // to 20 m
  PhTerrain::terrace(ground, {.step = 5.0f, .sharpness = 0.9f}, {});
  int flats = 0;
  for (int x = 0; x + 1 < ground.columns; ++x) {
    const float up = ground.heights[size_t(x) + 1] - ground.heights[size_t(x)];
    EXPECT_GE(up, -1e-4f);
    flats += up < 1e-3f;
  }
  EXPECT_GT(flats, 80);
  EXPECT_NEAR(ground.heights[0], 0.0f, 1e-3f);
  EXPECT_NEAR(ground.heights[100], 20.0f, 1e-3f);
}

TEST(PhTerrain, WhatIsTooSteepSlidesDown) {
  Ground ground = flat(40.0f, 40);
  ground.heights[ground.index(20, 20)] = 60.0f;
  const double before = sumOf(ground);
  PhTerrain::slump(ground, {.angle = 30.0f, .passes = 2000}, {});
  EXPECT_NEAR(sumOf(ground), before, 1e-2 * before) << "none is lost";
  EXPECT_LT(steepest(ground), std::tan(33.0f / 57.29578f));
  // A heap that is round.
  EXPECT_GT(heightOn(ground, 0.0f, 0.0f), 1.0f);
  EXPECT_NEAR(heightOn(ground, 3.0f, 0.0f), heightOn(ground, 0.0f, -3.0f),
              0.05f);
}

// Valleys are cut and filled, no more comes of it than there was, and how many
// threads there are does not matter.
TEST(PhTerrain, RainWearsIt) {
  const Ground was = hills(256);
  Ground ground = was, again = was;
  PhTerrain::erode(ground, {}, {});
  PhTerrain::erode(again, {}, {});
  EXPECT_EQ(ground.heights, again.heights);
  double worn = 0.0, settled = 0.0;
  for (size_t i = 0; i < ground.count(); ++i) {
    ASSERT_TRUE(std::isfinite(ground.heights[i]));
    const float change = ground.heights[i] - was.heights[i];
    (change < 0.0f ? worn : settled) += std::abs(change);
  }
  EXPECT_GT(worn / double(ground.count()), 0.1);
  EXPECT_GT(settled, 0.1 * worn);
  EXPECT_LT(settled, 1.05 * worn);
  const auto [low, high] = std::ranges::minmax(was.heights);
  const auto [lower, higher] = std::ranges::minmax(ground.heights);
  EXPECT_GT(lower, low - 0.3f * (high - low));
  EXPECT_LE(higher, high + 1.0f);

  // Where there is to be none it stays as it is.
  std::vector<float> much(was.count(), 1.0f);
  for (int z = 0; z < was.rows; ++z)
    for (int x = 0; x < was.columns / 2; ++x)
      much[was.index(x, z)] = 0.0f;
  Ground half = was;
  PhTerrain::erode(half, {}, much);
  EXPECT_NEAR(half.heights[was.index(40, 100)], was.heights[was.index(40, 100)],
              0.02f);
}

TEST(PhTerrain, FitsARoadAndAHouse) {
  Ground ground = hills(200);
  const Ground was = ground;
  auto road = std::make_shared<PhGeometry>();
  road->setPositions({{-120.0f, 5.0f, 40.0f}, {120.0f, 25.0f, 40.0f}});
  road->setFaces({0, 1}, {0, 2}, {PhGeometry::FaceKind::Line});
  PhTerrain::fit(ground, *road, {.width = 6.0f, .blend = 5.0f}, {});
  EXPECT_NEAR(heightOn(ground, 0.0f, 40.0f), 15.0f, 0.01f);
  EXPECT_NEAR(heightOn(ground, 60.0f, 42.0f), 20.0f, 0.01f);
  EXPECT_EQ(heightOn(ground, 0.0f, 52.0f), heightOn(was, 0.0f, 52.0f));

  PhMatrix4f place = PhMatrix4f::Identity();
  place(1, 3) = 30.0f;
  place(2, 3) = -50.0f;
  const auto floor =
      PhGeometryModify::transform(PhGeometryModify::grid(20, 10, 1, 1), place);
  Ground raised = was;
  PhTerrain::fit(raised, *floor,
                 {.way = PhTerrain::Fit::Raise, .blend = 0.0f, .offset = -1.0f},
                 {});
  EXPECT_NEAR(heightOn(raised, 0.0f, -50.0f),
              std::max(heightOn(was, 0.0f, -50.0f), 29.0f), 0.01f);
  EXPECT_NEAR(heightOn(raised, 9.0f, -54.0f),
              std::max(heightOn(was, 9.0f, -54.0f), 29.0f), 0.01f);
  EXPECT_EQ(heightOn(raised, 12.0f, -50.0f), heightOn(was, 12.0f, -50.0f));
  // The far side of the ground, and beyond it, is no trouble.
  place(0, 3) = 500.0f;
  PhTerrain::fit(
      raised,
      *PhGeometryModify::transform(PhGeometryModify::grid(20, 10, 1, 1), place),
      {}, {});
}

TEST(PhTerrain, KnowsWhereWaterRuns) {
  // A valley along z that falls towards its end.
  Ground ground = flat(100.0f, 100);
  for (int z = 0; z < ground.rows; ++z)
    for (int x = 0; x < ground.columns; ++x)
      ground.heights[ground.index(x, z)] =
          std::abs(float(x - 50)) - 0.1f * float(z);
  const PhTerrain::Look look = PhTerrain::look(ground, 4.0f);
  EXPECT_NEAR(look.slope[ground.index(20, 50)], 45.0f, 1.0f);
  EXPECT_GT(look.hollow[ground.index(50, 50)], 0.5f);
  EXPECT_NEAR(look.hollow[ground.index(20, 50)], 0.0f, 0.05f);
  EXPECT_GT(look.flow[ground.index(50, 99)], 0.85f);
  EXPECT_LT(look.flow[ground.index(10, 50)], 0.4f);
}

// ── In a graph ───────────────────────────────────────────────────────────────

TEST(PhTerrainGraph, ItsValuesSayWhereThingsGrow) {
  PhGraph graph;
  graph.setFamily(PhGeometryGraphResource::kFamily);
  const auto add = [&]<typename T>(std::shared_ptr<T> node) {
    graph.addNode(node);
    return node;
  };
  const auto terrain = add(std::make_shared<PhGeometryTerrainNode>());
  const auto noise = add(std::make_shared<PhGeometryTerrainNoiseNode>());
  const auto erode = add(std::make_shared<PhGeometryErodeNode>());
  const auto values = add(std::make_shared<PhGeometryTerrainValuesNode>());
  const auto keep = add(std::make_shared<PhGeometryDeleteNode>());
  const auto output = add(std::make_shared<PhGeometryOutputNode>());
  terrain->setCells(64);
  terrain->setSize({200.0f, 100.0f});
  noise->setWhere("position.x > 0");
  keep->setWhere("slope > 20 || flow > 1");
  const auto wire = [&](PhGraphNode &from, PhGraphNode &to) {
    ASSERT_TRUE(
        graph.connect(from.findOutput("geometry"), to.findInput("geometry")));
  };
  wire(*terrain, *noise);
  wire(*noise, *erode);
  wire(*erode, *values);
  wire(*values, *output);
  PhGeometryMaker maker;
  const auto make = [&] {
    auto model = std::make_shared<PhInlinedGraph>();
    model->model = PhGraphArchive::saveGraph(graph);
    PhGeometryMaker::Request request;
    request.model = std::move(model);
    return maker.make(request);
  };
  auto made = make();
  ASSERT_TRUE(made.geometry) << made.status.message;
  EXPECT_EQ(made.geometry->pointCount(), 65u * 33u);
  for (const char *name :
       {"worn", "settled", "height", "slope", "hollow", "flow"})
    EXPECT_TRUE(made.geometry->find<float>(Part::Points, name)) << name;
  // Flat where the noise was not to be.
  EXPECT_NEAR(made.geometry->positions()[33 * 0 + 5].y(), 0.0f, 0.01f);

  // What is no ground is said to be none.
  wire(*values, *keep);
  const auto late = add(std::make_shared<PhGeometryErodeNode>());
  wire(*keep, *late);
  ASSERT_TRUE(graph.connect(late->findOutput("geometry"),
                            output->findInput("geometry")));
  made = make();
  const auto report = made.nodes.find(late->id());
  ASSERT_NE(report, made.nodes.end());
  EXPECT_NE(report->second.said.message.find("no ground"), std::string::npos)
      << report->second.said.message;
}

// ── To stand on ──────────────────────────────────────────────────────────────

TEST(PhTerrainCollision, AGridMeshIsGround) {
  const auto grid = PhGeometryModify::grid(20.0f, 10.0f, 40, 20);
  Ground ground = *PhTerrain::read(*grid);
  for (int z = 0; z < ground.rows; ++z)
    for (int x = 0; x < ground.columns; ++x)
      ground.heights[ground.index(x, z)] = 0.1f * float(x) + 0.05f * float(z);
  const auto mesh =
      PhGeometryModify::toMesh(PhTerrain::write(grid, ground), nullptr);
  const auto field = PhHeightField::read(*mesh, 1025);
  ASSERT_TRUE(field);
  EXPECT_EQ(field->columns, 41u);
  EXPECT_EQ(field->rows, 21u);
  EXPECT_FLOAT_EQ(field->half.x(), 10.0f);
  EXPECT_NEAR(field->at(0.0f, 0.0f), 2.0f + 0.5f, 1e-3f);
  EXPECT_NEAR(field->at(10.0f, -5.0f), 4.0f, 1e-3f);
  EXPECT_LE(field->range.x(), 0.0f);
  EXPECT_GE(field->range.y(), 5.0f);
  const auto fewer = PhHeightField::read(*mesh, 11);
  ASSERT_TRUE(fewer);
  EXPECT_EQ(fewer->columns, 11u);
  EXPECT_NEAR(fewer->at(5.0f, 2.0f), 3.0f + 0.7f, 1e-3f);
  // What is no ground is not taken for it.
  EXPECT_FALSE(
      PhHeightField::read(*PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1), 1025));
  EXPECT_FALSE(
      PhHeightField::read(*PhPrimitiveMesh3d::makeSphereGeometry(1.0f), 1025));
}

// What a graph makes is met as soon as the scene runs, and as it is by now.
TEST(PhTerrainCollision, AColliderGoesByWhatAGraphMakes) {
  PhGraph graph;
  graph.setFamily(PhGeometryGraphResource::kFamily);
  const auto terrain = std::make_shared<PhGeometryTerrainNode>();
  const auto noise = std::make_shared<PhGeometryTerrainNoiseNode>();
  const auto output = std::make_shared<PhGeometryOutputNode>();
  graph.addNode(terrain);
  graph.addNode(noise);
  graph.addNode(output);
  terrain->setCells(64);
  ASSERT_TRUE(graph.connect(terrain->findOutput("geometry"),
                            noise->findInput("geometry")));
  ASSERT_TRUE(graph.connect(noise->findOutput("geometry"),
                            output->findInput("geometry")));
  const auto resource = std::make_shared<PhGeometryGraphResource>();
  resource->setModel(PhGraphArchive::saveGraph(graph));

  PhScene3d scene;
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  scene.createNode("World")->addComponent(world);
  PhNode3d *node = scene.createNode("Ground");
  node->transform().setScale({2.0f, 1.0f, 2.0f});
  node->addComponent(std::make_shared<PhMeshComponent3d>());
  auto shown = std::make_shared<PhGeometryGraphComponent3d>();
  shown->setGraph(PhRef<PhGeometryGraphResource>(resource));
  node->addComponent(shown);
  auto collider = std::make_shared<PhColliderComponent3d>();
  node->addComponent(collider);
  // As large as its node for the body it is of.
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Static);
  node->addComponent(body);
  scene.load();

  EXPECT_FALSE(collider->met().get());
  collider->setDrawnMesh(PhDrawnCollision::Surface);
  scene.start();
  scene.step(1.0 / 60.0);
  auto told = scene.buildPhysicsSnapshot(world.get());
  ASSERT_EQ(told.shapes.size(), 1u);
  EXPECT_EQ(told.shapes[0].type, PhCollisionShapeType::HeightField);
  ASSERT_TRUE(told.shapes[0].heights);
  EXPECT_FLOAT_EQ(told.shapes[0].heights->half.x(), 200.0f);
  EXPECT_EQ(told.shapes[0].heights->columns, 65u);

  collider->setDrawnMesh(PhDrawnCollision::Hull);
  scene.step(1.0 / 60.0);
  told = scene.buildPhysicsSnapshot(world.get());
  ASSERT_EQ(told.shapes.size(), 1u);
  EXPECT_EQ(told.shapes[0].type, PhCollisionShapeType::ConvexHull);
  ASSERT_TRUE(told.shapes[0].mesh);
  EXPECT_NEAR(told.shapes[0].mesh->localBounds().max.x(), 200.0f, 0.01f);

  collider->setDrawnMesh(PhDrawnCollision::Off);
  scene.step(1.0 / 60.0);
  told = scene.buildPhysicsSnapshot(world.get());
  EXPECT_TRUE(told.shapes.empty());
  scene.stop();
}

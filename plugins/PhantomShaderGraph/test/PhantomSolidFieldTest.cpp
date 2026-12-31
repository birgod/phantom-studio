#include <PhEngine.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <core/PhShowClock.hpp>
#include <graph/nodes/geometry/PhGeometryFlowNodes.hpp>
#include <graph/nodes/geometry/PhGeometryNodes.hpp>
#include <render/PhDistanceField.hpp>
#include <render/PhMeshCopySettings.hpp>
#include <render/PhParticleSystem.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhFieldEmitterComponent3d.hpp>
#include <scene/3d/components/PhGeometryGraphComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhParticleForceComponent3d.hpp>
#include <scene/3d/components/PhSolidComponent3d.hpp>
#include <scene/3d/components/PhVolumeFieldComponent3d.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSolidNodes.hpp"
#include "PhShaderTextureNodes.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// How far places are from a solid, and what goes by that: copies in it, and
// particles and smoke that meet it.
namespace {

using namespace std::chrono_literals;

constexpr float kRadius = 0.7f;
constexpr double kFrame = 1.0 / 60.0;

class PhSolidField : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
    if (_engineReady)
      PhEngine::instance()
          .getSubsystem<PhProviderServer>()
          .add<PhShaderGraphCompiler>(
              std::make_shared<PhShaderCross>(bundle()));
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  TempProject project;
  PhScene3d scene;
  std::shared_ptr<PhGeometryGraphResource> graph;
  PhNode3d *node = nullptr;
  std::shared_ptr<PhSolidComponent3d> solid;
  double now = 0.0;

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    graph = std::make_shared<PhGeometryGraphResource>();
    node = add("Solid");
    solid = std::make_shared<PhSolidComponent3d>();
    solid->setGraph(PhRef<PhGeometryGraphResource>(graph));
    node->addComponent(solid);
    scene.load();
    scene.advanceContent(now);
  }
  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }

  void compile(Drawing &drawing, PhShaderNode *shape,
               const char *out = "distance") {
    auto *output = drawing.add<PhShaderSolidOutputNode>();
    drawing.wire(shape, out, output, "distance");
    graph->setModel(drawing.model());
    ASSERT_TRUE(graph->waitBuilt(60s));
    ASSERT_TRUE(graph->issues().empty()) << text(graph->issues());
    ASSERT_TRUE(graph->program());
  }
  // One that says it is `faster` times as far as it is.
  void compileBall(float faster = 1.0f) {
    Drawing drawing(PhGeometryGraphResource::kFamily);
    auto *ball = drawing.add<PhShaderSolidSphereNode>();
    ball->setRadius(kRadius);
    auto *times = drawing.add<PhShaderMathNode>();
    times->setOperation(PhShaderMathNode::Operation::Multiply);
    times->setB(faster);
    drawing.wire(ball, "distance", times, "a");
    compile(drawing, times, "out");
  }
  void compileBox(const PhVector3f &size) {
    Drawing drawing(PhGeometryGraphResource::kFamily);
    auto *box = drawing.add<PhShaderSolidBoxNode>();
    box->setSize(size);
    compile(drawing, box);
  }
  // Its radius, which others may set.
  void compileBallOf(const char *parameter) {
    Drawing drawing(PhGeometryGraphResource::kFamily);
    auto *radius = drawing.add<PhShaderFloatNode>();
    radius->setParameter(parameter);
    radius->setValue(kRadius);
    auto *ball = drawing.add<PhShaderSolidSphereNode>();
    drawing.wire(radius, "out", ball, "radius");
    compile(drawing, ball);
  }

  // As it is once nothing about it is under way.
  PhSolidComponent3d::Measured measured() const {
    auto measured = solid->measured();
    for (int i = 0; i < 400 && solid->isMeasuring(); ++i) {
      std::this_thread::sleep_for(5ms);
      measured = solid->measured();
    }
    return measured;
  }
  void run(double seconds, double frame = kFrame) {
    for (const double end = now + seconds; now < end - 1e-6;) {
      now += frame;
      scene.advanceContent(now);
    }
  }
};

bool PhSolidField::_engineReady = false;

// A ball as a mesh, by way of a geometry graph.
class PhSolidMesh : public PhSolidField {
protected:
  std::shared_ptr<PhMeshComponent3d> mesh =
      std::make_shared<PhMeshComponent3d>();
  std::shared_ptr<PhGeometryGraphComponent3d> geometry =
      std::make_shared<PhGeometryGraphComponent3d>();

  void draw(PhShaderNode *shape, Drawing &drawing, const char *from) {
    auto *made = drawing.add<PhGeometrySolidNode>();
    made->setCells(48);
    auto *up = drawing.add<PhGeometryTransformNode>();
    up->setTranslation({0.0f, 2.0f, 0.0f});
    auto *output = drawing.add<PhGeometryOutputNode>();
    drawing.wire(shape, from, made, "distance");
    drawing.wire(made, "geometry", up, "geometry");
    drawing.wire(up, "geometry", output, "geometry");
    graph->setModel(drawing.model());
  }
  void place() {
    PhNode3d *shown = add("Shown");
    shown->addComponent(mesh);
    shown->addComponent(geometry);
    geometry->setGraph(PhRef<PhGeometryGraphResource>(graph));
  }
  std::shared_ptr<PhMesh3d> settled() {
    for (int i = 0; i < 6000; ++i) {
      run(kFrame);
      if (!geometry->isWorking())
        break;
      std::this_thread::sleep_for(5ms);
    }
    EXPECT_FALSE(geometry->isWorking());
    PhMesh3dResource *drawn = mesh->drawnMesh();
    return drawn ? drawn->mesh() : nullptr;
  }
};

// The most that `field` is off from `distance` where that is less than `within`
// either way.
float off(const PhDistanceField &field, float within,
          const std::function<float(const Eigen::Vector3f &)> &distance) {
  float worst = 0.0f;
  size_t i = 0, asked = 0;
  for (uint32_t z = 0; z < field.corners[2]; ++z)
    for (uint32_t y = 0; y < field.corners[1]; ++y)
      for (uint32_t x = 0; x < field.corners[0]; ++x, ++i) {
        const Eigen::Vector3f at =
            field.origin.toEigen() +
            field.cell * Eigen::Vector3f(float(x), float(y), float(z));
        const float expected = distance(at);
        if (std::abs(expected) > within)
          continue;
        ++asked;
        worst = std::max(worst, std::abs(field.values[i] - expected));
      }
  EXPECT_GT(asked, 1000u);
  return worst;
}

float fromBall(const Eigen::Vector3f &p) { return p.norm() - kRadius; }

// A point that goes up at a metre a second.
PhParticleSettings single() {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = 1;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Point;
  s.spread = 0.0f;
  s.speed = PhVector2f(1.0f, 1.0f);
  s.gravity = PhVector3f(0.0f, 0.0f, 0.0f);
  s.size = PhVector2f(0.2f, 0.2f);
  s.collision = PhParticleCollision::Bounce;
  s.collisionSize = 1.0f;
  s.friction = 0.0f;
  s.bounce = 0.0f;
  return s;
}

} // namespace

TEST_F(PhSolidField, IsWhatTheGraphSays) {
  EXPECT_FALSE(measured().field) << "there is no shader";
  compileBall();
  EXPECT_FALSE(solid->measured().field) << "nobody waits for the GPU";
  EXPECT_TRUE(solid->hasLiveContent());
  const auto ball = measured();
  ASSERT_TRUE(ball.field);
  EXPECT_TRUE(ball.field->isSolid);
  EXPECT_LT(off(*ball.field, 0.25f, fromBall), 1e-3f);
  EXPECT_EQ(measured().field, ball.field) << "nothing about it is another";

  const PhVector3f size(1.0f, 0.6f, 1.4f);
  compileBox(size);
  const auto box = measured();
  ASSERT_TRUE(box.field);
  EXPECT_LT(off(*box.field, 0.2f,
                [&](const Eigen::Vector3f &p) {
                  const Eigen::Vector3f q =
                      p.cwiseAbs() - 0.5f * size.toEigen();
                  return q.cwiseMax(0.0f).norm() + std::min(q.maxCoeff(), 0.0f);
                }),
            0.3f * box.field->cell);
}

// Most graphs only say what is near enough to go along a ray by.
TEST_F(PhSolidField, IsRightWhereTheGraphIsNot) {
  for (const float faster : {4.0f, 0.4f}) {
    compileBall(faster);
    const auto ball = measured();
    ASSERT_TRUE(ball.field);
    const float cell = ball.field->cell;
    EXPECT_LT(off(*ball.field, cell, fromBall), 0.05f * cell) << faster;
    // And nowhere further off than it is. Not in its very middle, round which
    // the way out turns within a cell or so.
    size_t i = 0;
    for (uint32_t z = 0; z < ball.field->corners[2]; ++z)
      for (uint32_t y = 0; y < ball.field->corners[1]; ++y)
        for (uint32_t x = 0; x < ball.field->corners[0]; ++x, ++i) {
          const float is =
              fromBall(ball.field->origin.toEigen() +
                       cell * Eigen::Vector3f(float(x), float(y), float(z)));
          if (is < 4.0f * cell - kRadius)
            continue;
          ASSERT_LE(std::abs(ball.field->values[i]),
                    std::abs(is) + 0.05f * cell)
              << faster;
        }
  }
}

// In metres, whatever the node does.
TEST_F(PhSolidField, GrowsWithItsNode) {
  compileBall();
  node->transform().setPosition({3.0f, 1.0f, 2.0f});
  node->transform().setScale({2.0f, 2.0f, 2.0f});
  const auto large = measured();
  ASSERT_TRUE(large.field);
  EXPECT_LT(off(*large.field, 0.5f,
                [](const Eigen::Vector3f &p) { return p.norm() - 1.4f; }),
            2e-3f);
  EXPECT_LT((large.half - PhVector3f(solid->size())).norm(), 1e-5f);
  EXPECT_NEAR(large.frame(0, 0), 1.0f, 1e-5f);
  EXPECT_NEAR(large.frame(0, 3), 3.0f, 1e-5f);
  // To move or turn it changes nothing in it.
  node->transform().setPosition({0.0f, 1.0f, 0.0f});
  node->transform().setRotation(
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.4f, 0.8f, 0.2f)));
  EXPECT_EQ(measured().field, large.field);

  node->transform().setScale({2.0f, 1.0f, 0.5f});
  const auto egg = measured();
  ASSERT_TRUE(egg.field);
  EXPECT_NE(egg.field, large.field);
  const Eigen::Vector3f radii(1.4f, 0.7f, 0.35f);
  // On which side a place is, and where the surface is.
  size_t i = 0;
  for (uint32_t z = 0; z < egg.field->corners[2]; ++z)
    for (uint32_t y = 0; y < egg.field->corners[1]; ++y)
      for (uint32_t x = 0; x < egg.field->corners[0]; ++x, ++i) {
        const Eigen::Vector3f p =
            egg.field->origin.toEigen() +
            egg.field->cell * Eigen::Vector3f(float(x), float(y), float(z));
        // Near the surface the distance is this over how fast it changes.
        const Eigen::Vector3f q = p.cwiseQuotient(radii);
        const float slope =
            q.cwiseQuotient(radii).norm() / std::max(q.norm(), 1e-6f);
        const float away = (q.norm() - 1.0f) / slope;
        if (std::abs(away) < egg.field->cell)
          ASSERT_NEAR(egg.field->values[i], away, 0.2f * egg.field->cell);
        else
          ASSERT_EQ(egg.field->values[i] < 0.0f, away < 0.0f);
      }
}

TEST_F(PhSolidField, IsAnotherWhenTheShapeIs) {
  compileBallOf("radius");
  const auto before = measured();
  ASSERT_TRUE(before.field);
  run(0.1);
  EXPECT_EQ(measured().field, before.field) << "it does not read the clock";
  solid->setValue("radius", PhVariant(0.4));
  EXPECT_EQ(solid->measured().field, before.field) << "until there is another";
  const auto after = measured();
  ASSERT_NE(after.field, before.field);
  EXPECT_LT(off(*after.field, 0.25f,
                [](const Eigen::Vector3f &p) { return p.norm() - 0.4f; }),
            1e-3f);
  // How it is drawn is nothing to it.
  solid->setSteps(300);
  EXPECT_EQ(measured().field, after.field);
  solid->setSize({1.0f, 1.0f, 1.0f});
  EXPECT_NE(measured().field, after.field);
  node->transform().setScale({0.0f, 1.0f, 1.0f});
  EXPECT_FALSE(measured().field);
}

TEST_F(PhSolidField, ReadsItsTextures) {
  // Without one it is white: half a metre.
  Drawing drawing(PhGeometryGraphResource::kFamily);
  auto *picture = drawing.add<PhShaderTextureNode>();
  auto *half = drawing.add<PhShaderMathNode>();
  half->setOperation(PhShaderMathNode::Operation::Multiply);
  half->setB(0.5f);
  picture->setTexture("texture");
  drawing.wire(picture, "a", half, "a");
  auto *ball = drawing.add<PhShaderSolidSphereNode>();
  drawing.wire(half, "out", ball, "radius");
  compile(drawing, ball);
  const auto measure = measured();
  ASSERT_TRUE(measure.field);
  EXPECT_LT(off(*measure.field, 0.25f,
                [](const Eigen::Vector3f &p) { return p.norm() - 0.5f; }),
            1e-3f);
}

TEST_F(PhSolidField, CopiesFillIt) {
  compileBox({1.5f, 1.0f, 1.0f});
  solid->setSize({1.5f, 1.0f, 1.0f});
  node->transform().setPosition({2.0f, 0.0f, 0.0f});
  node->transform().setScale({1.0f, 2.0f, 1.0f});
  // Drawn or not.
  solid->setEnabled(false);
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  auto *holder = add("Copies");
  auto shape = std::make_shared<PhMeshComponent3d>();
  shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(0.4f, 0.4f, 0.4f))));
  holder->addComponent(shape);
  copies->change(&PhMeshCopySettings::layout, PhMeshCopyLayout::Volume,
                 "layout");
  copies->change(&PhMeshCopySettings::spacing, PhVector3f(0.5f, 0.5f, 0.5f),
                 "spacing");
  copies->setSource(PhRef<PhNode3d>(node));
  holder->addComponent(copies);
  run(kFrame);
  EXPECT_TRUE(copies->hasLiveContent()) << "nobody would come back for them";
  for (int i = 0; i < 400 && copies->copyCount() == 0; ++i) {
    std::this_thread::sleep_for(5ms);
    run(kFrame);
  }
  EXPECT_EQ(copies->copyCount(), 3u * 4u * 2u);
  EXPECT_FALSE(copies->hasLiveContent());
  EXPECT_EQ(copies->status().severity, PhSeverity::Ok);
}

// One particle under the solid, on its way up.
TEST_F(PhSolidField, ParticlesRunIntoIt) {
  compileBall();
  node->transform().setPosition({0.0f, 2.0f, 0.0f});
  ASSERT_TRUE(measured().field);
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(single());
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(asset));
  add("Emitter")->addComponent(emitter);
  const auto height = [&] {
    measured();
    emitter->stop();
    scene.updateContent();
    emitter->seek(3.0);
    scene.updateContent();
    const auto alive = emitter->system().read();
    return alive.size() == 1 ? alive[0].position[1] : -1.0f;
  };
  EXPECT_NEAR(height(), 3.0f, 1e-3f) << "not unless it is asked to";
  solid->setCollisionLayer(4);
  EXPECT_NEAR(height(), 1.2f, 5e-3f);
  node->transform().setScale({0.5f, 0.5f, 0.5f});
  EXPECT_NEAR(height(), 1.55f, 5e-3f);
  emitter->setCollisionMask(~4u);
  EXPECT_NEAR(height(), 3.0f, 1e-3f);
  emitter->setCollisionMask(4u);
  EXPECT_NEAR(height(), 1.55f, 5e-3f);
  solid->setEnabled(false);
  EXPECT_NEAR(height(), 3.0f, 1e-3f);
}

TEST_F(PhSolidField, AForceDrawsThemToIt) {
  compileBall();
  node->transform().setPosition({0.0f, 2.0f, 0.0f});
  auto force = std::make_shared<PhParticleForceComponent3d>();
  force->change(&PhParticleForce::kind, PhParticleForceKind::Surface, "kind");
  force->setTarget(PhRef<PhNode3d>(node));
  add("Force")->addComponent(force);
  force->placed();
  const auto field = measured();
  ASSERT_TRUE(field.field);
  const auto placed = force->placed();
  EXPECT_EQ(placed.field, field.field);
  EXPECT_NEAR(placed.matrix(1, 3), 2.0f, 1e-6f);
}

TEST_F(PhSolidField, SmokeComesOutOfIt) {
  compileBox({0.4f, 0.4f, 0.4f});
  solid->setSize({1.0f, 1.0f, 1.0f});
  node->transform().setPosition({0.3f, 0.0f, 0.0f});
  ASSERT_TRUE(measured().field);
  auto field = std::make_shared<PhVolumeFieldComponent3d>();
  field->change(&PhVolumeSolver::Settings::cellSize, 1.0f / 16.0f, "test");
  field->change(&PhVolumeSolver::Settings::turbulence, 0.0f, "test");
  field->change(&PhVolumeSolver::Settings::lift, 0.0f, "test");
  add("Field")->addComponent(field);
  auto emitter = std::make_shared<PhFieldEmitterComponent3d>();
  emitter->setHeat(0.0f);
  emitter->setSoftness(0.0f);
  add("Emitter")->addComponent(emitter);

  struct Smoke {
    double sum = 0.0;
    PhVector3f middle = PhVector3f::Zero();
    double wide = 0.0; // how far from its middle, on the whole
    double far = 0.0;  // of it, that is out of the solid by a good deal
  };
  const auto smoke = [&] {
    field->stop();
    field->play();
    run(0.5, 1.0 / 30.0);
    const auto cells = field->solver().readSmoke();
    const auto &n = field->solver().grid().smoke;
    const float cell =
        field->solver().grid().flowCell / float(field->solver().grid().ratio);
    const auto each = [&](const auto &use) {
      size_t i = 0;
      for (uint32_t z = 0; z < n[2]; ++z)
        for (uint32_t y = 0; y < n[1]; ++y)
          for (uint32_t x = 0; x < n[0]; ++x, ++i)
            use(double(cells[i][3]),
                Eigen::Vector3f((float(x) + 0.5f - 0.5f * float(n[0])) * cell,
                                (float(y) + 0.5f - 0.5f * float(n[1])) * cell,
                                (float(z) + 0.5f - 0.5f * float(n[2])) * cell));
    };
    Smoke smoke;
    Eigen::Vector3d moment = Eigen::Vector3d::Zero();
    each([&](double much, const Eigen::Vector3f &at) {
      smoke.sum += much;
      moment += much * at.cast<double>();
    });
    const Eigen::Vector3d middle = moment / std::max(smoke.sum, 1e-9);
    smoke.middle = PhVector3f(Eigen::Vector3f(middle.cast<float>()));
    each([&](double much, const Eigen::Vector3f &at) {
      smoke.wide += much * (at.cast<double>() - middle).norm();
      if ((at - Eigen::Vector3f(0.3f, 0.0f, 0.0f)).cwiseAbs().maxCoeff() > 0.3f)
        smoke.far += much;
    });
    smoke.wide /= std::max(smoke.sum, 1e-9);
    return smoke;
  };
  // As much, and there, as out of a box as large.
  emitter->setShape(PhFieldEmitterShape::Box);
  emitter->setBoxSize({0.4f, 0.4f, 0.4f});
  emitter->node()->transform().setPosition({0.3f, 0.0f, 0.0f});
  smoke(); // the first has a step less
  const Smoke box = smoke();
  ASSERT_GT(box.sum, 0.0);
  emitter->node()->transform().setPosition({-5.0f, 0.0f, 0.0f});
  emitter->setSource(PhRef<PhNode3d>(node));
  const Smoke of = smoke();
  EXPECT_NEAR(of.sum / box.sum, 1.0, 0.03);
  EXPECT_LT((of.middle - box.middle).norm(), 0.01f);
  EXPECT_NEAR(of.wide / box.wide, 1.0, 0.03);

  // Blown outwards, it gets further out.
  EXPECT_EQ(of.far, 0.0);
  emitter->setOutward(1.0f);
  emitter->setGrip(20.0f);
  EXPECT_GT(smoke().far, 0.0);

  node->setActive(false);
  EXPECT_EQ(smoke().sum, 0.0);
}

TEST(PhSolidCollision, IsSavedAndReadBack) {
  PhSolidComponent3d solid, again;
  EXPECT_EQ(solid.collisionLayer(), 0u);
  solid.setCollisionLayer(6);
  PhReflectionArchive::load(
      &again, again.typeInfo(),
      PhReflectionArchive::save(&solid, solid.typeInfo()));
  EXPECT_EQ(again.collisionLayer(), 6u);
}

// ── As a mesh ────────────────────────────────────────────────────────────────

TEST_F(PhSolidMesh, IsAMeshForWhatFollows) {
  Drawing drawing(PhGeometryGraphResource::kFamily);
  auto *ball = drawing.add<PhShaderSolidSphereNode>();
  ball->setRadius(kRadius);
  draw(ball, drawing, "distance");
  place();
  auto drawn = settled();
  ASSERT_TRUE(drawn) << geometry->status().message;
  ASSERT_TRUE(graph->issues().empty()) << text(graph->issues());
  ASSERT_GT(drawn->vertexCount(), 500u) << geometry->status().message;
  for (const auto &vertex : drawn->vertices()) {
    const Eigen::Vector3f at =
        vertex.position.toEigen() - Eigen::Vector3f(0.0f, 2.0f, 0.0f);
    ASSERT_NEAR(at.norm(), kRadius, 0.01f);
    ASSERT_GT(vertex.normal.toEigen().dot(at.normalized()), 0.95f);
  }
  EXPECT_FALSE(geometry->hasLiveContent()) << "and then it rests";

  // An edit of the solid is one of the mesh.
  ball->setRadius(0.4f);
  graph->setModel(drawing.model());
  drawn = settled();
  EXPECT_NEAR(drawn->localBounds().max.y(), 2.4f, 0.01f);
}

TEST_F(PhSolidMesh, SaysWhatIsWrong) {
  Drawing drawing(PhGeometryGraphResource::kFamily);
  auto *ball = drawing.add<PhShaderSolidSphereNode>();
  draw(ball, drawing, "distance");
  auto *box = drawing.add<PhShaderSolidBoxNode>();
  auto *other = drawing.add<PhShaderSolidOutputNode>();
  drawing.wire(box, "distance", other, "distance");
  graph->setModel(drawing.model());
  place();
  settled();
  EXPECT_EQ(geometry->status().severity, PhSeverity::Error);
  EXPECT_NE(geometry->status().message.find("one solid"), std::string::npos)
      << geometry->status().message;
}

// ⚠️ Last: the clock cannot be let go of again (PhShowClock).
TEST_F(PhSolidField, IsNeverBehindInAMovie) {
  Drawing drawing(PhGeometryGraphResource::kFamily);
  auto *time = drawing.add<PhShaderTimeNode>();
  auto *ball = drawing.add<PhShaderSolidSphereNode>();
  drawing.wire(time, "time", ball, "radius");
  compile(drawing, ball);
  PhShowClock::drive(0);
  for (const double at : {0.3, 0.5, 0.7}) {
    scene.advanceContent(at);
    const auto ball = solid->measured();
    ASSERT_TRUE(ball.field);
    EXPECT_LT(
        off(*ball.field, 0.2f,
            [&](const Eigen::Vector3f &p) { return p.norm() - float(at); }),
        1e-3f);
  }
}

TEST_F(PhSolidMesh, IsNeverBehindInAMovie) {
  PhShowClock::drive(0);
  Drawing drawing(PhGeometryGraphResource::kFamily);
  auto *time = drawing.add<PhShaderTimeNode>();
  auto *ball = drawing.add<PhShaderSolidSphereNode>();
  drawing.wire(time, "time", ball, "radius");
  draw(ball, drawing, "distance");
  place();
  for (const double at : {0.3, 0.5, 0.7}) {
    scene.advanceContent(at);
    PhMesh3dResource *drawn = mesh->drawnMesh();
    ASSERT_TRUE(drawn && drawn->mesh()) << geometry->status().message;
    ASSERT_GT(drawn->mesh()->vertexCount(), 0u) << geometry->status().message;
    EXPECT_NEAR(drawn->mesh()->localBounds().max.y(), 2.0f + float(at), 0.01f);
  }
}

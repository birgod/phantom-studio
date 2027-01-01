#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhMeshModify.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhHeightField.hpp>
#include <render/PhParticleSystem.hpp>
#include <render/PhVolumeSolver.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// The ground read from a picture, and particles and smoke that meet it.
namespace {

using V = Eigen::Vector3f;
using Ground = std::shared_ptr<const PhHeightField>;
using Particle = PhParticleSystem::Particle;
using Collider = PhParticleSystem::Collider;
using Shape = Collider::Shape;

constexpr double kFrame = 1.0 / 60.0;

PhImage picture(int width, int height,
                const std::function<float(int, int)> &bright) {
  PhImage image(width, height, PhImage::Format::RGBA32F);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const float level = bright(x, y);
      image.setPixel(x, y, PhColor(level, level, level, 1.0f));
    }
  return image;
}

// How high it is there, worked out apart from the shader.
float heightAt(const PhHeightField &ground, float x, float z) {
  const auto place = [](float at, float half, uint32_t corners) {
    const float whole = (at / half + 1.0f) * 0.5f * float(corners - 1);
    const float within = std::clamp(whole, 0.0f, float(corners - 1));
    const uint32_t low = std::min(uint32_t(within), corners - 2);
    return std::pair(low, within - float(low));
  };
  const auto [column, right] = place(x, ground.half.x(), ground.columns);
  const auto [row, front] = place(z, ground.half.y(), ground.rows);
  const float *const here =
      &ground.values[size_t{row} * ground.columns + column];
  return std::lerp(
      std::lerp(here[0], here[1], right),
      std::lerp(here[ground.columns], here[ground.columns + 1], right), front);
}

// Hills a good deal wider than a particle, 4 m each way and 0.6 m high.
Ground hills() {
  return PhHeightField::read(picture(64, 48,
                                     [](int x, int y) {
                                       return 0.5f +
                                              0.25f * std::sin(x * 0.4f) +
                                              0.25f * std::cos(y * 0.35f);
                                     }),
                             {2.0f, 2.0f}, 0.6f, 0.5f, 513);
}

Ground level(float half) {
  return PhHeightField::read(picture(16, 16, [](int, int) { return 0.5f; }),
                             {half, half}, 1.0f, 0.5f, 513);
}

V positionOf(const Particle &p) {
  return {p.position[0], p.position[1], p.position[2]};
}

PhMatrix4f
placedAt(const V &position,
         const Eigen::Quaternionf &turn = Eigen::Quaternionf::Identity()) {
  Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
  m.topLeftCorner<3, 3>() = turn.toRotationMatrix();
  m.topRightCorner<3, 1>() = position;
  return PhMatrix4f(m);
}

Collider meeting(const Ground &ground,
                 const PhMatrix4f &matrix = PhMatrix4f::Identity()) {
  Collider collider;
  collider.id = 1;
  collider.shape = Shape::Heights;
  collider.heights = ground;
  collider.matrix = matrix;
  return collider;
}

// So many at once over a square 3 m wide, still, and falling from then on.
PhParticleSettings rain(int count) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = count;
  s.maxParticles = count;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Box;
  s.shapeSize = PhVector3f(3.0f, 0.2f, 3.0f);
  s.speed = PhVector2f(0.0f, 0.0f);
  s.size = PhVector2f(0.04f, 0.04f);
  s.gravity = PhVector3f(0.0f, -10.0f, 0.0f);
  s.collision = PhParticleCollision::Bounce;
  s.collisionSize = 1.0f;
  s.friction = 0.0f;
  s.bounce = 0.0f;
  return s;
}

void runTo(PhParticleSystem &system, double from, double to,
           const PhParticleSystem::Emitter &emitter) {
  for (double at = from + kFrame; at < to + 1e-6; at += kFrame) {
    system.moveTo(at, emitter);
    do
      EXPECT_TRUE(system.prepare());
    while (system.isBehind());
  }
}

std::vector<Particle> play(const PhParticleSettings &settings, double seconds,
                           const PhParticleSystem::Emitter &emitter) {
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
  runTo(system, 0.0, seconds, emitter);
  return system.read();
}

class PhGroundMeetingTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};
bool PhGroundMeetingTest::_engineReady = false;

} // namespace

// The one that is seen is the one that is met.
TEST(PhHeightFieldTest, IsWhereDisplaceHasThePointsOfAPlane) {
  const PhImage image = picture(16, 16, [](int x, int y) {
    return 0.1f + 0.03f * float(x) + 0.02f * float(y * y % 7);
  });
  const float height = 1.5f, middle = 0.25f;
  const auto ground =
      PhHeightField::read(image, {1.0f, 2.0f}, height, middle, 513);
  ASSERT_TRUE(ground);
  // At the corner where x and z are least the picture's last pixel in its first
  // row is seen.
  EXPECT_NEAR(ground->values.front(), (0.55f - middle) * height, 1e-4f);
  EXPECT_EQ(ground->columns, 17u);
  EXPECT_EQ(ground->rows, 17u);
  const auto plane = PhMeshModify::displace(
      PhMeshModify::subdivide(PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 4.0f),
                              4, false),
      [&](const PhMesh3d::Vertex &vertex) {
        return (PhMeshModify::brightness(image, vertex.texCoord) - middle) *
               height;
      });
  ASSERT_GE(plane->vertexCount(), 17u * 17u);
  float highest = 0.0f;
  for (const PhMesh3d::Vertex &vertex : plane->vertices()) {
    const PhVector3f &at = vertex.position;
    EXPECT_NEAR(heightAt(*ground, at.x(), at.z()), at.y(), 1e-4f)
        << at.x() << " " << at.z();
    highest = std::max(highest, std::abs(at.y()));
  }
  EXPECT_GT(highest, 0.3f);
  EXPECT_NEAR(ground->reach().y(), highest, 1e-4f);
}

TEST(PhHeightFieldTest, HasNoMoreCornersThanItMay) {
  const auto ground = PhHeightField::read(
      picture(300, 2, [](int x, int) { return x / 300.0f; }), {1.0f, 1.0f},
      1.0f, 0.0f, 65);
  ASSERT_TRUE(ground);
  EXPECT_EQ(ground->columns, 65u);
  EXPECT_EQ(ground->rows, 3u);
  // White is where x is below 0, as on a plane.
  EXPECT_GT(ground->values.front(), 0.9f);
  EXPECT_LT(ground->values[64], 0.1f);
  EXPECT_FALSE(PhHeightField::read(PhImage(), {1.0f, 1.0f}, 1.0f, 0.0f, 65));
}

TEST_F(PhGroundMeetingTest, NoneIsEverInTheGround) {
  const Ground ground = hills();
  const PhMatrix4f matrix =
      placedAt({0.3f, -0.2f, 0.1f},
               Eigen::Quaternionf(
                   Eigen::AngleAxisf(0.5f, V(0.1f, 1.0f, 0.2f).normalized())));
  const Eigen::Matrix4f back = matrix.toEigen().inverse();
  for (const float bounce : {0.0f, 0.6f}) {
    SCOPED_TRACE(bounce);
    PhParticleSettings s = rain(3000);
    s.bounce = bounce;
    s.friction = 0.3f;
    PhParticleSystem system;
    system.setSettings(std::make_shared<const PhParticleSettings>(s));
    PhParticleSystem::Emitter emitter;
    emitter.matrix = placedAt({0.0f, 1.5f, 0.0f});
    emitter.colliders = {meeting(ground, matrix)};
    size_t onIt = 0;
    double from = 0.0;
    for (const double to : {0.4, 0.6, 0.8, 1.5}) {
      runTo(system, from, to, emitter);
      from = to;
      onIt = 0;
      const auto alive = system.read();
      ASSERT_EQ(alive.size(), 3000u);
      for (const Particle &p : alive) {
        const V at = (back * positionOf(p).homogeneous()).head<3>();
        if (std::abs(at.x()) > 1.99f || std::abs(at.z()) > 1.99f)
          continue;
        const float over = at.y() - heightAt(*ground, at.x(), at.z());
        // It is as large as that, and on a slope further above than away.
        ASSERT_GT(over, 0.02f - 2e-3f) << at.transpose();
        onIt += over < 0.05f;
      }
    }
    if (bounce == 0.0f)
      EXPECT_GT(onIt, 2000u) << "they lie there";
  }
}

// Down a slope without friction, as fast as down a plane that leans as much.
TEST_F(PhGroundMeetingTest, ASlopeIsAsAPlaneThatLeans) {
  constexpr int kPixels = 64;
  const auto slope = PhHeightField::read(
      picture(kPixels, 8, [](int x, int) { return (x + 0.5f) / kPixels; }),
      {4.0f, 4.0f}, 4.0f, 0.5f, 513);
  // 4 m down over 8 m, along +x.
  Collider plane;
  plane.id = 1;
  plane.shape = Shape::Plane;
  plane.matrix = placedAt(V::Zero(), Eigen::Quaternionf::FromTwoVectors(
                                         V::UnitY(), V(0.5f, 1.0f, 0.0f)));
  PhParticleSettings s = rain(500);
  s.shapeSize = PhVector3f(1.0f, 0.2f, 1.0f);
  PhParticleSystem::Emitter emitter;
  emitter.matrix = placedAt({-2.0f, 1.5f, 0.0f});
  emitter.colliders = {plane};
  const auto expected = play(s, 1.0, emitter);
  emitter.colliders = {meeting(slope)};
  const auto slid = play(s, 1.0, emitter);
  ASSERT_EQ(slid.size(), 500u);
  for (size_t i = 0; i < slid.size(); ++i)
    EXPECT_LT((positionOf(slid[i]) - positionOf(expected[i])).norm(), 0.01f)
        << i;
  EXPECT_GT(positionOf(slid[0]).x(), -1.0f) << "it went";
}

// Beside it there is nothing, and its sides are walls.
TEST_F(PhGroundMeetingTest, ItEndsAtItsSides) {
  const Ground ground = level(1.0f);
  PhParticleSettings s = rain(1);
  s.shape = PhParticleShape::Point;
  PhParticleSystem::Emitter emitter;
  emitter.colliders = {meeting(ground)};
  emitter.matrix = placedAt({0.9f, 0.5f, 0.0f});
  EXPECT_NEAR(positionOf(play(s, 1.0, emitter).at(0)).y(), 0.02f, 1e-3f);
  emitter.matrix = placedAt({1.1f, 0.5f, 0.0f});
  EXPECT_LT(positionOf(play(s, 1.0, emitter).at(0)).y(), -4.0f);
  // From outside, below the top.
  s.gravity = PhVector3f(0.0f, 0.0f, 0.0f);
  s.wind = PhVector3f(0.0f, 0.0f, 0.0f);
  s.spread = 0.0f;
  s.speed = PhVector2f(1.0f, 1.0f);
  const Eigen::Quaternionf towards =
      Eigen::Quaternionf::FromTwoVectors(V::UnitY(), -V::UnitX());
  emitter.matrix = placedAt({1.5f, -0.5f, 0.0f}, towards);
  const V stopped = positionOf(play(s, 1.0, emitter).at(0));
  EXPECT_NEAR(stopped.x(), 1.02f, 1e-3f);
  EXPECT_NEAR(stopped.y(), -0.5f, 1e-3f);
}

// A level one is a floor: to a liquid, and to smoke.
TEST_F(PhGroundMeetingTest, ALevelOneIsAFloor) {
  Collider floor;
  floor.id = 1;
  floor.shape = Shape::Plane;
  PhParticleSettings s = rain(800);
  s.shapeSize = PhVector3f(0.5f, 0.5f, 0.5f);
  s.matter = PhParticleMatter::Liquid;
  s.liquidSpacing = 0.05f;
  s.size = PhVector2f(0.05f, 0.05f);
  PhParticleSystem::Emitter emitter;
  emitter.matrix = placedAt({0.0f, 0.4f, 0.0f});
  std::vector<float> highest, lowest, widest;
  for (const Collider &collider : {floor, meeting(level(4.0f))}) {
    emitter.colliders = {collider};
    const auto alive = play(s, 0.8, emitter);
    ASSERT_EQ(alive.size(), 800u);
    float high = -1.0f, low = 1.0f, wide = 0.0f;
    for (const Particle &p : alive) {
      const V at = positionOf(p);
      high = std::max(high, at.y());
      low = std::min(low, at.y());
      wide += std::hypot(at.x(), at.z()) / 800.0f;
    }
    highest.push_back(high);
    lowest.push_back(low);
    widest.push_back(wide);
  }
  EXPECT_NEAR(lowest[1], lowest[0], 5e-3f);
  EXPECT_NEAR(highest[1], highest[0], 0.05f);
  EXPECT_NEAR(widest[1], widest[0], 0.05f * widest[0]);

  PhVolumeSolver::Source source;
  source.halfSize = {0.25f, 0.25f, 0.25f};
  source.velocity = {0.0f, -1.0f, 0.0f};
  source.grip = 5.0f;
  floor.matrix = placedAt({0.0f, -0.25f, 0.0f});
  std::vector<std::vector<PhVolumeSolver::Cell>> flows;
  for (const Collider &collider : {floor, meeting(level(4.0f), floor.matrix)}) {
    PhVolumeSolver solver;
    PhVolumeSolver::Settings settings;
    settings.cellSize = 1.0f / 16.0f;
    solver.setSettings(settings);
    solver.setColliders({collider});
    solver.moveTo(0.5);
    while (solver.behind() > 0)
      if (!solver.prepare({{source}}, 16))
        GTEST_SKIP() << "no GPU that writes such 3D textures";
    flows.push_back(solver.readFlow());
  }
  ASSERT_EQ(flows[0].size(), flows[1].size());
  float fastest = 0.0f, apart = 0.0f;
  for (size_t i = 0; i < flows[0].size(); ++i)
    for (size_t k = 0; k < 3; ++k) {
      fastest = std::max(fastest, std::abs(flows[0][i][k]));
      apart = std::max(apart, std::abs(flows[0][i][k] - flows[1][i][k]));
    }
  EXPECT_GT(fastest, 0.1f);
  EXPECT_LT(apart, 0.01f * fastest);
}

// The shape of a collider in a scene, and another picture or height is another
// ground.
TEST_F(PhGroundMeetingTest, ThePictureOfASceneIsTheGround) {
  PhScene3d scene;
  const auto add = [&](const char *name, const V &position) {
    auto *made = scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
    made->transform().setPosition(PhVector3f(position));
    return made;
  };
  PhParticleSettings s = rain(1);
  s.shape = PhParticleShape::Point;
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(s);
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(asset));
  add("Emitter", {0.0f, 2.0f, 0.0f})->addComponent(emitter);
  scene.load();
  const auto after = [&](double seconds) {
    emitter->stop();
    scene.updateContent();
    emitter->seek(seconds);
    scene.updateContent();
    const auto alive = emitter->system().read();
    return alive.size() == 1 ? positionOf(alive[0]).y() : -100.0f;
  };

  const auto showing = [](float bright) {
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(std::make_shared<PhImage>(
        picture(8, 8, [bright](int, int) { return bright; })));
    return PhRef<PhTextureResource>(texture);
  };
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::HeightField);
  shape->setHalfExtents({3.0f, 0.0f, 3.0f});
  shape->setHeight(2.0f);
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(PhRef<PhCollisionShapeResource>(shape));
  add("Ground", {0.0f, 0.5f, 0.0f})->addComponent(collider);
  EXPECT_LT(after(1.5), -5.0f) << "no picture is no ground";

  shape->setHeightMap(showing(0.75f));
  ASSERT_TRUE(shape->heightField());
  EXPECT_EQ(shape->heightField(), shape->heightField()) << "read once";
  EXPECT_NEAR(after(1.5), 0.5f + 0.5f + 0.02f, 2e-3f);
  shape->setHeight(1.0f);
  EXPECT_NEAR(after(1.5), 0.5f + 0.25f + 0.02f, 2e-3f);
  shape->setMiddle(0.0f);
  EXPECT_NEAR(after(1.5), 0.5f + 0.75f + 0.02f, 2e-3f);
  shape->setHeightMap(showing(0.25f));
  EXPECT_NEAR(after(1.5), 0.5f + 0.25f + 0.02f, 2e-3f);
  shape->setShapeType(PhCollisionShapeType::Box);
  EXPECT_FALSE(shape->heightField());
}

#include <PhEngine.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhShowClock.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhAirGrid.hpp>
#include <render/PhDistanceField.hpp>
#include <render/PhForceSampler.hpp>
#include <render/PhParticleSystem.hpp>
#include <render/PhVolumeSolver.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhFieldEmitterComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhParticleForceComponent3d.hpp>
#include <scene/3d/components/PhVolumeFieldComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Particles that go along with the air of a volume, read back from the GPU.
namespace {

using V = Eigen::Vector3f;
using Particle = PhParticleSystem::Particle;
using Force = PhParticleSystem::Force;
using Cell = PhVolumeSolver::Cell;

constexpr double kFrame = 1.0 / 60.0;

V positionOf(const Particle &p) {
  return {p.position[0], p.position[1], p.position[2]};
}
V velocityOf(const Particle &p) {
  return {p.velocity[0], p.velocity[1], p.velocity[2]};
}

PhMatrix4f
placedAt(const V &position,
         const Eigen::Quaternionf &turn = Eigen::Quaternionf::Identity(),
         float scale = 1.0f) {
  Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
  m.topLeftCorner<3, 3>() = turn.toRotationMatrix() * scale;
  m.topRightCorner<3, 1>() = position;
  return PhMatrix4f(m);
}

class PhParticleAirTest : public ::testing::Test {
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
    auto *device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
    if (!device || !PhVolumeSolver::isSupported(*device))
      GTEST_SKIP() << "no GPU that writes such 3D textures";
  }

  // Air that is blown up through the middle of a box of 2 by 3 by 1.5 metres,
  // and comes down at its sides.
  static void stir(PhVolumeSolver &solver) {
    PhVolumeSolver::Settings settings;
    settings.size = {2.0f, 3.0f, 1.5f};
    settings.closed = true;
    solver.setSettings(settings);
    PhVolumeSolver::Source source;
    source.halfSize = {0.3f, 0.3f, 0.3f};
    source.velocity = {0.5f, 2.0f, 0.0f};
    source.grip = 20.0f;
    solver.moveTo(1.0);
    while (solver.behind() > 0)
      ASSERT_TRUE(solver.prepare({{source}}, 16));
  }

  static Force with(const PhVolumeSolver &solver) {
    Force force;
    force.id = 1;
    force.force.kind = PhParticleForceKind::Field;
    // At once as fast as the air.
    force.force.grip = 1e5f;
    force.force.falloff = 0.0f;
    force.halfSize = PhVector3f(solver.settings().size * 0.5f);
    force.flow = {solver.flow(), solver.grid().flow, solver.grid().flowCell};
    return force;
  }

  static void waitForGpu() {
    PhEngine::instance()
        .getSubsystem<PhGpuServer>()
        .device()
        ->acquireCommandBuffer()
        ->submit(true);
  }

  // The same between the middles of the cells, in the box's frame.
  static V airAt(const std::vector<Cell> &flow, const PhVolumeSolver &solver,
                 const V &p) {
    const auto &n = solver.grid().flow;
    const auto side = [&](std::array<uint32_t, 3> at, int axis) {
      return flow[at[0] + (n[0] + 1) * (at[1] + size_t{n[1] + 1} * at[2])]
                 [size_t(axis)];
    };
    std::array<uint32_t, 3> low;
    V t;
    for (int i = 0; i < 3; ++i) {
      const auto cells = float(n[size_t(i)]);
      const float place =
          std::clamp(p[i] / solver.grid().flowCell + 0.5f * cells - 0.5f, 0.0f,
                     cells - 1.0f);
      low[size_t(i)] = std::min(uint32_t(place), n[size_t(i)] - 2);
      t[i] = place - float(low[size_t(i)]);
    }
    V sum = V::Zero();
    for (int corner = 0; corner < 8; ++corner) {
      std::array<uint32_t, 3> at = low;
      float share = 1.0f;
      for (int i = 0; i < 3; ++i) {
        const int far = corner >> i & 1;
        at[size_t(i)] += uint32_t(far);
        share *= far ? t[i] : 1.0f - t[i];
      }
      for (int axis = 0; axis < 3; ++axis) {
        auto next = at;
        ++next[size_t(axis)];
        sum[axis] += share * 0.5f * (side(at, axis) + side(next, axis));
      }
    }
    return sum;
  }

  // A crowd at rest all over a ball round `middle`, a step later.
  static std::vector<Particle> after(const std::vector<Force> &forces,
                                     const V &middle = V::Zero(),
                                     float radius = 0.7f) {
    PhParticleSettings s;
    s.rate = 0.0f;
    s.burst = s.maxParticles = 2000;
    s.lifetime = PhVector2f(100.0f, 100.0f);
    s.shape = PhParticleShape::Sphere;
    s.shapeSize = PhVector3f(radius, 0.0f, 0.0f);
    s.speed = PhVector2f(0.0f, 0.0f);
    PhParticleSystem system;
    system.setSettings(std::make_shared<const PhParticleSettings>(s));
    PhParticleSystem::Emitter emitter;
    emitter.matrix = placedAt(middle);
    emitter.forces = forces;
    system.moveTo(kFrame, emitter);
    EXPECT_TRUE(system.prepare());
    auto alive = system.read();
    EXPECT_EQ(alive.size(), 2000u);
    return alive;
  }
};
bool PhParticleAirTest::_engineReady = false;

} // namespace

TEST_F(PhParticleAirTest, TheyGoAsFastAsTheAirWhereTheyAre) {
  PhVolumeSolver solver;
  stir(solver);
  const auto flow = solver.readFlow();
  Force force = with(solver);
  float fastest = 0.0f;
  for (const Particle &p : after({force})) {
    const V from = positionOf(p) - velocityOf(p) * float(kFrame);
    ASSERT_LT((velocityOf(p) - airAt(flow, solver, from)).norm(), 5e-3f)
        << from.transpose();
    fastest = std::max(fastest, velocityOf(p).norm());
  }
  EXPECT_GT(fastest, 0.7f);

  // The box turned, twice as large and elsewhere; and twice as fast.
  const V middle(3.0f, -1.0f, 2.0f);
  const Eigen::Quaternionf turn(
      Eigen::AngleAxisf(0.8f, V(1.0f, 2.0f, -1.0f).normalized()));
  force.matrix = placedAt(middle, turn, 2.0f);
  force.force.follow = 2.0f;
  for (const Particle &p : after({force}, middle, 1.4f)) {
    const V from = positionOf(p) - velocityOf(p) * float(kFrame);
    const V within = turn.inverse() * (from - middle) / 2.0f;
    const V air = turn * airAt(flow, solver, within) * 2.0f;
    ASSERT_LT((velocityOf(p) - 2.0f * air).norm(), 2e-2f) << from.transpose();
  }
}

TEST_F(PhParticleAirTest, OnlyInTheBoxAndNotWithoutItsAir) {
  PhVolumeSolver solver;
  stir(solver);
  Force force = with(solver);
  int inside = 0, outside = 0;
  for (const Particle &p : after({force}, V::Zero(), 3.0f)) {
    const V at = positionOf(p) - velocityOf(p) * float(kFrame);
    const V over = at.cwiseAbs() - force.halfSize.toEigen();
    if (over.maxCoeff() > 1e-3f) {
      ++outside;
      ASSERT_EQ(velocityOf(p).norm(), 0.0f) << at.transpose();
    } else {
      inside += velocityOf(p).norm() > 1e-3f ? 1 : 0;
    }
  }
  EXPECT_GT(inside, 50);
  EXPECT_GT(outside, 1000);
  force.flow = {};
  for (const Particle &p : after({force}))
    ASSERT_EQ(velocityOf(p).norm(), 0.0f);
}

// What a body feels of it is what a particle there does.
TEST_F(PhParticleAirTest, TheCpuHasTheSameAir) {
  PhVolumeSolver solver;
  stir(solver);
  const auto flow = solver.readFlow();
  Force force = with(solver);
  PhAirReader reader;
  EXPECT_FALSE(reader.grid());
  reader.read({solver.flow(), solver.grid().flow, solver.grid().flowCell},
              true);
  ASSERT_TRUE(reader.grid());
  force.air = reader.grid();
  force.force.grip = 3.0f;
  const V middle(3.0f, -1.0f, 2.0f);
  const Eigen::Quaternionf turn(
      Eigen::AngleAxisf(0.8f, V(1.0f, 2.0f, -1.0f).normalized()));
  force.matrix = placedAt(middle, turn, 2.0f);
  const PhForceSampler sampler({force}, 0.0);
  float fastest = 0.0f;
  int outside = 0;
  for (float x = -1.2f; x < 1.21f; x += 0.17f)
    for (float y = -1.7f; y < 1.71f; y += 0.19f)
      for (float z = -0.9f; z < 0.91f; z += 0.13f) {
        const V within(x, y, z);
        const auto pull =
            sampler.at(PhVector3f(V(middle + turn * within * 2.0f)));
        if ((within.cwiseAbs() - force.halfSize.toEigen()).maxCoeff() > 0.0f) {
          ++outside;
          ASSERT_EQ(pull.grip, 0.0f);
          continue;
        }
        const V air = turn * airAt(flow, solver, within) * 2.0f;
        ASSERT_FLOAT_EQ(pull.grip, 3.0f);
        ASSERT_LT((pull.blow.toEigen() / 3.0f - air).norm(), 5e-3f)
            << within.transpose();
        fastest = std::max(fastest, air.norm());
      }
  EXPECT_GT(fastest, 1.4f);
  EXPECT_GT(outside, 100);
  // Without waiting it is there some pictures later.
  PhAirReader live;
  for (int i = 0; i < 20 && !live.grid(); ++i) {
    live.read({solver.flow(), solver.grid().flow, solver.grid().flowCell},
              false);
    waitForGpu();
  }
  ASSERT_TRUE(live.grid());
  EXPECT_EQ(live.grid()->sides, reader.grid()->sides);
  live.read({}, false);
  EXPECT_FALSE(live.grid());
  // Nor is there any force without it.
  force.air = nullptr;
  EXPECT_EQ(PhForceSampler({force}, 0.0).at(PhVector3f(middle)).grip, 0.0f);
}

TEST_F(PhParticleAirTest, InASceneABodyIsBlownByItsVolumeField) {
  PhScene3d scene;
  scene.createNode("World")->addComponent(
      std::make_shared<PhPhysicsWorldComponent3d>());
  auto *box = scene.createNode("Field");
  auto field = std::make_shared<PhVolumeFieldComponent3d>();
  field->change(&PhVolumeSolver::Settings::turbulence, 0.0f, "test");
  field->setForceMask(0u);
  box->addComponent(field);
  auto blower = std::make_shared<PhFieldEmitterComponent3d>();
  blower->setShape(PhFieldEmitterShape::Box);
  blower->setBoxSize({1.0f, 1.0f, 1.0f});
  blower->setVelocity({0.0f, 1.0f, 0.0f});
  blower->setGrip(20.0f);
  scene.createNode("Blower")->addComponent(blower);
  auto ride = std::make_shared<PhParticleForceComponent3d>();
  ride->change(&PhParticleForce::kind, PhParticleForceKind::Field, "kind");
  ride->change(&PhParticleForce::grip, 2.0f, "grip");
  ride->setTarget(PhRef<PhNode3d>(box));
  scene.createNode("Ride")->addComponent(ride);
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  body->setForceMask(1);
  auto *node = scene.createNode("Body");
  node->addComponent(body);
  scene.load();
  field->play();
  double now = 0.0;
  const auto pull = [&](double seconds) {
    for (const double end = now + seconds; now < end - 1e-6;) {
      scene.advanceContent(now += kFrame);
      scene.buildPhysicsSnapshot();
      waitForGpu();
    }
    const auto told = scene.buildPhysicsSnapshot();
    return told.bodies.empty() ? PhPhysicsPull{} : told.bodies[0].pull;
  };
  const PhPhysicsPull risen = pull(0.8);
  EXPECT_FLOAT_EQ(risen.grip, 2.0f);
  EXPECT_GT(risen.blow.y(), 2.0f * 0.4f);
  EXPECT_LT(risen.blow.y(), 2.0f * 1.2f);
  EXPECT_NEAR(risen.blow.x(), 0.0f, 0.05f);
  node->transform().setPosition({50.0f, 0.0f, 0.0f});
  EXPECT_FALSE(pull(kFrame).isAny());
  node->transform().setPosition({0.0f, 0.0f, 0.0f});
  EXPECT_TRUE(pull(kFrame).isAny());
  field->setEnabled(false);
  EXPECT_FALSE(pull(2.0 * kFrame).isAny());
}

// Of several, and with a mesh's distances in the same buffer, each finds its
// own.
TEST_F(PhParticleAirTest, EachFindsItsOwn) {
  PhVolumeSolver first, second;
  stir(first);
  PhVolumeSolver::Settings settings;
  settings.cellSize = 1.0f / 20.0f;
  second.setSettings(settings);
  Force wind;
  wind.force.kind = PhParticleForceKind::Wind;
  wind.force.area = PhFalloffArea::Everywhere;
  wind.force.strength = 1.5f;
  wind.force.grip = 1000.0f;
  second.setForces({wind});
  second.moveTo(0.5);
  while (second.behind() > 0)
    ASSERT_TRUE(second.prepare({}, 16));

  Force one = with(first), other = with(second), surface;
  other.id = 2;
  other.matrix = placedAt({10.0f, 0.0f, 0.0f});
  surface.id = 3;
  surface.force.kind = PhParticleForceKind::Surface;
  surface.force.strength = 6.0f;
  surface.force.grip = 0.0f;
  surface.force.reach = 2.0f;
  surface.force.falloff = 0.0f;
  surface.field =
      PhDistanceField::bake(*PhPrimitiveMesh3d::makeSphereGeometry(0.5f));
  surface.matrix = placedAt({-10.0f, 0.0f, 0.0f});
  const std::vector<Force> all = {one, surface, other};
  const auto flow = first.readFlow();
  for (const Particle &p : after(all)) {
    const V from = positionOf(p) - velocityOf(p) * float(kFrame);
    ASSERT_LT((velocityOf(p) - airAt(flow, first, from)).norm(), 5e-3f);
  }
  for (const Particle &p : after(all, {10.0f, 0.0f, 0.0f}, 0.4f))
    ASSERT_LT((velocityOf(p) - V(0.0f, 1.5f, 0.0f)).norm(), 0.05f)
        << velocityOf(p).transpose();
  // Towards the ball from all round it.
  for (const Particle &p : after(all, {-8.5f, 0.0f, 0.0f}, 0.3f))
    ASSERT_LT(velocityOf(p).x(), -0.05f);
}

TEST_F(PhParticleAirTest, AMovingBoxTakesThemWithItsAir) {
  PhVolumeSolver solver; // still
  solver.moveTo(kFrame);
  ASSERT_TRUE(solver.prepare({}));
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = s.maxParticles = 200;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Sphere;
  s.shapeSize = PhVector3f(0.3f, 0.0f, 0.0f);
  s.speed = PhVector2f(0.0f, 0.0f);
  for (const double frame : {1.0 / 144.0, 1.0 / 60.0, 1.0 / 20.0}) {
    PhParticleSystem system;
    system.setSettings(std::make_shared<const PhParticleSettings>(s));
    PhParticleSystem::Emitter emitter;
    emitter.forces = {with(solver)};
    for (int i = 0; i * frame < 1.0 + 1e-6; ++i) {
      emitter.forces[0].matrix =
          placedAt({float(i * frame) * 1.5f, 0.0f, 0.0f});
      system.moveTo(i * frame, emitter);
      do
        ASSERT_TRUE(system.prepare());
      while (system.isBehind());
    }
    for (const Particle &p : system.read()) {
      ASSERT_NEAR(p.velocity[0], 1.5f, 0.02f) << frame;
      ASSERT_NEAR(p.velocity[1], 0.0f, 1e-3f) << frame;
    }
  }
}

TEST_F(PhParticleAirTest, InASceneTheyRideItsVolumeField) {
  PhScene3d scene;
  const auto add = [&](const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  };
  auto *box = add("Field");
  auto field = std::make_shared<PhVolumeFieldComponent3d>();
  field->change(&PhVolumeSolver::Settings::turbulence, 0.0f, "test");
  field->change(&PhVolumeSolver::Settings::size, PhVector3f(2.0f, 4.0f, 2.0f),
                "test");
  field->setForceMask(0xffffffffu);
  box->addComponent(field);
  auto blower = std::make_shared<PhFieldEmitterComponent3d>();
  blower->setShape(PhFieldEmitterShape::Box);
  blower->setBoxSize({1.0f, 1.0f, 1.0f});
  blower->setVelocity({0.0f, 1.0f, 0.0f});
  blower->setGrip(20.0f);
  add("Blower")->addComponent(blower);

  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = s.maxParticles = 1;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Point;
  s.speed = PhVector2f(0.0f, 0.0f);
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(s);
  auto dots = std::make_shared<PhParticleComponent3d>();
  dots->setParticles(PhRef<PhParticleResource>(asset));
  auto *from = add("Dots");
  from->addComponent(dots);
  auto ride = std::make_shared<PhParticleForceComponent3d>();
  ride->change(&PhParticleForce::kind, PhParticleForceKind::Field, "kind");
  ride->change(&PhParticleForce::grip, 20.0f, "grip");
  auto *holder = add("Ride");
  holder->addComponent(ride);
  scene.load();
  double now = 0.0;
  scene.advanceContent(now);
  const auto risen = [&](double seconds) {
    dots->stop();
    field->stop();
    scene.advanceContent(now += kFrame);
    dots->play();
    field->play();
    for (const double end = now + seconds; now < end - 1e-6;)
      scene.advanceContent(now += kFrame);
    const auto alive = dots->system().read();
    EXPECT_EQ(alive.size(), 1u);
    if (alive.empty())
      return V(V::Zero());
    const V at = positionOf(alive[0]);
    return dots->space() == PhParticleSpace::World
               ? at
               : V((from->worldMatrix().toEigen() * at.homogeneous())
                       .head<3>());
  };
  // Nothing of its own to go along with.
  EXPECT_LT(risen(0.5).norm(), 1e-4f);
  ride->setTarget(PhRef<PhNode3d>(box));
  const V up = risen(0.8);
  EXPECT_GT(up.y(), 0.4f);
  EXPECT_LT(up.y(), 0.8f);
  EXPECT_NEAR(up.x(), 0.0f, 0.02f);

  // The same in a space of their own, whatever its size.
  from->transform().setScale(PhVector3f(2.0f, 2.0f, 2.0f));
  dots->setSpace(PhParticleSpace::Local);
  EXPECT_LT((risen(0.8) - up).norm(), 5e-3f);
  dots->setSpace(PhParticleSpace::World);
  ride->setFollow(0.5f);
  EXPECT_LT(risen(0.8).y(), 0.6f * up.y());
  ride->setFollow(1.0f);
  field->setEnabled(false);
  EXPECT_LT(risen(0.3).norm(), 1e-4f);
}

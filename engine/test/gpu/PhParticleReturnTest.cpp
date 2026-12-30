#include <PhEngine.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhMeshSurfaceTable.hpp>
#include <render/PhParticleSystem.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Particles that are drawn back to where they were born, read back from the
// GPU that works it out.
namespace {

using Particle = PhParticleSystem::Particle;
using Emitter = PhParticleSystem::Emitter;

constexpr double kFrame = 1.0 / 60.0;

class PhParticleReturn : public ::testing::Test {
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

bool PhParticleReturn::_engineReady = false;

Eigen::Vector3f positionOf(const Particle &p) {
  return Eigen::Vector3f(p.position);
}
Eigen::Vector3f velocityOf(const Particle &p) {
  return Eigen::Vector3f(p.velocity);
}

// Many at once that live on, all over a box, each setting off its own way.
PhParticleSettings scattered(int count, float strength) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = s.maxParticles = count;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Box;
  s.shapeSize = PhVector3f(2.0f, 2.0f, 2.0f);
  s.spread = 180.0f;
  s.speed = PhVector2f(1.0f, 3.0f);
  s.returnStrength = strength;
  return s;
}

void use(PhParticleSystem &system, const PhParticleSettings &settings) {
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
}

void runTo(PhParticleSystem &system, double seconds, const Emitter &emitter) {
  system.moveTo(seconds, emitter);
  do
    ASSERT_TRUE(system.prepare());
  while (system.isBehind());
}

std::vector<Particle> after(double seconds, const PhParticleSettings &settings,
                            const Emitter &emitter = {}) {
  PhParticleSystem system;
  use(system, settings);
  runTo(system, seconds, emitter);
  return system.read();
}

// Where they are born: the same ones, that never set off.
std::vector<Particle> homes(PhParticleSettings settings) {
  settings.speed = PhVector2f(0.0f, 0.0f);
  settings.returnStrength = 0.0f;
  return after(kFrame, settings);
}

float farthest(const std::vector<Particle> &a, const std::vector<Particle> &b) {
  EXPECT_EQ(a.size(), b.size());
  EXPECT_FALSE(a.empty());
  float most = 0.0f;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
    most = std::max(most, (positionOf(a[i]) - positionOf(b[i])).norm());
  return most;
}

} // namespace

TEST_F(PhParticleReturn, EachComesBackToWhereItWasBorn) {
  for (const auto shape : {PhParticleShape::Point, PhParticleShape::Sphere,
                           PhParticleShape::Box, PhParticleShape::Cone,
                           PhParticleShape::Circle, PhParticleShape::Line}) {
    PhParticleSettings s = scattered(500, 40.0f);
    s.shape = shape;
    const auto born = homes(s);
    EXPECT_GT(farthest(after(0.15, s), born), 0.1f) << int(shape);
    const auto back = after(4.0, s);
    EXPECT_LT(farthest(back, born), 1e-3f) << int(shape);
    for (const Particle &p : back)
      ASSERT_LT(velocityOf(p).norm(), 1e-2f) << int(shape);
    s.returnStrength = 0.0f;
    EXPECT_GT(farthest(after(4.0, s), born), 3.0f) << int(shape);
  }
}

// A spring, as the settings say it swings.
TEST_F(PhParticleReturn, SwingsAsASpringDoes) {
  for (const float damping : {0.0f, 0.2f, 1.0f}) {
    PhParticleSettings s = scattered(1, 25.0f);
    s.shape = PhParticleShape::Point;
    s.spread = 0.0f;
    s.speed = PhVector2f(2.0f, 2.0f);
    s.returnDamping = damping;
    for (const double t : {0.1, 0.3, 0.6, 1.0, 2.0}) {
      const auto one = after(t, s);
      ASSERT_EQ(one.size(), 1u);
      const double fast = 5.0, slows = fast * damping;
      const double turns = std::sqrt(fast * fast - slows * slows);
      const double height =
          damping < 1.0f
              ? 2.0 / turns * std::exp(-slows * t) * std::sin(turns * t)
              : 2.0 * t * std::exp(-fast * t);
      // 0.4 metres at most, in steps of a sixtieth of a second.
      EXPECT_NEAR(one[0].position[1], height, 0.03) << damping << " " << t;
    }
  }
}

// However strong, and however the speed over life stretches what a step does.
TEST_F(PhParticleReturn, IsNeverTooStrongForItsSteps) {
  for (const float strength : {1e4f, 1e12f})
    for (const float faster : {1.0f, 6.0f}) {
      PhParticleSettings s = scattered(200, strength);
      s.speedOverLife.insertKey({0.0, faster});
      EXPECT_LT(farthest(after(2.0, s), homes(s)), 0.01f)
          << strength << " " << faster;
    }
}

TEST_F(PhParticleReturn, AMomentSoughtIsTheMomentPlayedTo) {
  const PhParticleSettings s = [] {
    PhParticleSettings made = scattered(300, 20.0f);
    made.turbulence = 5.0f;
    made.rate = 100.0f;
    made.lifetime = PhVector2f(1.0f, 2.0f);
    return made;
  }();
  const auto sought = after(2.0, s);
  PhParticleSystem played;
  use(played, s);
  for (int i = 1; i <= 40; ++i)
    runTo(played, i * 0.05, {});
  const auto alive = played.read();
  ASSERT_EQ(alive.size(), sought.size());
  EXPECT_EQ(
      std::memcmp(alive.data(), sought.data(), alive.size() * sizeof(Particle)),
      0);
}

// Its home goes with the emitter, and they go along with it: neither left
// behind nor ahead.
TEST_F(PhParticleReturn, GoesAlongWithAnEmitterThatMoves) {
  const PhParticleSettings s = scattered(300, 60.0f);
  const auto born = homes(s);
  PhParticleSystem system;
  use(system, s);
  Emitter emitter;
  const auto place = [&](double t) {
    emitter.matrix = PhMatrix4f(Eigen::Matrix4f(
        Eigen::Affine3f(Eigen::Translation3f(1.5f * float(t), 0.0f, 0.0f))
            .matrix()));
  };
  double t = 0.0;
  for (int i = 1; i <= 180; ++i) {
    t = i * kFrame;
    place(t);
    runTo(system, t, emitter);
  }
  const auto alive = system.read();
  ASSERT_EQ(alive.size(), born.size());
  for (size_t i = 0; i < alive.size(); ++i) {
    const Eigen::Vector3f home =
        positionOf(born[i]) + Eigen::Vector3f(1.5f * float(t), 0.0f, 0.0f);
    ASSERT_LT((positionOf(alive[i]) - home).norm(), 0.005f) << i;
    ASSERT_NEAR(alive[i].velocity[0], 1.5f, 0.02f) << i;
  }
}

// On a mesh they come to be all over it, wherever it is; and given another one
// they become that.
TEST_F(PhParticleReturn, TakesTheShapeOfItsSource) {
  PhScene3d scene;
  const auto add = [&](const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  };
  const auto show = [&](std::shared_ptr<PhMesh3d> mesh, const PhVector3f &at) {
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(
        std::make_shared<PhMesh3dResource>(std::move(mesh))));
    PhNode3d *node = add("Mesh");
    node->addComponent(shape);
    node->transform().setPosition(at);
    return node;
  };
  PhNode3d *const ball = show(
      PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 48, 32), {2.0f, 0.0f, 0.0f});
  PhNode3d *const box =
      show(PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f),
           {-1.0f, 1.0f, 0.0f});
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(scattered(2000, 60.0f));
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(asset));
  emitter->setSource(PhRef<PhNode3d>(ball));
  add("Emitter")->addComponent(emitter);
  scene.load();
  double now = 0.0;
  scene.advanceContent(now);
  const auto run = [&](double seconds) {
    for (const double end = now + seconds; now < end - 1e-6;)
      scene.advanceContent(now += kFrame);
  };
  // How far the one farthest off is from the surface.
  const auto off = [&](auto &&distance) {
    const auto alive = emitter->system().read();
    EXPECT_EQ(alive.size(), 2000u);
    float most = 0.0f;
    for (const Particle &p : alive)
      most = std::max(most, std::abs(distance(positionOf(p))));
    return most;
  };
  const auto fromBall = [](const Eigen::Vector3f &at) {
    return [at](const Eigen::Vector3f &p) { return (p - at).norm() - 0.5f; };
  };
  emitter->play();
  run(0.2);
  EXPECT_GT(off(fromBall({2.0f, 0.0f, 0.0f})), 0.1f);
  run(3.0);
  // The mesh is within a few thousandths of a ball.
  EXPECT_LT(off(fromBall({2.0f, 0.0f, 0.0f})), 0.006f);
  ball->transform().setPosition({2.0f, 1.0f, 0.0f});
  run(3.0);
  EXPECT_LT(off(fromBall({2.0f, 1.0f, 0.0f})), 0.006f);

  emitter->setSource(PhRef<PhNode3d>(box));
  run(3.0);
  EXPECT_LT(
      off([](const Eigen::Vector3f &p) {
        return (p - Eigen::Vector3f(-1.0f, 1.0f, 0.0f)).cwiseAbs().maxCoeff() -
               0.5f;
      }),
      0.002f);

  // Moved with its node, from where that is.
  emitter->setSpace(PhParticleSpace::Local);
  emitter->node()->transform().setPosition({0.0f, 5.0f, 0.0f});
  run(3.0);
  EXPECT_LT(
      off([](const Eigen::Vector3f &p) {
        return (p - Eigen::Vector3f(-1.0f, -4.0f, 0.0f)).cwiseAbs().maxCoeff() -
               0.5f;
      }),
      0.002f);

  // With nothing to go back to they stay as they are.
  const auto before = emitter->system().read();
  box->removeComponent(box->getComponent<PhMeshComponent3d>());
  run(1.0);
  EXPECT_LT(farthest(emitter->system().read(), before), 0.02f);
}

// PH_PARTICLE_TIMES=1: what a step takes, printed.
TEST_F(PhParticleReturn, Times) {
  if (!std::getenv("PH_PARTICLE_TIMES"))
    GTEST_SKIP() << "set PH_PARTICLE_TIMES to measure";
  std::chrono::duration<double, std::milli> taken{};
  PhMesh3dResource ball(std::shared_ptr<PhMesh3d>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 96, 64)));
  const auto view = ball.view();
  PhMeshSurfaceTable table;
  ASSERT_TRUE(view && table.update(ball.mesh()));
  PhParticleSystem::Source mesh;
  mesh.kind = PhParticleSystem::Source::Kind::Mesh;
  mesh.vertices = view.vertexBuffer();
  mesh.vertexLayout = view.vertexLayout();
  mesh.triangles = table.buffer();
  mesh.count = table.triangleCount();
  for (const bool onMesh : {false, true})
    for (const float strength : {0.0f, 40.0f}) {
      PhParticleSystem system;
      use(system, scattered(1'000'000, strength));
      int step = 0;
      // With what it takes to read them, which waits for the GPU.
      const auto play = [&](int steps) {
        const auto start = std::chrono::steady_clock::now();
        for (const int end = step + steps; step < end;) {
          system.moveTo(++step * PhParticleSystem::Step, {});
          ASSERT_TRUE(
              system.prepare(onMesh ? mesh : PhParticleSystem::Source()));
        }
        system.read();
        taken = std::chrono::steady_clock::now() - start;
      };
      play(5);
      play(0);
      const auto reading = taken;
      play(200);
      std::printf("1000000 particles%s, return %g: %.2f ms a step\n",
                  onMesh ? " on a mesh" : "", strength,
                  (taken - reading).count() / 200);
    }
}

#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhParticleSystem.hpp>
#include <render/PhPointLinks.hpp>
#include <render/PhPointOps.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include <scene/3d/components/PhPointLinksComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhParticleLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What points that are near one another do: a grid on the GPU finds them, and
// going through all of them here says whether it found the right ones.
namespace {

using Particle = PhParticleSystem::Particle;
using Line = PhPointLinks::Line;
using Cloud = std::vector<PhPointCloud::Point>;
using Vec = Eigen::Vector3f;

constexpr int kSize = 128;
constexpr float kStep = static_cast<float>(PhParticleSystem::Step);

class PhNearPoints : public ::testing::Test {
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

bool PhNearPoints::_engineReady = false;

Vec positionOf(const Particle &p) { return Vec(p.position); }
Vec velocityOf(const Particle &p) { return Vec(p.velocity); }

// An Eigen::half is a number on ARM and its bits elsewhere: either way its bits
// are these.
float half(uint32_t bits) {
  return float(Eigen::numext::bit_cast<Eigen::half>(
      static_cast<uint16_t>(bits & 0xffff)));
}
PhColor colorOf(const Line::End &end) {
  return {half(end.color[0]), half(end.color[0] >> 16), half(end.color[1]),
          half(end.color[1] >> 16)};
}

// Many at once all over a box, each its own way.
PhParticleSettings swarm(int count, float size = 2.0f) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = count;
  s.maxParticles = count;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Box;
  s.shapeSize = PhVector3f(size, size, size);
  s.spread = 180.0f;
  s.speed = PhVector2f(0.0f, 1.0f);
  return s;
}

void use(PhParticleSystem &system, const PhParticleSettings &settings) {
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
}
void runTo(PhParticleSystem &system, double seconds,
           const PhParticleSystem::Emitter &emitter = {},
           const PhParticleSystem::Source &source = {}) {
  system.moveTo(seconds, emitter);
  do
    ASSERT_TRUE(system.prepare(source));
  while (system.isBehind());
}
double steps(int count) { return count * PhParticleSystem::Step; }

// The step after `before` taken here, going through all of them for each, and
// `after` held against it. How many had anyone near them.
int compare(const PhParticleSettings &s, const std::vector<Particle> &before,
            const std::vector<Particle> &after) {
  std::map<uint32_t, const Particle *> now;
  for (const Particle &p : after)
    now[p.number] = &p;
  int accompanied = 0;
  for (const Particle &p : before) {
    const auto found = now.find(p.number);
    if (found == now.end())
      continue;
    Vec push = Vec::Zero(), middle = Vec::Zero(), pace = Vec::Zero();
    int near = 0;
    for (const Particle &other : before) {
      const Vec away = positionOf(p) - positionOf(other);
      if (other.number == p.number || away.norm() >= s.neighborDistance)
        continue;
      push += away.normalized() * (1.0f - away.norm() / s.neighborDistance);
      middle -= away;
      pace += velocityOf(other);
      ++near;
    }
    Vec velocity = velocityOf(p);
    if (near > 0) {
      ++accompanied;
      const Vec force =
          s.repulsion * push +
          s.cohesion * middle / (float(near) * s.neighborDistance);
      velocity = pace / float(near) + (velocity - pace / float(near)) *
                                          std::exp(-s.alignment * kStep);
      velocity += force * kStep;
    }
    const Vec got = velocityOf(*found->second);
    EXPECT_LT((got - velocity).norm(), 2e-3f * (1.0f + velocity.norm()))
        << p.number << ": " << got.transpose() << " for "
        << velocity.transpose() << " beside " << near;
    if (::testing::Test::HasFailure())
      return accompanied;
  }
  return accompanied;
}

Cloud scattered(uint32_t count, float size = 1.0f) {
  Cloud points(count);
  uint32_t state = 7;
  const auto next = [&] {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(state >> 8) / 16777216.0f;
  };
  for (auto &point : points) {
    point.position =
        PhVector3f((next() * 2.0f - 1.0f) * size, (next() * 2.0f - 1.0f) * size,
                   (next() * 2.0f - 1.0f) * size);
    point.color = PhColor(next(), next(), next(), 1.0f);
  }
  return points;
}
std::shared_ptr<PhPointCloudResource> cloudOf(const Cloud &points) {
  PhPointCloud cloud;
  cloud.setPoints(points);
  auto resource = std::make_shared<PhPointCloudResource>();
  resource->setPointCloud(std::move(cloud));
  return resource;
}

std::vector<Line> linesOf(const PhPointLinks::Finding &finding) {
  auto *device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
  PhPointLinks links;
  const auto commands = device->acquireCommandBuffer();
  EXPECT_TRUE(links.find(*commands, finding));
  EXPECT_TRUE(commands->submit(false));
  return links.read();
}

using Pair = std::tuple<float, float, float, float, float, float>;
Pair pairOf(const Vec &a, const Vec &b) {
  return {a.x(), a.y(), a.z(), b.x(), b.y(), b.z()};
}
Pair pairOf(const Line &line) {
  return pairOf(Vec(line.ends[0].position), Vec(line.ends[1].position));
}
// From each to the `most` nearest of those after it, worked out here.
std::set<Pair> pairsOf(const std::vector<Vec> &points, float distance,
                       size_t most) {
  std::set<Pair> pairs;
  for (size_t i = 0; i < points.size(); ++i) {
    std::vector<std::pair<float, size_t>> near;
    for (size_t j = i + 1; j < points.size(); ++j)
      if (const float apart = (points[i] - points[j]).norm(); apart < distance)
        near.emplace_back(apart, j);
    std::ranges::sort(near);
    for (size_t k = 0; k < std::min(near.size(), most); ++k)
      pairs.insert(pairOf(points[i], points[near[k].second]));
  }
  return pairs;
}

} // namespace

TEST_F(PhNearPoints, TheyPushPullAndFollowThoseNearThemAndNoOthers) {
  struct Case {
    const char *name;
    float repulsion, cohesion, alignment;
  };
  for (const Case &each :
       {Case{"repulsion", 4.0f, 0.0f, 0.0f}, Case{"cohesion", 0.0f, 3.0f, 0.0f},
        Case{"alignment", 0.0f, 0.0f, 5.0f}, Case{"all", 4.0f, 3.0f, 5.0f}}) {
    SCOPED_TRACE(each.name);
    PhParticleSettings s = swarm(1500);
    s.repulsion = each.repulsion;
    s.cohesion = each.cohesion;
    s.alignment = each.alignment;
    PhParticleSystem system;
    use(system, s);
    // They are born in the first, and there for one another from the second.
    runTo(system, steps(1));
    auto before = system.read();
    ASSERT_EQ(before.size(), 1500u);
    for (int step = 2; step < 5; ++step) {
      runTo(system, steps(step));
      const auto after = system.read();
      EXPECT_GT(compare(s, before, after), 1000);
      if (HasFailure())
        return;
      before = after;
    }
  }
}

// The ring goes round, some have died and some are only just born.
TEST_F(PhNearPoints, OnlyThoseAliveCount) {
  PhParticleSettings s = swarm(0, 1.0f);
  s.rate = 3000.0f;
  s.maxParticles = 1000;
  s.lifetime = PhVector2f(0.05f, 0.3f);
  s.neighborDistance = 0.2f;
  s.repulsion = 5.0f;
  s.alignment = 2.0f;
  PhParticleSystem system;
  use(system, s);
  runTo(system, steps(40));
  for (int step = 41; step < 60; ++step) {
    const auto before = system.read();
    runTo(system, steps(step));
    EXPECT_GT(compare(s, before, system.read()), 200);
    if (HasFailure())
      return;
  }
}

// Each source binds buffers of its own before the grid's.
TEST_F(PhNearPoints, WhateverTheyAreBornOn) {
  PhScene3d scene;
  auto *from = scene.rootNode()->addChild(std::make_unique<PhNode3d>("From"));
  auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("To"));
  auto asset = std::make_shared<PhParticleResource>();
  PhParticleSettings s = swarm(1500);
  s.repulsion = 4.0f;
  s.cohesion = 2.0f;
  s.alignment = 3.0f;
  asset->setSettings(s);
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(asset));
  node->addComponent(emitter);

  auto shape = std::make_shared<PhMeshComponent3d>();
  auto mesh = std::make_shared<PhMesh3dResource>();
  mesh->setMesh(PhPrimitiveMesh3d::makeSphereGeometry(1.0f));
  shape->setMesh(PhRef<PhMesh3dResource>(mesh));
  auto drawn = std::make_shared<PhPointCloudRendererComponent3d>();
  drawn->setPointCloud(PhRef<PhPointCloudResource>(cloudOf(scattered(4000))));
  PhImage image(2, 2, PhPixelFormat::RGBA8);
  std::memset(image.data(), 255, 16);
  auto picture = std::make_shared<PhImageTextureResource>();
  picture->setImage(std::make_shared<PhImage>(std::move(image)));
  picture->prepareGpuResources();

  for (const std::string name : {"mesh", "points", "picture"}) {
    SCOPED_TRACE(name);
    if (name == "mesh") {
      from->addComponent(shape);
      emitter->setSource(PhRef<PhNode3d>(from));
    } else if (name == "points") {
      from->removeComponent(shape.get());
      from->addComponent(drawn);
    } else {
      emitter->setSource({});
      emitter->setSourceTexture(PhRef<PhTextureResource>(picture));
      // A metre high, it would have them closer than each is looked at.
      node->transform().setScale({5.0f, 5.0f, 5.0f});
    }
    emitter->stop();
    emitter->seek(steps(1));
    scene.updateContent();
    const auto before = emitter->system().read();
    ASSERT_EQ(before.size(), 1500u);
    emitter->seek(steps(2));
    scene.updateContent();
    EXPECT_GT(compare(s, before, emitter->system().read()), 1000);
  }
}

TEST_F(PhNearPoints, OneSeedIsTheSameFlockAtAnyFrameRate) {
  PhParticleSettings s = swarm(200);
  s.rate = 1000.0f;
  s.maxParticles = 4000;
  s.lifetime = PhVector2f(0.5f, 2.0f);
  s.repulsion = 4.0f;
  s.cohesion = 3.0f;
  s.alignment = 5.0f;
  s.cruiseSpeed = 1.0f;
  std::vector<std::vector<Particle>> seen;
  for (const double frame : {1.0 / 60.0, 1.0 / 24.0, 1.0 / 144.0}) {
    PhParticleSystem system;
    use(system, s);
    for (int i = 1; i * frame < 3.0; ++i)
      runTo(system, i * frame);
    runTo(system, 3.0);
    seen.push_back(system.read());
  }
  ASSERT_GT(seen[0].size(), 1000u);
  for (const auto &other : {seen[1], seen[2]}) {
    ASSERT_EQ(seen[0].size(), other.size());
    EXPECT_EQ(std::memcmp(seen[0].data(), other.data(),
                          other.size() * sizeof(Particle)),
              0);
  }
}

// As long as nobody has died, all there ever were are worked out again.
TEST_F(PhNearPoints, AMomentSoughtIsTheFlockPlayedTo) {
  PhParticleSettings s = swarm(500);
  s.rate = 200.0f;
  s.maxParticles = 3000;
  s.repulsion = 4.0f;
  s.cohesion = 3.0f;
  s.alignment = 5.0f;
  PhParticleSystem played, sought;
  use(played, s);
  use(sought, s);
  for (int i = 1; i <= 300; ++i)
    runTo(played, steps(i));
  runTo(sought, steps(300));
  const auto expected = played.read(), got = sought.read();
  ASSERT_GT(expected.size(), 1400u);
  ASSERT_EQ(expected.size(), got.size());
  EXPECT_EQ(
      std::memcmp(expected.data(), got.data(), got.size() * sizeof(Particle)),
      0);
}

// All in one place, far more than are looked at one by one.
TEST_F(PhNearPoints, ACrowdComesApartWithoutBeingThrownAbout) {
  PhParticleSettings s = swarm(3000);
  s.shape = PhParticleShape::Point;
  s.speed = PhVector2f(0.0f, 0.0f);
  s.neighborDistance = 0.1f;
  s.repulsion = 1000.0f;
  s.drag = 20.0f;
  PhParticleSystem system;
  use(system, s);
  runTo(system, steps(1));
  std::map<uint32_t, Vec> last;
  for (const Particle &p : system.read())
    last[p.number] = positionOf(p);
  ASSERT_EQ(last.size(), 3000u);
  for (int step = 2; step < 90; ++step) {
    runTo(system, steps(step));
    for (const Particle &p : system.read()) {
      ASSERT_TRUE(positionOf(p).allFinite());
      ASSERT_TRUE(velocityOf(p).allFinite());
      // Half their distance from a push in one step, and what it goes on by.
      ASSERT_LT((positionOf(p) - last[p.number]).norm(), 0.25f);
      last[p.number] = positionOf(p);
    }
  }
  // Hardly any has more than a few within half the distance now.
  int crowded = 0;
  Vec middle = Vec::Zero();
  for (const auto &[number, at] : last) {
    middle += at / float(last.size());
    int near = 0;
    for (const auto &[other, there] : last)
      near += other != number && (at - there).norm() < 0.05f;
    crowded += near > 4;
  }
  EXPECT_LT(crowded, 150);
  EXPECT_LT(middle.norm(), 0.1f);
}

TEST_F(PhNearPoints, AFlockComesToFlyOneWayAtItsSpeed) {
  PhParticleSettings s = swarm(800, 1.0f);
  s.speed = PhVector2f(0.5f, 1.5f);
  s.neighborDistance = 0.5f;
  s.alignment = 6.0f;
  s.cohesion = 1.0f;
  s.repulsion = 0.5f;
  s.cruiseSpeed = 2.0f;
  PhParticleSystem system;
  use(system, s);
  // How much of their ways they have in common with those near them.
  const auto agreement = [&] {
    const auto all = system.read();
    float sum = 0.0f;
    int pairs = 0;
    for (const Particle &a : all)
      for (const Particle &b : all)
        if (a.number < b.number &&
            (positionOf(a) - positionOf(b)).norm() < 0.3f) {
          sum += velocityOf(a).normalized().dot(velocityOf(b).normalized());
          ++pairs;
        }
    return sum / float(std::max(pairs, 1));
  };
  runTo(system, steps(1));
  EXPECT_LT(agreement(), 0.2f);
  runTo(system, 6.0);
  EXPECT_GT(agreement(), 0.95f);
  float speed = 0.0f;
  const auto all = system.read();
  for (const Particle &p : all)
    speed += velocityOf(p).norm() / float(all.size());
  // A little less: the mean of ways that differ is shorter than each.
  EXPECT_GT(speed, 1.6f);
  EXPECT_LT(speed, 2.1f);
}

TEST_F(PhNearPoints, TheSpeedKeptUpNeedsNobodyNear) {
  PhParticleSettings s = swarm(10, 100.0f);
  s.speed = PhVector2f(0.2f, 5.0f);
  s.cruiseSpeed = 1.5f;
  PhParticleSystem system;
  use(system, s);
  runTo(system, 5.0);
  const auto all = system.read();
  ASSERT_EQ(all.size(), 10u);
  for (const Particle &p : all)
    EXPECT_NEAR(velocityOf(p).norm(), 1.5f, 0.01f);
}

TEST_F(PhNearPoints, LinesGoToTheNearestOfThoseNearEnough) {
  const Cloud points = scattered(3000);
  const auto cloud = cloudOf(points);
  const auto draw = cloud->takeDraw();
  const auto full = PhGpuPoints::fromCloud(*cloud->pointCloud());
  ASSERT_TRUE(full);
  std::vector<Vec> places;
  std::map<Pair, std::pair<PhColor, PhColor>> colors;
  for (const auto &point : points)
    places.push_back(point.position.toEigen());

  for (const int most : {1, 3, 8})
    for (const bool packed : {true, false}) {
      SCOPED_TRACE(std::to_string(most) + (packed ? " packed" : " in full"));
      PhPointLinks::Finding finding;
      finding.points = packed ? draw.buffer.get() : full->buffer().get();
      finding.layout = packed ? PhPointLayout::Packed : PhPointLayout::Full;
      finding.count = 3000;
      finding.distance = 0.2f;
      finding.most = most;
      finding.opacity = 0.8f;
      const auto lines = linesOf(finding);
      const auto expected = pairsOf(places, 0.2f, size_t(most));
      ASSERT_GT(expected.size(), 2000u);
      std::set<Pair> got;
      for (const Line &line : lines) {
        got.insert(pairOf(line));
        const float apart =
            (Vec(line.ends[0].position) - Vec(line.ends[1].position)).norm();
        ASSERT_NEAR(colorOf(line.ends[0]).a, 0.8f * (1.0f - apart / 0.2f),
                    2e-3f);
        ASSERT_EQ(colorOf(line.ends[0]).a, colorOf(line.ends[1]).a);
      }
      EXPECT_EQ(lines.size(), got.size());
      EXPECT_EQ(got, expected);
    }

  // Each end in the colour of its point, or white.
  PhPointLinks::Finding finding;
  finding.points = full->buffer().get();
  finding.count = 3000;
  for (const bool colored : {true, false}) {
    finding.colored = colored;
    for (const Line &line : linesOf(finding))
      for (const auto &end : line.ends) {
        const auto of = std::ranges::find_if(points, [&](const auto &p) {
          return p.position.toEigen() == Vec(end.position);
        });
        ASSERT_NE(of, points.end());
        ASSERT_NEAR(colorOf(end).r, colored ? of->color.r : 1.0f, 5e-3f);
        ASSERT_NEAR(colorOf(end).b, colored ? of->color.b : 1.0f, 5e-3f);
      }
  }
}

TEST_F(PhNearPoints, NoLineLeadsToAPointThatIsNotShown) {
  const auto cloud = cloudOf(scattered(2000));
  PhPointFilter filter;
  filter.by = PhPointFilterBy::Sphere;
  filter.radius = 0.7f;
  const auto points =
      PhPointOps::filter(*PhGpuPoints::fromCloud(*cloud->pointCloud()), filter);
  ASSERT_TRUE(points);
  std::vector<Vec> shown;
  for (const PhGpuPoint &p : points->read())
    if (p.isShown())
      shown.emplace_back(p.position);
  ASSERT_GT(shown.size(), 200u);
  PhPointLinks::Finding finding;
  finding.points = points->buffer().get();
  finding.count = points->count();
  finding.distance = 0.25f;
  std::set<Pair> got;
  for (const Line &line : linesOf(finding))
    got.insert(pairOf(line));
  EXPECT_EQ(got, pairsOf(shown, 0.25f, 4));
}

TEST_F(PhNearPoints, ACrowdHasNoMoreLinesThanItMay) {
  PhPointLinks::Finding finding;
  const auto cloud = cloudOf(scattered(5000, 0.05f));
  const auto draw = cloud->takeDraw();
  finding.points = draw.buffer.get();
  finding.layout = draw.layout;
  finding.count = 5000;
  finding.distance = 1.0f;
  finding.most = 2;
  const auto lines = linesOf(finding);
  EXPECT_GT(lines.size(), 9000u);
  EXPECT_LE(lines.size(), 10000u);
  for (const Line &line : lines)
    for (const auto &end : line.ends)
      ASSERT_TRUE(Vec(end.position).allFinite());

  // Nothing to join.
  finding.count = 1;
  EXPECT_TRUE(linesOf(finding).empty());
  finding.count = 5000;
  finding.distance = 0.0f;
  EXPECT_TRUE(linesOf(finding).empty());
}

TEST_F(PhNearPoints, TheLinesOfParticlesGoWithThem) {
  PhParticleSettings s = swarm(1000);
  s.gravity = PhVector3f(0.0f, -5.0f, 0.0f);
  s.linkDistance = 0.3f;
  s.linkMost = 4;
  s.linkOpacity = 1.0f;
  s.color = s.colorTo = PhColor(0.5f, 1.0f, 0.25f, 1.0f);
  s.colorOverLife = PhGradient();
  PhParticleSystem system;
  use(system, s);
  // Between two steps they are where they are drawn, not where the last left
  // them.
  for (const double seconds : {0.5, 0.5 + 0.4 * PhParticleSystem::Step}) {
    runTo(system, seconds);
    ASSERT_TRUE(system.link());
    const float since = static_cast<float>(seconds - 0.5);
    std::vector<Vec> places;
    for (const Particle &p : system.read())
      places.push_back(positionOf(p) + velocityOf(p) * since);
    const auto lines = system.readLinks();
    const auto expected = pairsOf(places, 0.3f, 4);
    ASSERT_GT(expected.size(), 500u);
    // A pair at the very distance may fall either way.
    EXPECT_NEAR(double(lines.size()), double(expected.size()), 3.0);
    for (const Line &line : lines)
      for (const auto &end : line.ends) {
        float nearest = 1.0f;
        for (const Vec &place : places)
          nearest = std::min(nearest, (place - Vec(end.position)).norm());
        ASSERT_LT(nearest, 1e-4f);
        ASSERT_NEAR(colorOf(end).r, 0.5f, 1e-3f);
        ASSERT_NEAR(colorOf(end).b, 0.25f, 1e-3f);
      }
  }
  s.linkDistance = 0.0f;
  use(system, s);
  ASSERT_TRUE(system.link());
  EXPECT_TRUE(system.readLinks().empty());
}

namespace {

// Seen from the origin along +Z, a metre at five metres 22 of 128 pixels.
struct Stage {
  PhScene3d scene;
  PhNode3d *node = nullptr;

  Stage() {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *eye =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
    node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Points"));
    node->transform().setPosition({0.0f, 0.0f, 5.0f});
    scene.load();
  }

  std::vector<PhColor> render() {
    scene.updateContent();
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    std::vector<PhColor> pixels;
    if (!renderer.render(scene) || !renderer.image())
      return pixels;
    const uint8_t *data = renderer.image()->data();
    for (size_t i = 0; i < size_t(kSize) * kSize; ++i)
      pixels.emplace_back(data[i * 4] / 255.0f, data[i * 4 + 1] / 255.0f,
                          data[i * 4 + 2] / 255.0f, 1.0f);
    return pixels;
  }
};

// The brightest of a few pixels one above another, so far right of the middle.
PhColor brightest(const std::vector<PhColor> &pixels, int right) {
  PhColor most(0.0f, 0.0f, 0.0f, 0.0f);
  for (int up = -4; up <= 4 && !pixels.empty(); ++up) {
    const PhColor &c =
        pixels[size_t(kSize / 2 - up) * kSize + size_t(kSize / 2 + right)];
    if (c.r + c.g + c.b > most.r + most.g + most.b)
      most = c;
  }
  return most;
}

Cloud redAndBlue(float apart) {
  Cloud points(2);
  points[0].position = PhVector3f(-0.5f * apart, 0.0f, 0.0f);
  points[0].color = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  points[1].position = PhVector3f(0.5f * apart, 0.0f, 0.0f);
  points[1].color = PhColor(0.0f, 0.0f, 1.0f, 1.0f);
  return points;
}

} // namespace

TEST_F(PhNearPoints, ALineIsSeenFromTheOneToTheOther) {
  for (const auto blend : {PhParticleBlend::Additive, PhParticleBlend::Alpha}) {
    Stage stage;
    auto cloud = cloudOf(redAndBlue(2.0f));
    auto drawn = std::make_shared<PhPointCloudRendererComponent3d>();
    drawn->setPointCloud(PhRef<PhPointCloudResource>(cloud));
    auto links = std::make_shared<PhPointLinksComponent3d>();
    links->setDistance(20.0f);
    links->setWidth(0.2f);
    links->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    links->setBlend(blend);
    stage.node->addComponent(links);
    stage.render();
    EXPECT_EQ(links->status().severity, PhSeverity::Info);
    EXPECT_TRUE(links->links().isEmpty());

    stage.node->addComponent(drawn);
    auto image = stage.render();
    EXPECT_EQ(links->status().severity, PhSeverity::Ok);
    // The two ends are 22 pixels from the middle, a mirrored picture or not.
    const PhColor one = brightest(image, -15), other = brightest(image, 15);
    EXPECT_GT(std::max(one.r, one.b), 0.6f);
    EXPECT_LT(std::min(one.r, one.b), 0.5f);
    EXPECT_GT(one.r > one.b ? other.b : other.r, 0.6f);
    const PhColor middle = brightest(image, 0);
    EXPECT_GT(middle.r, 0.4f);
    EXPECT_NEAR(middle.r, middle.b, 0.1f);
    EXPECT_LT(brightest(image, 30).b + brightest(image, -30).b, 0.01f);

    // Too far for a line, then near enough again: the cloud is another each
    // time, which it sees by itself.
    cloud->setPointCloud(*cloudOf(redAndBlue(40.0f))->pointCloud());
    stage.scene.updateContent();
    EXPECT_TRUE(links->links().read().empty());
    cloud->setPointCloud(*cloudOf(redAndBlue(2.0f))->pointCloud());
    stage.scene.updateContent();
    EXPECT_EQ(links->links().read().size(), 1u);
  }
}

// A thin line is a faint one rather than one with gaps.
TEST_F(PhNearPoints, AThinLineIsFaintAndWhole) {
  Stage stage;
  auto drawn = std::make_shared<PhPointCloudRendererComponent3d>();
  drawn->setPointCloud(PhRef<PhPointCloudResource>(cloudOf(redAndBlue(2.0f))));
  stage.node->addComponent(drawn);
  // Askew, so that it crosses the rows of pixels.
  stage.node->transform().setRotation(
      PhQuaternionf(Eigen::Quaternionf(Eigen::AngleAxisf(0.1f, Vec::UnitZ()))));
  auto links = std::make_shared<PhPointLinksComponent3d>();
  links->setDistance(100.0f);
  links->setSourceColor(false);
  links->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  // A pixel is 4.5 cm there.
  links->setWidth(0.03f);
  stage.node->addComponent(links);
  const auto image = stage.render();
  float least = 1.0f, most = 0.0f;
  for (int right = -18; right <= 18; ++right) {
    const float seen = brightest(image, right).g;
    least = std::min(least, seen);
    most = std::max(most, seen);
  }
  EXPECT_GT(least, 0.25f);
  EXPECT_LT(most, 0.85f);
}

TEST_F(PhNearPoints, TheDistanceIsInTheWorldWhateverThePointsAreScaledTo) {
  Stage stage;
  auto *shown =
      stage.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Cloud"));
  shown->transform().setScale({0.01f, 0.01f, 0.01f});
  auto drawn = std::make_shared<PhPointCloudRendererComponent3d>();
  drawn->setPointCloud(
      PhRef<PhPointCloudResource>(cloudOf(redAndBlue(100.0f))));
  shown->addComponent(drawn);
  auto links = std::make_shared<PhPointLinksComponent3d>();
  links->setSource(PhRef<PhNode3d>(shown));
  stage.node->addComponent(links);
  links->setDistance(0.9f);
  stage.scene.updateContent();
  EXPECT_TRUE(links->links().read().empty());
  links->setDistance(1.1f);
  stage.scene.updateContent();
  EXPECT_EQ(links->links().read().size(), 1u);
}

TEST_F(PhNearPoints, ParticlesInASceneAndOnALayerHaveThem) {
  PhParticleSettings s = swarm(300, 2.0f);
  s.speed = PhVector2f(0.0f, 0.0f);
  s.size = PhVector2f(0.0f, 0.0f);
  s.linkDistance = 0.6f;
  s.linkWidth = 0.05f;
  s.linkOpacity = 1.0f;
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(s);
  const auto lit = [](const std::vector<PhColor> &pixels) {
    return std::ranges::count_if(pixels,
                                 [](const PhColor &c) { return c.g > 0.1f; });
  };
  Stage stage;
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(asset));
  stage.node->addComponent(emitter);
  emitter->seek(0.5);
  EXPECT_GT(lit(stage.render()), 300);
  EXPECT_GT(emitter->system().readLinks().size(), 300u);

  PhSceneComposite composite;
  auto *canvasLayer =
      composite.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvasLayer->setSize({float(kSize), float(kSize)});
  auto canvas = std::make_shared<PhCanvasLayerComponent>();
  canvasLayer->addComponent(canvas);
  auto *layer = canvasLayer->addChild(std::make_unique<PhLayer>("Emitter"));
  auto flat = std::make_shared<PhParticleLayerComponent>();
  flat->setParticles(PhRef<PhParticleResource>(asset));
  flat->setPixelsPerUnit(40.0f);
  layer->addComponent(flat);
  composite.load();
  flat->seek(0.5);
  composite.advanceContent(100.0);
  composite.beginRenderEpoch();
  int width = 0, height = 0;
  const auto texture = canvas->renderToTexture(width, height);
  ASSERT_TRUE(texture);
  EXPECT_GT(flat->system().readLinks().size(), 300u);
  auto commands = PhEngine::instance()
                      .getSubsystem<PhGpuServer>()
                      .device()
                      ->acquireCommandBuffer();
  std::vector<uint8_t> bytes(size_t(width) * height * 4);
  ASSERT_TRUE(phDownload8Bits(*commands, *texture, bytes.data()));
  commands->submit(true);
  int bright = 0;
  for (size_t i = 0; i < bytes.size(); i += 4)
    bright += bytes[i + 1] > 25;
  EXPECT_GT(bright, 300);

  // Without them there is nothing to be seen: the particles have no size.
  s.linkDistance = 0.0f;
  asset->setSettings(s);
  EXPECT_EQ(lit(stage.render()), 0);
}

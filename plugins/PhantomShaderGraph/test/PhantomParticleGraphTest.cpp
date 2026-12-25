#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <graph/PhGraphPort.hpp>
#include <render/PhParticlePlayback.hpp>
#include <render/PhParticleSystem.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include "PhShaderCodeNode.hpp"
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderParticleNodes.hpp"
#include "PhShaderTextureNodes.hpp"
#include "PhShaderVectorNodes.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A graph that moves particles, read back from the GPU they live on.
namespace {

using namespace std::chrono_literals;
using Particle = PhParticleSystem::Particle;

constexpr const char *kFamily = PhParticleGraphResource::kFamily;

std::vector<std::string> messages(const Drawing &drawing) {
  std::vector<std::string> all;
  for (const auto &issue : written(drawing).issues)
    all.push_back(issue.message);
  return all;
}

TEST(PhParticleGraphWriter, ComesToOneOfEachOutputAtLeastToOne) {
  Drawing drawing(kFamily);
  ASSERT_EQ(messages(drawing).size(), 1u);
  EXPECT_TRUE(messages(drawing)[0].starts_with("Add a Particle Step"));
  drawing.add<PhShaderParticleBirthNode>();
  EXPECT_TRUE(messages(drawing).empty());
  drawing.add<PhShaderParticleStepNode>();
  EXPECT_TRUE(messages(drawing).empty());
  auto *second = drawing.add<PhShaderParticleStepNode>();
  const auto issues = written(drawing).issues;
  ASSERT_EQ(issues.size(), 1u);
  EXPECT_EQ(issues[0].node, second->id());
}

TEST(PhParticleGraphWriter, BothOutputsShareWhatTheyRead) {
  Drawing drawing(kFamily);
  auto *birth = drawing.add<PhShaderParticleBirthNode>();
  auto *step = drawing.add<PhShaderParticleStepNode>();
  auto *first = drawing.add<PhShaderTextureNode>();
  auto *second = drawing.add<PhShaderTextureNode>();
  second->setTexture("other");
  auto *speed = drawing.add<PhShaderFloatNode>();
  speed->setParameter("speed");
  drawing.wire(first, "color", birth, "color");
  drawing.wire(second, "color", step, "color");
  drawing.wire(first, "color", step, "force");
  drawing.wire(speed, "out", birth, "size");
  drawing.wire(speed, "out", step, "size");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  EXPECT_EQ(source.program.shading, PhShaderGraphProgram::Shading::Particles);
  ASSERT_EQ(source.program.textures.size(), 2u);
  EXPECT_EQ(source.program.reads.textures, (std::vector<size_t>{0, 1}));
  EXPECT_EQ(source.program.values.size(), 1u);
}

class PhParticleGraphCross : public ::testing::Test {
protected:
  PhShaderCross compiler{bundle()};
  TempProject project;
};

// All of them in one graph, both unwired and fed something wider than one
// number: what they come to is added up.
TEST_F(PhParticleGraphCross, EveryNodeCompiles) {
  PhGraph catalog;
  catalog.setFamily(kFamily);
  const auto names = catalog.nodeTypeNames();
  ASSERT_GE(names.size(), 20u);
  EXPECT_TRUE(std::ranges::find(names, "ShaderCameraNode") == names.end());
  EXPECT_TRUE(std::ranges::find(names, "ShaderPictureNode") == names.end());
  Drawing drawing(kFamily);
  auto *step = drawing.add<PhShaderParticleStepNode>();
  auto *birth = drawing.add<PhShaderParticleBirthNode>();
  auto *color = drawing.add<PhShaderColorNode>();
  PhGraphNode *sum = nullptr;
  for (const std::string &name : names) {
    // A comment, a group: nothing of its own to compile.
    if (!name.starts_with("Shader"))
      continue;
    if (name.starts_with("ShaderParticle") && name != "ShaderParticleNode")
      continue;
    for (const bool wired : {false, true}) {
      auto *node = drawing.graph.createNode(name);
      ASSERT_TRUE(node) << name;
      if (wired)
        for (auto *port : node->inputs())
          drawing.wire(color, "color", node, port->name().c_str());
      for (auto *port : node->outputs()) {
        auto *add = drawing.add<PhShaderMathNode>();
        add->setOperation(PhShaderMathNode::Operation::Add);
        drawing.wire(node, port->name().c_str(), add, "a");
        if (sum)
          drawing.wire(sum, "out", add, "b");
        sum = add;
      }
    }
  }
  for (auto *port : step->inputs())
    drawing.wire(sum, "out", step, port->name().c_str());
  for (auto *port : birth->inputs())
    drawing.wire(sum, "out", birth, port->name().c_str());
  EXPECT_EQ(text(compiled(compiler, drawing.model(), kFamily, project.path)),
            "");
}

// ── Moving them ──────────────────────────────────────────────────────────────

class PhParticleGraphRender : public ::testing::Test {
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
  std::shared_ptr<PhParticleGraphResource> graph;
  std::shared_ptr<PhParticleResource> particles;
  PhParticlePlayback playback;

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    graph = std::make_shared<PhParticleGraphResource>();
    particles = std::make_shared<PhParticleResource>();
    particles->setGraph(PhRef<PhParticleGraphResource>(graph));
  }

  void show(const Drawing &drawing) {
    graph->setModel(drawing.model());
    ASSERT_TRUE(graph->waitBuilt(60s));
    ASSERT_EQ(graph->status().severity, PhSeverity::Ok)
        << text(graph->issues()) << graph->status().message;
  }
  void set(const PhParticleSettings &settings) {
    particles->setSettings(settings);
  }
  std::vector<Particle> at(double seconds) {
    playback.seek(seconds);
    return now();
  }
  std::vector<Particle> now() {
    do
      playback.prepare(particles.get());
    while (playback.isLive() && playback.system().isBehind());
    EXPECT_NE(playback.diagnostic().severity, PhSeverity::Error)
        << playback.diagnostic().message;
    return playback.system().read();
  }
};

bool PhParticleGraphRender::_engineReady = false;

// So many at once that live for ten seconds, held still at the emitter.
PhParticleSettings still(int count) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = count;
  s.lifetime = PhVector2f(10.0f, 10.0f);
  s.shape = PhParticleShape::Point;
  s.speed = PhVector2f(0.0f, 0.0f);
  s.gravity = PhVector3f(0.0f, 0.0f, 0.0f);
  s.size = PhVector2f(1.0f, 1.0f);
  return s;
}

// Everything that moves them at once.
PhParticleSettings busy() {
  PhParticleSettings s;
  s.rate = 500.0f;
  s.burst = 40;
  s.lifetime = PhVector2f(0.4f, 1.0f);
  s.shape = PhParticleShape::Sphere;
  s.gravity = PhVector3f(0.0f, -9.81f, 0.0f);
  s.drag = 0.5f;
  s.wind = PhVector3f(1.0f, 0.0f, 0.0f);
  s.turbulence = 3.0f;
  s.vortex = 2.0f;
  s.attraction = 1.0f;
  s.color = PhColor(0.9f, 0.5f, 0.1f, 0.7f);
  return s;
}

bool same(const std::vector<Particle> &a, const std::vector<Particle> &b) {
  return a.size() == b.size() && !a.empty() &&
         std::memcmp(a.data(), b.data(), a.size() * sizeof(Particle)) == 0;
}

float half(uint32_t bits) {
  return float(Eigen::numext::bit_cast<Eigen::half>(
      static_cast<uint16_t>(bits & 0xffff)));
}

PhShaderVector3Node *vector(Drawing &drawing, const PhVector3f &value) {
  auto *node = drawing.add<PhShaderVector3Node>();
  node->setValue(value);
  return node;
}

PhShaderFloatNode *number(Drawing &drawing, float value) {
  auto *node = drawing.add<PhShaderFloatNode>();
  node->setValue(value);
  return node;
}

// Swirls that carry them, and a colour from where they are.
void swirls(Drawing &drawing) {
  auto *particle = drawing.add<PhShaderParticleNode>();
  auto *curl = drawing.add<PhShaderCurlNoiseNode>();
  curl->setStrength(6.0f);
  curl->setSpeed(0.5f);
  auto *step = drawing.add<PhShaderParticleStepNode>();
  auto *birth = drawing.add<PhShaderParticleBirthNode>();
  drawing.wire(particle, "position", curl, "position");
  drawing.wire(curl, "out", step, "force");
  drawing.wire(particle, "position", step, "color");
  drawing.wire(particle, "random", birth, "position");
}

TEST_F(PhParticleGraphRender, OneThatSaysNothingLeavesThemAsTheSettingsHaveIt) {
  Drawing drawing(kFamily);
  drawing.add<PhShaderParticleStepNode>();
  drawing.add<PhShaderParticleBirthNode>();
  show(drawing);
  set(busy());
  const auto graphed = at(1.5);
  particles->setGraph({});
  const auto plain = at(1.5);
  ASSERT_GT(plain.size(), 200u);
  EXPECT_TRUE(same(graphed, plain));
}

TEST_F(PhParticleGraphRender, AMomentSoughtIsTheMomentPlayedTo) {
  Drawing drawing(kFamily);
  swirls(drawing);
  show(drawing);
  set(busy());
  playback.play();
  for (int i = 0; i < 126; ++i) {
    playback.advance(1.0 / 60.0);
    now();
  }
  const auto played = now();
  ASSERT_GT(played.size(), 200u);
  const double moment = playback.position();
  playback.pause();
  at(5.0);
  EXPECT_TRUE(same(played, at(moment)));

  PhParticlePlayback slow;
  slow.play();
  for (int i = 0; i < 50; ++i) {
    slow.advance(moment / 50.0);
    slow.prepare(particles.get());
  }
  EXPECT_TRUE(same(played, slow.system().read()));
}

TEST_F(PhParticleGraphRender, AForceIsAnAccelerationOnTopOfTheSettings) {
  Drawing drawing(kFamily);
  auto *step = drawing.add<PhShaderParticleStepNode>();
  drawing.wire(vector(drawing, {0.0f, -4.0f, 2.0f}), "out", step, "force");
  show(drawing);
  auto settings = still(10);
  settings.gravity = PhVector3f(0.0f, -6.0f, 0.0f);
  set(settings);
  const auto graphed = at(1.0);
  particles->setGraph({});
  settings.gravity = PhVector3f(0.0f, -10.0f, 2.0f);
  set(settings);
  const auto plain = at(1.0);
  ASSERT_EQ(graphed.size(), 10u);
  for (size_t i = 0; i < 10; ++i)
    for (int c = 0; c < 3; ++c)
      EXPECT_NEAR(graphed[i].position[c], plain[i].position[c], 1e-4f);
}

TEST_F(PhParticleGraphRender, ABirthSaysWhatEachBeginsAs) {
  Drawing drawing(kFamily);
  auto *particle = drawing.add<PhShaderParticleNode>();
  auto *birth = drawing.add<PhShaderParticleBirthNode>();
  auto *row = drawing.add<PhShaderCombineNode>();
  drawing.wire(particle, "number", row, "x");
  drawing.wire(row, "xyz", birth, "position");
  drawing.wire(vector(drawing, {0.0f, 1.0f, 0.0f}), "out", birth, "velocity");
  drawing.wire(number(drawing, 0.25f), "out", birth, "size");
  drawing.wire(vector(drawing, {0.25f, 0.5f, 0.75f}), "out", birth, "color");
  drawing.wire(number(drawing, 0.5f), "out", birth, "opacity");
  // Longer than any may live: which can be alive is known from the settings.
  drawing.wire(number(drawing, 1000.0f), "out", birth, "lifetime");
  show(drawing);
  auto settings = still(8);
  settings.lifetime = PhVector2f(1.0f, 3.0f);
  set(settings);
  const auto alive = at(0.5);
  ASSERT_EQ(alive.size(), 8u);
  for (const Particle &p : alive) {
    EXPECT_NEAR(p.position[0], float(p.number), 1e-4f);
    EXPECT_NEAR(p.position[1], 0.5f, 1e-4f);
    EXPECT_EQ(p.life, 3.0f);
    EXPECT_EQ(p.size, 0.25f);
    EXPECT_NEAR(half(p.color[0]), 0.25f, 1e-3f);
    EXPECT_NEAR(half(p.color[0] >> 16), 0.5f, 1e-3f);
    EXPECT_NEAR(half(p.color[1]), 0.75f, 1e-3f);
    EXPECT_NEAR(half(p.color[1] >> 16), 0.5f, 1e-3f);
  }
  EXPECT_EQ(at(2.9).size(), 8u);
  EXPECT_TRUE(at(3.1).empty());
}

TEST_F(PhParticleGraphRender, KnowsAParticleAsItIs) {
  auto settings = still(4);
  settings.size = PhVector2f(0.3f, 0.3f);
  settings.color = settings.colorTo = PhColor(0.25f, 0.5f, 0.75f, 0.5f);
  settings.lifetime = PhVector2f(4.0f, 4.0f);
  set(settings);
  playback.emitter().matrix(1, 3) = 3.0f;

  // What a step is told is written where it can be read.
  Drawing drawing(kFamily);
  auto *particle = drawing.add<PhShaderParticleNode>();
  auto *step = drawing.add<PhShaderParticleStepNode>();
  auto *first = drawing.add<PhShaderCombineNode>();
  drawing.wire(particle, "seconds", first, "x");
  drawing.wire(particle, "age", first, "y");
  drawing.wire(particle, "lifetime", first, "z");
  drawing.wire(first, "xyz", step, "velocity");
  drawing.wire(particle, "random", step, "color");
  show(drawing);
  const float before = float(1.0 - PhParticleSystem::Step);
  auto alive = at(1.0);
  ASSERT_EQ(alive.size(), 4u);
  EXPECT_NEAR(alive[0].velocity[0], before, 1e-4f);
  EXPECT_NEAR(alive[0].velocity[1], before / 4.0f, 1e-4f);
  EXPECT_NEAR(alive[0].velocity[2], 4.0f, 1e-4f);
  EXPECT_NE(alive[0].color[0], alive[1].color[0]);
  for (const Particle &p : alive) {
    EXPECT_NE(half(p.color[0]), half(p.color[0] >> 16));
    EXPECT_TRUE(half(p.color[0]) >= 0.0f && half(p.color[0]) <= 1.0f);
  }
  const auto kept = alive[0].color[0];
  EXPECT_EQ(at(2.0)[0].color[0], kept);

  // As it is born, for all of it stays then.
  Drawing other(kFamily);
  particle = other.add<PhShaderParticleNode>();
  auto *birth = other.add<PhShaderParticleBirthNode>();
  auto *second = other.add<PhShaderCombineNode>();
  other.wire(particle, "size", second, "x");
  other.wire(particle, "number", second, "y");
  other.wire(particle, "alpha", second, "z");
  other.wire(second, "xyz", birth, "color");
  auto *place = other.add<PhShaderMathNode>();
  place->setOperation(PhShaderMathNode::Operation::Add);
  other.wire(particle, "emitter", place, "a");
  other.wire(particle, "color", place, "b");
  other.wire(place, "out", birth, "position");
  show(other);
  alive = at(0.5);
  ASSERT_EQ(alive.size(), 4u);
  EXPECT_NEAR(half(alive[3].color[0]), 0.3f, 1e-3f);
  EXPECT_NEAR(half(alive[3].color[0] >> 16), 3.0f, 1e-3f);
  EXPECT_NEAR(half(alive[3].color[1]), 0.5f, 1e-3f);
  EXPECT_NEAR(alive[3].position[0], 0.25f, 1e-4f);
  EXPECT_NEAR(alive[3].position[1], 3.5f, 1e-4f);
  EXPECT_NEAR(alive[3].position[2], 0.75f, 1e-4f);
}

TEST_F(PhParticleGraphRender, TimeIsTheParticles) {
  Drawing drawing(kFamily);
  auto *step = drawing.add<PhShaderParticleStepNode>();
  drawing.wire(drawing.add<PhShaderTimeNode>(), "time", step, "velocity");
  show(drawing);
  set(still(1));
  const auto alive = at(2.0);
  ASSERT_EQ(alive.size(), 1u);
  EXPECT_NEAR(alive[0].velocity[0], 2.0f - 1.0f / 60.0f, 1e-3f);
}

TEST_F(PhParticleGraphRender, OneThatEndsIsGone) {
  Drawing drawing(kFamily);
  auto *step = drawing.add<PhShaderParticleStepNode>();
  auto *particle = drawing.add<PhShaderParticleNode>();
  auto *edge = drawing.add<PhShaderSmoothstepNode>();
  drawing.wire(number(drawing, 1.499f), "out", edge, "from");
  drawing.wire(number(drawing, 1.501f), "out", edge, "to");
  drawing.wire(particle, "number", edge, "in");
  drawing.wire(edge, "out", step, "ends");
  show(drawing);
  set(still(6));
  const auto alive = at(0.5);
  ASSERT_EQ(alive.size(), 2u);
  EXPECT_EQ(alive[1].number, 1u);
}

// What is no number would stay with it, and in the grid be anywhere.
TEST_F(PhParticleGraphRender, WhatIsNoNumberLeavesItAsItWas) {
  Drawing drawing(kFamily);
  auto *none = drawing.add<PhShaderCodeNode>();
  none->setCode("float3 main() { return asfloat(0x7fc00000u); }");
  auto *endless = drawing.add<PhShaderCodeNode>();
  endless->setCode("float3 main() { return asfloat(0xff800000u); }");
  auto *step = drawing.add<PhShaderParticleStepNode>();
  auto *birth = drawing.add<PhShaderParticleBirthNode>();
  for (auto *port : birth->inputs())
    drawing.wire(none, "out", birth, port->name().c_str());
  for (auto *port : step->inputs())
    if (port->name() != "ends")
      drawing.wire(port->name() == "force" ? none : endless, "out", step,
                   port->name().c_str());
  show(drawing);
  auto settings = still(3);
  settings.gravity = PhVector3f(0.0f, -1.0f, 0.0f);
  set(settings);
  const auto graphed = at(1.0);
  particles->setGraph({});
  EXPECT_TRUE(same(graphed, at(1.0)));
}

TEST_F(PhParticleGraphRender, WhatItIsGivenIsTheAssets) {
  Drawing drawing(kFamily);
  auto *step = drawing.add<PhShaderParticleStepNode>();
  auto *speed = number(drawing, 1.0f);
  speed->setParameter("speed");
  auto *texture = drawing.add<PhShaderTextureNode>();
  texture->setTexture("paint");
  drawing.wire(speed, "out", step, "velocity");
  drawing.wire(texture, "color", step, "color");
  show(drawing);
  set(still(1));
  EXPECT_EQ(at(1.0)[0].velocity[0], 1.0f);
  EXPECT_NEAR(half(now()[0].color[1]), 1.0f, 1e-3f);

  // Held still, a value changed is seen at once.
  particles->setGraphValue("speed", PhVariant(3.0));
  EXPECT_EQ(now()[0].velocity[0], 3.0f);
  EXPECT_NEAR(now()[0].position[0], 3.0f, 0.1f);

  PhImage image(1, 1, PhPixelFormat::RGBA8);
  const uint8_t texel[4] = {51, 102, 0, 255};
  std::memcpy(image.data(), texel, sizeof(texel));
  auto paint = std::make_shared<PhImageTextureResource>();
  paint->setImage(std::make_shared<PhImage>(std::move(image)));
  particles->setGraphTexture("paint", paint);
  EXPECT_NEAR(half(now()[0].color[1]), 1.0f, 1e-3f); // not there yet
  paint->prepareGpuResources();
  EXPECT_NEAR(half(now()[0].color[0]), 0.2f, 2e-3f);
  EXPECT_NEAR(half(now()[0].color[0] >> 16), 0.4f, 2e-3f);
  EXPECT_NEAR(half(now()[0].color[1]), 0.0f, 2e-3f);
}

// The textures of a graph come before all else that is bound.
TEST_F(PhParticleGraphRender, HasItsSayWhateverTheyAreBornOn) {
  Drawing drawing(kFamily);
  auto *particle = drawing.add<PhShaderParticleNode>();
  auto *step = drawing.add<PhShaderParticleStepNode>();
  auto *birth = drawing.add<PhShaderParticleBirthNode>();
  auto *first = drawing.add<PhShaderTextureNode>();
  auto *second = drawing.add<PhShaderTextureNode>();
  second->setTexture("other");
  auto *lifted = drawing.add<PhShaderMathNode>();
  lifted->setOperation(PhShaderMathNode::Operation::Add);
  drawing.wire(particle, "position", lifted, "a");
  drawing.wire(vector(drawing, {0.0f, 100.0f, 0.0f}), "out", lifted, "b");
  drawing.wire(lifted, "out", birth, "position");
  drawing.wire(first, "r", step, "size");
  drawing.wire(second, "color", step, "color");
  show(drawing);

  PhScene3d scene;
  auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Emits"));
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(particles));
  node->addComponent(emitter);

  auto *mesh = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Mesh"));
  auto component = std::make_shared<PhMeshComponent3d>();
  component->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f))));
  mesh->addComponent(component);

  auto *cloud = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Cloud"));
  auto points = std::make_shared<PhPointCloudResource>();
  PhPointCloud three;
  three.setPoints(
      {{{1.0f, 0.0f, 0.0f}, PhColor(1.0f, 0.0f, 0.0f, 1.0f), 0.0f},
       {{1.0f, 0.0f, 1.0f}, PhColor(0.0f, 1.0f, 0.0f, 1.0f), 0.0f},
       {{0.0f, 0.0f, 1.0f}, PhColor(0.0f, 0.0f, 1.0f, 1.0f), 0.0f}});
  points->setPointCloud(std::move(three));
  auto shown = std::make_shared<PhPointCloudRendererComponent3d>();
  shown->setPointCloud(PhRef<PhPointCloudResource>(points));
  cloud->addComponent(shown);

  auto picture = std::make_shared<PhImageTextureResource>();
  auto image = std::make_shared<PhImage>(2, 2, PhPixelFormat::RGBA8);
  std::memset(image->data(), 255, 16);
  picture->setImage(image);
  picture->prepareGpuResources();

  set(still(500));
  for (int source = 0; source < 4; ++source) {
    emitter->setSource(source == 1   ? PhRef<PhNode3d>(mesh)
                       : source == 2 ? PhRef<PhNode3d>(cloud)
                                     : PhRef<PhNode3d>());
    emitter->setSourceTexture(source == 3 ? PhRef<PhTextureResource>(picture)
                                          : PhRef<PhTextureResource>());
    emitter->seek(0.5);
    scene.updateContent();
    const auto alive = emitter->system().read();
    ASSERT_EQ(alive.size(), 500u) << source;
    float widest = 0.0f;
    for (const Particle &p : alive) {
      ASSERT_NEAR(p.position[1], 100.0f, 0.51f) << source;
      ASSERT_EQ(p.size, 1.0f) << source;
      ASSERT_NEAR(half(p.color[0]), 1.0f, 1e-3f) << source;
      widest = std::max(widest, std::abs(p.position[0]));
    }
    EXPECT_GT(widest + (source == 0 ? 1.0f : 0.0f), 0.4f) << source;
  }
}

// Those born of others too, on the GPU, begin as the graph says.
TEST_F(PhParticleGraphRender, HasItsSayAboutThoseBornOfOthers) {
  Drawing drawing(kFamily);
  auto *particle = drawing.add<PhShaderParticleNode>();
  auto *birth = drawing.add<PhShaderParticleBirthNode>();
  auto *lifted = drawing.add<PhShaderMathNode>();
  lifted->setOperation(PhShaderMathNode::Operation::Add);
  drawing.wire(particle, "position", lifted, "a");
  drawing.wire(vector(drawing, {0.0f, 100.0f, 0.0f}), "out", lifted, "b");
  drawing.wire(lifted, "out", birth, "position");
  drawing.wire(number(drawing, 0.25f), "out", birth, "size");
  show(drawing);

  PhScene3d scene;
  const auto add = [&](std::shared_ptr<PhParticleResource> asset) {
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("One"));
    auto emitter = std::make_shared<PhParticleComponent3d>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    emitter->setLoop(false);
    node->addComponent(emitter);
    return emitter;
  };
  auto others = std::make_shared<PhParticleResource>();
  auto brief = still(20);
  brief.lifetime = PhVector2f(0.5f, 0.5f);
  others->setSettings(brief);
  auto first = add(others);
  set(still(3));
  auto second = add(particles);
  second->setSource(PhRef<PhNode3d>(first->node()));
  second->setSourceEvent(PhParticleEvent::Death);
  scene.load();
  first->seek(1.0);
  do
    scene.updateContent();
  while (first->system().isBehind());
  const auto alive = second->system().read();
  ASSERT_EQ(alive.size(), 60u) << first->system().read().size() << " others, "
                               << second->status().message;
  for (const Particle &p : alive) {
    // Once, not at every step.
    ASSERT_NEAR(p.position[1], 100.0f, 1e-3f);
    ASSERT_EQ(p.size, 0.25f);
  }
}

// An exported project: the shaders, and nothing that makes them.
TEST_F(PhParticleGraphRender, MovesThemWithoutTheCompiler) {
  Drawing drawing(kFamily);
  swirls(drawing);
  show(drawing);
  set(busy());
  const auto before = at(1.0);
  const std::string file =
      PhFilePath::toUtf8(project.path / "Swirls.particlegraph");
  ASSERT_TRUE(graph->saveSource(file));

  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove(PhShaderGraphCompiler::kKind, "shadercross");
  auto shipped = std::make_shared<PhParticleGraphResource>();
  shipped->loadSource(file);
  shipped->setId(graph->id()); // as the asset server names it afterwards
  shipped->load();
  EXPECT_TRUE(shipped->waitBuilt(60s));
  EXPECT_EQ(shipped->status().severity, PhSeverity::Ok)
      << shipped->status().message;
  particles->setGraph(PhRef<PhParticleGraphResource>(shipped));
  EXPECT_TRUE(same(before, at(1.0)));
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
}

TEST_F(PhParticleGraphRender, OneThatDoesNotCompileIsSaidAndTheLastGoesOn) {
  Drawing drawing(kFamily);
  auto *step = drawing.add<PhShaderParticleStepNode>();
  drawing.wire(vector(drawing, {1.0f, 0.0f, 0.0f}), "out", step, "velocity");
  show(drawing);
  set(still(1));
  EXPECT_NEAR(at(1.0)[0].position[0], 1.0f, 1e-4f);
  drawing.add<PhShaderParticleStepNode>();
  graph->setModel(drawing.model());
  ASSERT_TRUE(graph->waitBuilt(60s));
  EXPECT_NEAR(at(1.0)[0].position[0], 1.0f, 1e-4f);
  EXPECT_EQ(playback.diagnostic().severity, PhSeverity::Warning);
  EXPECT_NE(playback.diagnostic().message.find("There is another"),
            std::string::npos)
      << playback.diagnostic().message;
}

TEST_F(PhParticleGraphRender, ANewOneCarriesThemInSwirls) {
  const std::string file =
      PhFilePath::toUtf8(project.path / "New.particlegraph");
  {
    // The nodes are registered in this program, which has no plugin.
    std::ofstream out(PhFilePath::fromUtf8(file), std::ios::binary);
    out << PhParticleGraphResource::newFile({});
  }
  graph->loadSource(file);
  graph->load();
  ASSERT_TRUE(graph->waitBuilt(60s));
  ASSERT_EQ(graph->status().severity, PhSeverity::Ok)
      << graph->status().message;
  auto settings = still(200);
  settings.shape = PhParticleShape::Sphere;
  set(settings);
  const auto from = at(0.0), to = at(2.0);
  ASSERT_EQ(to.size(), 200u);
  float moved = 0.0f, up = 0.0f;
  particles->setGraph({});
  const auto rest = at(2.0);
  for (size_t i = 0; i < to.size(); ++i) {
    const PhVector3f way(to[i].position[0] - rest[i].position[0],
                         to[i].position[1] - rest[i].position[1],
                         to[i].position[2] - rest[i].position[2]);
    moved += way.norm() / 200.0f;
    up += way.y() / 200.0f;
  }
  EXPECT_GT(moved, 0.1f);
  // This way and that, not all of them one way.
  EXPECT_LT(std::abs(up), moved);
}

} // namespace

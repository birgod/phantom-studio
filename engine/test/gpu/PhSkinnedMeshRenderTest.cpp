#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshModifierComponents3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMorphTargetsComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhSkinComponent3d.hpp>
#include <scene/3d/components/physics/PhDeformableComponent3d.hpp>

#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// What a skin bends is what is drawn: the scene deforms the mesh in its content
// phase, uploads it there, and every draw reads the deformed copy. And a node
// that mirrors (a negative scale) still shows its faces.
namespace {

class PhSkinnedMeshRender : public ::testing::Test {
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

bool PhSkinnedMeshRender::_engineReady = false;

// A unit square on the ground, facing up (wound out), every vertex held by
// joint 0 when `skinned`.
std::shared_ptr<PhMesh3dResource> square(bool skinned) {
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  const PhVector3f up(0.0f, 1.0f, 0.0f);
  std::vector<PhMesh3d::Vertex> vertices = {
      {PhVector3f(-0.5f, 0, -0.5f), up, white, PhVector2f::Zero()},
      {PhVector3f(-0.5f, 0, 0.5f), up, white, PhVector2f::Zero()},
      {PhVector3f(0.5f, 0, -0.5f), up, white, PhVector2f::Zero()},
      {PhVector3f(0.5f, 0, 0.5f), up, white, PhVector2f::Zero()},
  };
  const uint32_t indices[] = {0, 1, 2, 1, 3, 2};
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof(indices)),
      6);
  if (skinned)
    mesh->setInfluences(std::vector<PhMesh3d::Influence>(4));
  auto resource = std::make_shared<PhMesh3dResource>(std::move(mesh));
  return resource;
}

std::shared_ptr<PhUnlitMaterial3dResource> green(bool doubleSided) {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  material->setDoubleSided(doubleSided);
  return material;
}

struct SceneFixture {
  PhScene3d scene;

  SceneFixture() {
    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 6.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  }

  PhNode3d *drawn(PhNode3d *parent, const std::string &name,
                  std::shared_ptr<PhMesh3dResource> mesh, bool doubleSided) {
    auto *node = parent->createChild(name);
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, green(doubleSided));
    node->addComponent(std::move(renderer));
    return node;
  }
};

// Where the green is in the picture: how many pixels, and their mean column.
struct Green {
  int count = 0;
  float column = 0.0f;
};

bool render(PhScene3d &scene, Green &out) {
  // What the runtime does each step before drawing: content, then skins --
  // under the render lock, as the runtime holds it.
  {
    std::lock_guard lock(PhGpuServer::renderMutex());
    scene.updateContent();
  }
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene) || !renderer.image())
    return false;
  const PhImage &image = *renderer.image();
  float columns = 0.0f;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const PhColor c = image.getPixel(x, y);
      if (c.g > 0.5f && c.r < 0.2f && c.b < 0.2f) {
        ++out.count;
        columns += static_cast<float>(x);
      }
    }
  out.column = out.count ? columns / static_cast<float>(out.count) : 0.0f;
  return true;
}

} // namespace

TEST_F(PhSkinnedMeshRender, WhatTheBonesBendIsWhatIsDrawn) {
  SceneFixture fixture;
  auto *model = fixture.scene.rootNode()->createChild("Model");
  auto *bone = model->createChild("Bone");
  auto *meshNode = fixture.drawn(model, "Mesh", square(true), true);
  auto skin = std::make_shared<PhSkin3dResource>();
  skin->setJoints({{"Bone", PhMatrix4f::Identity()}});
  auto skinComponent = std::make_shared<PhSkinComponent3d>();
  skinComponent->setSkin(PhRef<PhSkin3dResource>(skin));
  skinComponent->setSkeleton(PhRef<PhNode3d>(model));
  meshNode->addComponent(skinComponent);

  Green before;
  if (!render(fixture.scene, before))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(before.count, 20);

  // The bone two units along X: the square goes with it, though its node
  // never moved.
  bone->transform().setPosition({2.0f, 0.0f, 0.0f});
  Green after;
  ASSERT_TRUE(render(fixture.scene, after));
  ASSERT_GT(after.count, 20) << skinComponent->status().message;
  EXPECT_GT(std::abs(after.column - before.column), 5.0f)
      << "before " << before.column << ", after " << after.column;
  EXPECT_NEAR(after.count, before.count, before.count / 4);
}

// What the GPU has of a mesh, against what the CPU makes of it.
void expectOnGpu(const PhMesh3dResource &drawn, const PhMesh3d &wanted) {
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(drawn.vertexBuffer()->read(bytes));
  ASSERT_EQ(bytes.size(), wanted.vertexData().size());
  std::vector<PhMesh3d::Vertex> there(wanted.vertexCount());
  std::memcpy(there.data(), bytes.data(), bytes.size());
  for (uint32_t i = 0; i < wanted.vertexCount(); ++i)
    for (int k = 0; k < 3; ++k)
      ASSERT_NEAR(there[i].position[k], wanted.vertices()[i].position[k], 1e-4f)
          << "vertex " << i;
}

// They are found once: whatever makes another node the one that is meant has
// them found again.
TEST_F(PhSkinnedMeshRender, TheJointsAreThoseTheTreeHasNow) {
  PhScene3d scene;
  auto *model = scene.rootNode()->createChild("Model");
  const auto bone = [&](PhNode3d &under, const std::string &name, float x) {
    PhNode3d *node = under.createChild(name);
    node->transform().setPosition({x, 0.0f, 0.0f});
    return node;
  };
  PhNode3d *one = bone(*model, "Bone", 1.0f);
  PhNode3d *two = bone(*model, "Other", 2.0f);
  auto *on = model->createChild("Mesh");
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(square(true)));
  on->addComponent(mesh);
  auto joints = std::make_shared<PhSkin3dResource>();
  joints->setJoints({{"Bone", PhMatrix4f::Identity()}});
  auto skin = std::make_shared<PhSkinComponent3d>();
  skin->setSkin(PhRef<PhSkin3dResource>(joints));
  skin->setSkeleton(PhRef<PhNode3d>(model));
  on->addComponent(skin);
  // Where the joint is that it goes by; below zero when there is none.
  const auto at = [&] {
    std::lock_guard lock(PhGpuServer::renderMutex());
    scene.updateContent();
    const PhMesh3dResource *bent = skin->skinnedMesh();
    return bent ? bent->mesh()->vertices()[0].position.x() + 0.5f : -1.0f;
  };
  EXPECT_FLOAT_EQ(at(), 1.0f);
  one->transform().setPosition({1.5f, 0.0f, 0.0f});
  EXPECT_FLOAT_EQ(at(), 1.5f);

  one->setName("Gone");
  EXPECT_FLOAT_EQ(at(), -1.0f);
  EXPECT_NE(skin->status().message.find("Bone"), std::string::npos);
  two->setName("Bone");
  EXPECT_FLOAT_EQ(at(), 2.0f);
  one->setName("Bone"); // comes first
  EXPECT_FLOAT_EQ(at(), 1.5f);
  model->takeChild(one);
  EXPECT_FLOAT_EQ(at(), 2.0f);

  PhNode3d *three = bone(*two, "Tip", 1.0f);
  joints->setJoints({{"Bone/Tip", PhMatrix4f::Identity()}});
  EXPECT_FLOAT_EQ(at(), 3.0f);
  two->takeChild(three);
  EXPECT_FLOAT_EQ(at(), -1.0f);
  joints->setJoints({{"Bone", PhMatrix4f::Identity()}});
  EXPECT_FLOAT_EQ(at(), 2.0f);

  PhNode3d *another = scene.rootNode()->createChild("Another");
  bone(*another, "Bone", 4.0f);
  skin->setSkeleton(PhRef<PhNode3d>(another));
  EXPECT_FLOAT_EQ(at(), 4.0f);
}

// They are all sent together, and each goes by its own joints; with a blend
// shape under it, by where that has it now.
TEST_F(PhSkinnedMeshRender, EachIsBentByItsOwnBones) {
  SceneFixture fixture;
  struct Figure {
    PhNode3d *bone = nullptr;
    std::shared_ptr<PhSkinComponent3d> skin;
    std::shared_ptr<PhMorphTargetsComponent3d> shapes;
  };
  std::vector<Figure> figures;
  for (int i = 0; i < 3; ++i) {
    auto *model =
        fixture.scene.rootNode()->createChild("Model" + std::to_string(i));
    Figure figure;
    figure.bone = model->createChild("Bone");
    auto mesh = square(true);
    PhMesh3d::MorphTarget up;
    up.name = "Up";
    up.positions.assign(4, PhVector3f(0.0f, 1.0f, 0.0f));
    mesh->mesh()->setMorphTargets({up});
    auto *on = fixture.drawn(model, "Mesh", mesh, true);
    figure.shapes = std::make_shared<PhMorphTargetsComponent3d>();
    on->addComponent(figure.shapes);
    auto skin = std::make_shared<PhSkin3dResource>();
    skin->setJoints({{"Bone", PhMatrix4f::Identity()}});
    figure.skin = std::make_shared<PhSkinComponent3d>();
    figure.skin->setSkin(PhRef<PhSkin3dResource>(skin));
    figure.skin->setSkeleton(PhRef<PhNode3d>(model));
    on->addComponent(figure.skin);
    figures.push_back(figure);
  }
  const auto step = [&](float t) {
    for (size_t i = 0; i < figures.size(); ++i) {
      figures[i].bone->transform().setPosition({t * float(i + 1), t, 0.0f});
      figures[i].shapes->setWeight("Up", 0.1 * t * double(i));
    }
    std::lock_guard lock(PhGpuServer::renderMutex());
    fixture.scene.updateContent();
  };
  step(1.0f);
  if (!figures[0].skin->gpuSkinnedMesh())
    GTEST_SKIP() << "nothing bends on the GPU here";
  std::vector<PhGpuBuffer *> buffers;
  for (const Figure &figure : figures)
    buffers.push_back(figure.skin->gpuSkinnedMesh()->vertexBuffer());
  for (const float t : {1.0f, 2.0f, 3.0f}) {
    step(t);
    for (size_t i = 0; i < figures.size(); ++i) {
      const PhMesh3dResource *drawn = figures[i].skin->gpuSkinnedMesh();
      ASSERT_NE(drawn, nullptr);
      // The one it had, however the shape moves.
      EXPECT_EQ(drawn->vertexBuffer(), buffers[i]);
      const auto wanted = figures[i].skin->skinnedMesh()->mesh();
      ASSERT_NEAR(wanted->vertices()[0].position.x(), t * float(i + 1) - 0.5f,
                  1e-4f);
      ASSERT_NEAR(wanted->vertices()[0].position.y(), t + 0.1f * t * float(i),
                  1e-4f);
      expectOnGpu(*drawn, *wanted);
    }
  }
}

// Without a skin the blend shapes are what is drawn: only the vertices are
// sent again.
TEST_F(PhSkinnedMeshRender, ABlendShapeKeepsItsBuffers) {
  SceneFixture fixture;
  auto mesh = square(false);
  PhMesh3d::MorphTarget up;
  up.name = "Up";
  up.positions.assign(4, PhVector3f(0.0f, 1.0f, 0.0f));
  mesh->mesh()->setMorphTargets({up});
  auto *on = fixture.drawn(fixture.scene.rootNode(), "Mesh", mesh, true);
  auto shapes = std::make_shared<PhMorphTargetsComponent3d>();
  on->addComponent(shapes);
  const auto step = [&](double weight) {
    shapes->setWeight("Up", weight);
    std::lock_guard lock(PhGpuServer::renderMutex());
    fixture.scene.updateContent();
  };
  step(0.5);
  const PhMesh3dResource *drawn = shapes->morphedMesh();
  ASSERT_NE(drawn, nullptr);
  if (!drawn->vertexBuffer())
    GTEST_SKIP() << "no GPU";
  PhGpuBuffer *const vertices = drawn->vertexBuffer();
  PhGpuBuffer *const indices = drawn->indexBuffer();
  for (const double weight : {0.25, 1.0, 0.75}) {
    const uint64_t version = drawn->version();
    step(weight);
    EXPECT_EQ(drawn->vertexBuffer(), vertices);
    EXPECT_EQ(drawn->indexBuffer(), indices);
    EXPECT_NE(drawn->version(), version);
    EXPECT_NEAR(drawn->mesh()->vertices()[0].position.y(), weight, 1e-5);
    expectOnGpu(*drawn, *drawn->mesh());
  }
  // As it rests, and moved again.
  step(0.0);
  EXPECT_EQ(shapes->morphedMesh(), nullptr);
  step(0.5);
  ASSERT_EQ(shapes->morphedMesh(), drawn);
  expectOnGpu(*drawn, *drawn->mesh());

  // Another mesh, though it has as many triangles.
  auto other = square(false);
  auto turned = std::make_shared<PhMesh3d>(*other->mesh());
  const uint32_t others[] = {2, 1, 0, 2, 3, 1};
  turned->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(others), sizeof(others)),
      6);
  turned->setMorphTargets({up});
  mesh->setMesh(turned);
  step(0.5);
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(shapes->morphedMesh()->indexBuffer()->read(bytes));
  ASSERT_EQ(bytes.size(), sizeof(others));
  EXPECT_EQ(std::memcmp(bytes.data(), others, sizeof(others)), 0);
}

// What physics makes of soft bodies is sent once a frame, all together, into
// the buffers they have.
TEST_F(PhSkinnedMeshRender, SoftBodiesKeepTheirBuffers) {
  SceneFixture fixture;
  std::vector<std::shared_ptr<PhDeformableComponent3d>> cloths;
  for (int i = 0; i < 3; ++i) {
    auto *on = fixture.drawn(fixture.scene.rootNode(),
                             "Cloth" + std::to_string(i), square(false), true);
    auto cloth = std::make_shared<PhDeformableComponent3d>();
    cloth->setVertices({{-0.5f, 0, -0.5f},
                        {-0.5f, 0, 0.5f},
                        {0.5f, 0, -0.5f},
                        {0.5f, 0, 0.5f}});
    cloth->setElements({0, 1, 2, 1, 3, 2});
    on->addComponent(cloth);
    cloths.push_back(cloth);
  }
  Green before;
  if (!render(fixture.scene, before))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(before.count, 20);
  std::vector<PhGpuBuffer *> buffers;
  for (const auto &cloth : cloths)
    buffers.push_back(cloth->deformedMesh()->vertexBuffer());

  const auto move = [&](float x) {
    for (size_t i = 0; i < cloths.size(); ++i) {
      const float y = 0.1f * static_cast<float>(i);
      cloths[i]->applyWorldVertices(
          {{x, y, -0.5f}, {x, y, 0.5f}, {x + 1, y, -0.5f}, {x + 1, y, 0.5f}});
    }
  };
  for (const float x : {0.5f, 1.0f, 1.5f}) {
    // More than one step of physics to a frame, and one is asked in between.
    move(x - 3.0f);
    EXPECT_NEAR(cloths[0]->deformedMesh()->localBounds().min.x(), x - 3.0f,
                1e-5f);
    move(x);
    Green after;
    ASSERT_TRUE(render(fixture.scene, after));
    EXPECT_GT(std::abs(after.column - before.column), 5.0f * x);
    for (size_t i = 0; i < cloths.size(); ++i) {
      const PhMesh3dResource *drawn = cloths[i]->deformedMesh();
      EXPECT_EQ(drawn->vertexBuffer(), buffers[i]);
      EXPECT_NEAR(drawn->localBounds().min.x(), x, 1e-5f);
      expectOnGpu(*drawn, *drawn->mesh());
    }
  }
  // Whoever draws it before the content is updated has it where it is, too.
  move(-1.0f);
  {
    std::lock_guard lock(PhGpuServer::renderMutex());
    const PhMesh3dResource *drawn =
        cloths[1]->node()->getComponent<PhMeshComponent3d>()->renderMesh();
    ASSERT_EQ(drawn, cloths[1]->deformedMesh());
    expectOnGpu(*drawn, *drawn->mesh());
  }

  // What modifiers make of it is drawn from where it is now.
  auto subdivide = std::make_shared<PhMeshSubdivideComponent3d>();
  subdivide->setRound(false);
  cloths[0]->node()->addComponent(subdivide);
  move(2.0f);
  Green made;
  ASSERT_TRUE(render(fixture.scene, made));
  const PhMesh3dResource *drawn =
      cloths[0]->node()->getComponent<PhMeshComponent3d>()->renderMesh();
  EXPECT_NE(drawn, cloths[0]->deformedMesh());
  EXPECT_NEAR(drawn->localBounds().min.x(), 2.0f, 1e-5f);
}

// The vertices the bones bend are on the GPU alone: so are the particles they
// give off.
TEST_F(PhSkinnedMeshRender, ParticlesComeFromWhereTheBonesBendIt) {
  SceneFixture fixture;
  auto *model = fixture.scene.rootNode()->createChild("Model");
  auto *bone = model->createChild("Bone");
  auto *meshNode = fixture.drawn(model, "Mesh", square(true), true);
  auto skin = std::make_shared<PhSkin3dResource>();
  skin->setJoints({{"Bone", PhMatrix4f::Identity()}});
  auto skinComponent = std::make_shared<PhSkinComponent3d>();
  skinComponent->setSkin(PhRef<PhSkin3dResource>(skin));
  skinComponent->setSkeleton(PhRef<PhNode3d>(model));
  meshNode->addComponent(skinComponent);
  bone->transform().setPosition({20.0f, 3.0f, 0.0f});

  PhParticleSettings settings;
  settings.rate = 0.0f;
  settings.burst = 500;
  settings.lifetime = PhVector2f(100.0f, 100.0f);
  settings.speed = PhVector2f(0.0f, 0.0f);
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(settings);
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(asset));
  emitter->setSource(PhRef<PhNode3d>(meshNode));
  fixture.scene.rootNode()->createChild("Emitter")->addComponent(emitter);
  for (const bool gpu : {true, false}) {
    skinComponent->setGpu(gpu);
    emitter->stop();
    emitter->seek(0.1);
    {
      std::lock_guard lock(PhGpuServer::renderMutex());
      fixture.scene.updateContent();
    }
    if (gpu && !skinComponent->gpuSkinnedMesh())
      continue;
    const auto alive = emitter->system().read();
    ASSERT_EQ(alive.size(), 500u) << emitter->status().message;
    for (const auto &p : alive) {
      ASSERT_NEAR(p.position[0], 20.0f, 2.0f) << gpu;
      ASSERT_NEAR(p.position[1], 3.0f, 1e-3f) << gpu;
    }
  }
}

// What the modifiers make of it is drawn, from where the bones have it.
TEST_F(PhSkinnedMeshRender, ModifiersWorkOnWhatTheBonesBend) {
  SceneFixture fixture;
  auto *model = fixture.scene.rootNode()->createChild("Model");
  auto *bone = model->createChild("Bone");
  auto *meshNode = fixture.drawn(model, "Mesh", square(true), true);
  // Listed before the skin, and still after it.
  auto subdivide = std::make_shared<PhMeshSubdivideComponent3d>();
  subdivide->setRound(false);
  meshNode->addComponent(subdivide);
  auto skin = std::make_shared<PhSkin3dResource>();
  skin->setJoints({{"Bone", PhMatrix4f::Identity()}});
  auto skinComponent = std::make_shared<PhSkinComponent3d>();
  skinComponent->setSkin(PhRef<PhSkin3dResource>(skin));
  skinComponent->setSkeleton(PhRef<PhNode3d>(model));
  meshNode->addComponent(skinComponent);
  Green before;
  if (!render(fixture.scene, before))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(before.count, 20);
  bone->transform().setPosition({2.0f, 0.0f, 0.0f});
  Green after;
  ASSERT_TRUE(render(fixture.scene, after));
  EXPECT_GT(std::abs(after.column - before.column), 5.0f);
  EXPECT_NEAR(after.count, before.count, before.count / 4);
  EXPECT_EQ(
      meshNode->getComponent<PhMeshComponent3d>()->renderMesh()->indexCount(),
      6u * 16);
}

// Though the node has no mesh of its own.
TEST_F(PhSkinnedMeshRender, ParticlesComeFromMetaballs) {
  SceneFixture fixture;
  auto *balls = fixture.scene.rootNode()->createChild("Balls");
  balls->createNodeComponent("MetaballsComponent3d");
  balls->createChild("Ball")->transform().setPosition({4.0f, 0.0f, 0.0f});
  PhParticleSettings settings;
  settings.rate = 0.0f;
  settings.burst = 200;
  settings.lifetime = PhVector2f(100.0f, 100.0f);
  settings.speed = PhVector2f(0.0f, 0.0f);
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(settings);
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(asset));
  emitter->setSource(PhRef<PhNode3d>(balls));
  fixture.scene.rootNode()->createChild("Emitter")->addComponent(emitter);
  emitter->seek(0.1);
  {
    std::lock_guard lock(PhGpuServer::renderMutex());
    fixture.scene.updateContent();
  }
  const auto alive = emitter->system().read();
  ASSERT_EQ(alive.size(), 200u) << emitter->status().message;
  for (const auto &p : alive)
    ASSERT_NEAR(std::hypot(p.position[0] - 4.0f, p.position[1], p.position[2]),
                0.5f, 0.01f);
}

TEST_F(PhSkinnedMeshRender, AMirroredNodeShowsItsFaces) {
  SceneFixture fixture;
  auto *upright =
      fixture.drawn(fixture.scene.rootNode(), "Upright", square(false), false);
  upright->transform().setPosition({-1.5f, 0.0f, 0.0f});
  auto *mirrored =
      fixture.drawn(fixture.scene.rootNode(), "Mirrored", square(false), false);
  mirrored->transform().setPosition({1.5f, 0.0f, 0.0f});
  mirrored->transform().setScale(PhVector3f(-1.0f, 1.0f, 1.0f));

  Green both;
  if (!render(fixture.scene, both))
    GTEST_SKIP() << "offscreen render unavailable";
  // Turned over, its faces would be culled and only one square would show.
  upright->setActive(false);
  Green alone;
  ASSERT_TRUE(render(fixture.scene, alone));
  EXPECT_GT(alone.count, 20) << "the mirrored square was culled";
  EXPECT_NEAR(both.count, 2 * alone.count, alone.count / 4);
}

namespace {

// A strip along X, two units long, its middle held half by each of two joints
// (the second at the middle), the rest by one.
std::shared_ptr<PhMesh3dResource> strip() {
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  const PhVector3f up(0.0f, 1.0f, 0.0f);
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<PhMesh3d::Influence> influences;
  for (int i = 0; i <= 4; ++i) {
    const float x = -1.0f + 0.5f * static_cast<float>(i);
    for (float z : {-0.3f, 0.3f}) {
      vertices.push_back({PhVector3f(x, 0, z), up, white, PhVector2f::Zero()});
      PhMesh3d::Influence influence;
      influence.joints = {0, 1, 0, 0};
      const float second = i < 2 ? 0.0f : i == 2 ? 0.5f : 1.0f;
      influence.weights = PhVector4f(1.0f - second, second, 0, 0);
      influences.push_back(influence);
    }
  }
  std::vector<uint32_t> indices;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t a = 2 * i, b = a + 1, c = a + 2, d = a + 3;
    indices.insert(indices.end(), {a, b, c, b, d, c});
  }
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  mesh->setInfluences(std::move(influences));
  return std::make_shared<PhMesh3dResource>(std::move(mesh));
}

// Which pixels are green, row by row; empty when nothing was drawn.
std::vector<bool> picture(PhScene3d &scene) {
  {
    std::lock_guard lock(PhGpuServer::renderMutex());
    scene.updateContent();
  }
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene) || !renderer.image())
    return {};
  const PhImage &image = *renderer.image();
  std::vector<bool> green;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x)
      green.push_back(image.getPixel(x, y).g > 0.5f);
  return green;
}

} // namespace

// Bent on the GPU, the picture is the one the CPU's bend draws -- linear and
// dual quaternion, a joint turned and moved -- and what reads the mesh on the
// CPU still gets it bent.
TEST_F(PhSkinnedMeshRender, TheGpuBendsAsTheCpuDoes) {
  SceneFixture fixture;
  auto *model = fixture.scene.rootNode()->createChild("Model");
  auto *root = model->createChild("Root");
  auto *middle = root->createChild("Middle");
  auto *meshNode = fixture.drawn(model, "Mesh", strip(), true);
  auto skin = std::make_shared<PhSkin3dResource>();
  skin->setJoints({{"Root", PhMatrix4f::Identity()},
                   {"Root/Middle", PhMatrix4f::Identity()}});
  auto skinComponent = std::make_shared<PhSkinComponent3d>();
  PhSkinComponent3d *bend = skinComponent.get();
  bend->setSkin(PhRef<PhSkin3dResource>(skin));
  bend->setSkeleton(PhRef<PhNode3d>(model));
  meshNode->addComponent(skinComponent);
  auto *mesh = meshNode->getComponent<PhMeshComponent3d>();
  middle->transform().setRotation(PhQuaternionf(PhVector3f::UnitY(), 1.2f));
  middle->transform().setPosition({0.2f, 0.0f, 0.3f});

  for (PhSkinMethod method :
       {PhSkinMethod::Linear, PhSkinMethod::DualQuaternion}) {
    bend->setMethod(method);
    bend->setGpu(true);
    const auto onGpu = picture(fixture.scene);
    if (onGpu.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    if (!bend->gpuSkinnedMesh())
      GTEST_SKIP() << "no compute on this device: " << bend->status().message;
    EXPECT_EQ(mesh->renderMesh(), bend->gpuSkinnedMesh());
    // Read on the CPU, it is bent there.
    ASSERT_NE(mesh->drawnMesh(), nullptr);
    EXPECT_NE(mesh->drawnMesh(), bend->gpuSkinnedMesh());

    bend->setGpu(false);
    const auto onCpu = picture(fixture.scene);
    ASSERT_EQ(onCpu.size(), onGpu.size());
    EXPECT_EQ(bend->gpuSkinnedMesh(), nullptr);

    int green = 0, differ = 0;
    for (size_t i = 0; i < onCpu.size(); ++i) {
      green += onCpu[i];
      differ += onCpu[i] != onGpu[i];
    }
    EXPECT_GT(green, 50) << static_cast<int>(method);
    EXPECT_LE(differ, 2) << static_cast<int>(method) << ": " << differ
                         << " pixels differ of " << green;
  }
}

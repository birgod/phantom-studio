#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhPostProcessChain.hpp>
#include <render/PhViewPasses.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dPreview.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhAmbientOcclusionComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMotionBlurComponent3d.hpp>
#include <scene/3d/components/PhScreenReflectionsComponent3d.hpp>
#include <scene/3d/components/PhSolidComponent3d.hpp>
#include <scene/PhCameraFeed.hpp>
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderSolidNodes.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A solid in a scene, held against a mesh of the same shape there: the
// picture, its shadows and what it hides have to be the same.
namespace {

using namespace std::chrono_literals;

constexpr int kSize = 192;
constexpr float kRadius = 0.7f;
const PhColor kColor(0.7f, 0.4f, 0.2f, 1.0f);

struct Difference {
  float mean = 1000.0f;
  int far = -1; // pixels off by more than 12
};
Difference between(const PhImage &a, const PhImage &b) {
  if (!a.isValid() || !b.isValid())
    return {};
  Difference difference{0.0f, 0};
  const size_t pixels = size_t(a.width()) * a.height();
  for (size_t i = 0; i < pixels; ++i) {
    int worst = 0;
    for (int c = 0; c < 3; ++c)
      worst = std::max(
          worst, std::abs(int(a.data()[i * 4 + c]) - int(b.data()[i * 4 + c])));
    difference.mean += float(worst) / float(pixels);
    difference.far += worst > 12;
  }
  return difference;
}

class PhSolidRender : public ::testing::Test {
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
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhLightComponent3d> light;
  std::shared_ptr<PhGeometryGraphResource> graph;

  // A floor under a low sun, seen from above and the front.
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    scene.setAmbientLight(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
    auto *eye = add("Camera");
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    eye->transform().setPosition({0.5f, 3.0f, -4.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 0.3f, 0.0f));
    camera->setPerspective(50.0f, 0.1f, 100.0f);
    camera->setResolution({kSize, kSize});
    scene.setRuntimeCamera(camera.get());
    auto *sun = add("Sun");
    sun->transform().setPosition({4.0f, 3.0f, -1.0f});
    sun->transform().lookAt(PhVector3f::Zero());
    light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setCastShadows(true);
    sun->addComponent(light);
    show(PhPrimitiveMesh3d::makeBoxGeometry(12.0f, 0.1f, 12.0f))
        ->transform()
        .setPosition({0.0f, -0.05f, 0.0f});
    // As fine a shadow map whatever stands there.
    show(PhPrimitiveMesh3d::makeBoxGeometry(0.01f, 0.01f, 0.01f))
        ->transform()
        .setPosition({5.9f, 5.0f, 5.9f});
    graph = std::make_shared<PhGeometryGraphResource>();
  }

  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  PhNode3d *show(std::shared_ptr<PhMesh3d> mesh) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(kColor);
    material->setSpecularRoughness(0.5f);
    auto *node = add("Mesh");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(
        std::make_shared<PhMesh3dResource>(std::move(mesh))));
    node->addComponent(std::move(shape));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({std::move(material)});
    node->addComponent(std::move(renderer));
    return node;
  }
  PhNode3d *showSolid() {
    auto *node = add("Solid");
    auto solid = std::make_shared<PhSolidComponent3d>();
    solid->setGraph(PhRef<PhGeometryGraphResource>(graph));
    node->addComponent(std::move(solid));
    return node;
  }
  static PhSolidComponent3d &solidOf(PhNode3d *node) {
    return *node->getComponent<PhSolidComponent3d>();
  }

  void compile(const Drawing &drawing) {
    graph->setModel(drawing.model());
    ASSERT_TRUE(graph->waitBuilt(60s));
    ASSERT_TRUE(graph->issues().empty()) << text(graph->issues());
    ASSERT_TRUE(graph->program());
  }
  static PhShaderSolidOutputNode *outputOf(Drawing &drawing,
                                           PhShaderNode *shape) {
    auto *output = drawing.add<PhShaderSolidOutputNode>();
    output->setBaseColor(kColor);
    drawing.wire(shape, "distance", output, "distance");
    return output;
  }
  void compileBall() {
    Drawing drawing(PhGeometryGraphResource::kFamily);
    auto *ball = drawing.add<PhShaderSolidSphereNode>();
    ball->setRadius(kRadius);
    outputOf(drawing, ball);
    compile(drawing);
  }
  static std::shared_ptr<PhMesh3d> ball() {
    return PhPrimitiveMesh3d::makeSphereGeometry(kRadius, 128, 96);
  }

  PhImage picture() {
    PhScene3dRenderer view;
    view.setSize(kSize, kSize);
    view.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    view.postProcess().setToneMapping(PhToneMapping::None);
    if (!view.render(scene) || !view.image())
      return {};
    const PhImage &drawn = *view.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                size_t(drawn.width()) * drawn.height() * 4);
    return image;
  }

  // The graph against `mesh`, both put where `place` puts them.
  void expectAs(std::shared_ptr<PhMesh3d> mesh, const char *name,
                const std::function<void(PhNode3d &)> &place) {
    const PhImage empty = picture();
    auto *node = show(std::move(mesh));
    place(*node);
    const PhImage expected = picture();
    node->setActive(false);
    node = showSolid();
    place(*node);
    const PhImage drawn = picture();
    node->setActive(false);
    EXPECT_GT(between(empty, expected).far, 1000) << name;
    const auto off = between(expected, drawn);
    EXPECT_LT(off.mean, 1.0f) << name;
    EXPECT_LT(off.far, kSize * kSize / 250) << name;
  }
};

bool PhSolidRender::_engineReady = false;

void above(PhNode3d &node) { node.transform().setPosition({0.0f, 0.8f, 0.0f}); }

} // namespace

TEST_F(PhSolidRender, IsAsTheMeshShadowsAndAll) {
  compileBall();
  expectAs(ball(), "ball", above);
}

// A box turned and made longer one way: its faces, and their normals.
TEST_F(PhSolidRender, GoesWhereItsNodeDoes) {
  Drawing drawing(PhGeometryGraphResource::kFamily);
  auto *shape = drawing.add<PhShaderSolidBoxNode>();
  shape->setSize({1.0f, 0.6f, 0.8f});
  outputOf(drawing, shape);
  compile(drawing);
  const auto mesh = PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 0.6f, 0.8f);
  const auto placed = [](float mirrored) {
    return [mirrored](PhNode3d &node) {
      node.transform().setPosition({0.2f, 0.9f, 0.3f});
      node.transform().lookAt(PhVector3f(1.0f, 0.2f, -1.0f));
      node.transform().setScale({1.6f * mirrored, 1.0f, 0.7f});
    };
  };
  expectAs(mesh, "box", placed(1.0f));
  expectAs(mesh, "mirrored box", placed(-1.0f));
}

TEST_F(PhSolidRender, IsTheSameWithoutPerspective) {
  camera->setOrthographic(-2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 100.0f);
  compileBall();
  expectAs(ball(), "ball", above);
}

// A light's rays go apart from one place, unlike the sun's.
TEST_F(PhSolidRender, CastsTheShadowOfALamp) {
  light->setLightType(PhLightComponent3d::LightType::Spot);
  light->setRange(20.0f);
  light->setIntensity(200.0f);
  compileBall();
  expectAs(ball(), "ball", above);
}

// One that is large has soft shadows, on the solid itself too.
TEST_F(PhSolidRender, IsLitByAPanel) {
  light->setLightType(PhLightComponent3d::LightType::Rectangle);
  light->setAreaWidth(1.5f);
  light->setAreaHeight(1.5f);
  light->setRange(20.0f);
  light->setIntensity(60.0f);
  compileBall();
  auto *bar = show(PhPrimitiveMesh3d::makeBoxGeometry(0.2f, 0.2f, 3.0f));
  bar->transform().setPosition({1.5f, 1.8f, 0.0f});
  expectAs(ball(), "ball", above);
}

TEST_F(PhSolidRender, OccludesTheFloorItIsNear) {
  auto occlusion = std::make_shared<PhAmbientOcclusionComponent3d>();
  occlusion->setIntensity(2.0f);
  scene.rootNode()->addComponent(occlusion);
  scene.setAmbientLight(PhColor(0.9f, 0.9f, 0.9f, 1.0f));
  compileBall();
  expectAs(ball(), "ball", [](PhNode3d &node) {
    node.transform().setPosition({0.0f, 0.7f, 0.0f});
  });
}

// By depth and not by the order they are drawn in: a mesh half in it.
TEST_F(PhSolidRender, IsPartlyInWhatItMeets) {
  compileBall();
  auto *wall = show(PhPrimitiveMesh3d::makeBoxGeometry(3.0f, 0.5f, 0.2f));
  wall->transform().setPosition({0.0f, 0.9f, 0.0f});
  expectAs(ball(), "ball", above);
}

// The eye in the box, though not in the shape.
TEST_F(PhSolidRender, IsSeenFromInsideItsBox) {
  compileBall();
  auto *node = showSolid();
  above(*node);
  const PhImage outside = picture();
  solidOf(node).setSize({12.0f, 12.0f, 12.0f});
  const auto off = between(outside, picture());
  EXPECT_LT(off.mean, 0.5f);
  EXPECT_LT(off.far, kSize * kSize / 250);
}

TEST_F(PhSolidRender, ShowsNothingUntilThereIsAShader) {
  const PhImage empty = picture();
  auto *node = showSolid();
  above(*node);
  EXPECT_EQ(between(empty, picture()).far, 0);
  EXPECT_EQ(solidOf(node).depthSignature(), 0u);
  EXPECT_FALSE(solidOf(node).worldBounds().isValid());
  compileBall();
  EXPECT_TRUE(solidOf(node).hasLiveContent()) << "nobody would draw it";
  EXPECT_GT(between(empty, picture()).far, 1000);
}

// What is drawn once for many frames has to hear of all that changes it.
TEST_F(PhSolidRender, ItsShadowIsDrawnAgainWhenItChanges) {
  Drawing drawing(PhGeometryGraphResource::kFamily);
  auto *radius = drawing.add<PhShaderFloatNode>();
  radius->setParameter("radius");
  radius->setValue(0.3f);
  auto *shape = drawing.add<PhShaderSolidSphereNode>();
  drawing.wire(radius, "out", shape, "radius");
  outputOf(drawing, shape);
  compile(drawing);
  auto *node = showSolid();
  above(*node);
  auto &solid = solidOf(node);
  uint64_t before = solid.depthSignature();
  EXPECT_NE(before, 0u);
  EXPECT_EQ(solid.depthSignature(), before);
  scene.advanceContent(1.0);
  EXPECT_EQ(solid.depthSignature(), before) << "it does not read the clock";
  const auto changes = [&](const std::function<void()> &change) {
    change();
    const uint64_t after = solid.depthSignature();
    const bool changed = after != before;
    before = after;
    return changed;
  };
  EXPECT_TRUE(changes([&] { solid.setValue("radius", PhVariant(0.7)); }));
  EXPECT_TRUE(changes([&] { solid.setSize({1.0f, 1.0f, 1.0f}); }));
  EXPECT_TRUE(
      changes([&] { node->transform().setPosition({0.0f, 1.0f, 0.0f}); }));
  EXPECT_TRUE(changes([&] { compileBall(); }));
  solid.setCastShadows(false);
  EXPECT_EQ(solid.depthSignature(), 0u);
}

// In the middle of its asset's picture, with nothing round it.
TEST_F(PhSolidRender, HasAPreview) {
  compileBall();
  PhScene3dPreview preview;
  ASSERT_TRUE(preview.openSolid(graph));
  const auto image = preview.render(64);
  ASSERT_TRUE(image && image->isValid());
  const auto alphaAt = [&](int x, int y) {
    return image->data()[(size_t(y) * image->width() + x) * 4 + 3];
  };
  EXPECT_EQ(alphaAt(32, 32), 255);
  EXPECT_EQ(alphaAt(2, 2), 0);
  int covered = 0;
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x)
      covered += alphaAt(x, y) > 127;
  EXPECT_GT(covered, 64 * 64 / 5);
}

TEST_F(PhSolidRender, IsPickedByItsBox) {
  auto *node = showSolid();
  above(*node);
  PhPickContext context;
  context.rayOrigin = PhVector3f(0.0f, 0.8f, -5.0f);
  context.rayDirection = PhVector3f(0.0f, 0.0f, 1.0f);
  EXPECT_NEAR(solidOf(node).pick(context), 4.0f, 1e-4f);
  context.rayOrigin = PhVector3f(1.5f, 0.8f, -5.0f);
  EXPECT_LT(solidOf(node).pick(context), 0.0f);
}

// By how its node moves, as a mesh is.
TEST_F(PhSolidRender, IsBlurredAsTheMeshIs) {
  compileBall();
  auto blur = std::make_shared<PhMotionBlurComponent3d>();
  blur->setShutterAngle(360.0f);
  blur->setMaxBlur(0.2f);
  add("Blur")->addComponent(blur);
  double time = 1.0;
  const auto swing = [&](PhNode3d &node) {
    node.transform().setScale({1.5f, 1.5f, 1.5f});
    node.transform().setPosition({-0.5f, 1.1f, 0.0f});
    scene.advanceContent(time);
    picture();
    node.transform().setPosition({0.4f, 1.3f, 0.1f});
    scene.advanceContent(time += 1.0 / 60.0);
    PhImage moving = picture();
    scene.advanceContent(time += 1.0 / 60.0);
    PhImage resting = picture();
    time += 1.0;
    node.setActive(false);
    return std::pair(std::move(moving), std::move(resting));
  };
  const auto [mesh, meshAtRest] = swing(*show(ball()));
  const auto [solid, solidAtRest] = swing(*showSolid());
  EXPECT_GT(between(mesh, meshAtRest).far, 500);
  const auto moving = between(mesh, solid);
  EXPECT_LT(moving.mean, 1.0f);
  EXPECT_LT(moving.far, kSize * kSize / 250);
  EXPECT_LT(between(meshAtRest, solidAtRest).far, kSize * kSize / 250);
}

// Told from the rest where the mesh is.
TEST_F(PhSolidRender, IsMarkedWhereTheMeshIs) {
  compileBall();
  PhCameraFeedPicture wanted;
  wanted.passes = true;
  const auto feed =
      PhCameraFeed::acquire(scene.id(), camera->id(), kSize, kSize, wanted);
  auto &device = *PhEngine::instance().getSubsystem<PhGpuServer>().device();
  // Its number at each point.
  const auto marksOf = [&](PhNode3d *node, const char *name) {
    node->setName(name);
    above(*node);
    std::vector<int> there(size_t(kSize) * kSize);
    std::vector<uint8_t> marks(there.size() * 4);
    auto drawing = device.acquireCommandBuffer();
    scene.renderOffscreenCameras(*drawing);
    drawing->submit(/*waitForIdle=*/true);
    auto reading = device.acquireCommandBuffer();
    if (!feed->passes()->marks() ||
        !feed->passes()->marks()->download(*reading, marks.data()))
      return std::vector<int>();
    const auto &names = feed->passes()->names();
    for (size_t i = 0; i < there.size(); ++i) {
      const int number = marks[i * 4] | marks[i * 4 + 1] << 8;
      there[i] = number > 0 && names.at(size_t(number) - 1) == name;
    }
    node->setActive(false);
    return there;
  };
  const auto expected = marksOf(show(ball()), "Ball");
  const auto drawn = marksOf(showSolid(), "Shape");
  ASSERT_FALSE(expected.empty());
  ASSERT_EQ(expected.size(), drawn.size());
  int most = 0, off = 0;
  for (size_t i = 0; i < drawn.size(); ++i) {
    most += expected[i];
    off += expected[i] != drawn[i];
  }
  EXPECT_GT(most, 1000);
  EXPECT_LT(off, most / 50);
}

// A graph's material mirrors what is in the picture as the built-in one does.
TEST_F(PhSolidRender, MirrorsAsTheMeshDoes) {
  Drawing drawing(PhGeometryGraphResource::kFamily);
  auto *shape = drawing.add<PhShaderSolidBoxNode>();
  shape->setSize({1.8f, 0.4f, 1.8f});
  auto *output = outputOf(drawing, shape);
  output->setMetalness(1.0f);
  output->setRoughness(0.1f);
  compile(drawing);
  auto *mesh = show(PhPrimitiveMesh3d::makeBoxGeometry(1.8f, 0.4f, 1.8f));
  auto metal = std::make_shared<PhPbrMaterial3dResource>();
  metal->setBaseColor(kColor);
  metal->setBaseMetalness(1.0f);
  metal->setSpecularRoughness(0.1f);
  mesh->getComponent<PhMeshRendererComponent3d>()->setMaterials({metal});
  auto *solid = showSolid();
  show(PhPrimitiveMesh3d::makeBoxGeometry(0.8f, 1.0f, 0.4f))
      ->transform()
      .setPosition({0.0f, 0.9f, 0.6f});
  for (PhNode3d *node : {mesh, solid})
    node->transform().setPosition({0.0f, 0.2f, 0.0f});
  double time = 1.0;
  const auto seen = [&](PhNode3d *shown) {
    mesh->setActive(shown == mesh);
    solid->setActive(shown == solid);
    time += 5.0;
    PhImage image;
    for (int step = 0; step < 4; ++step) {
      scene.advanceContent(time += 1.0 / 60.0);
      image = picture();
    }
    return image;
  };
  const PhImage before = seen(mesh);
  add("Reflections")
      ->addComponent(std::make_shared<PhScreenReflectionsComponent3d>());
  const PhImage expected = seen(mesh);
  EXPECT_GT(between(before, expected).far, 500);
  const auto off = between(expected, seen(solid));
  EXPECT_LT(off.mean, 1.0f);
  EXPECT_LT(off.far, kSize * kSize / 250);
}

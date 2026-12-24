#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhReflectionProbeComponent3d.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A mirror shows what is about it, on the side it is on and in the picture it
// moved in; what is elsewhere keeps the scene's environment.
namespace {

const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f);
const PhColor kGreen(0.0f, 1.0f, 0.0f, 1.0f);
const PhColor kBlue(0.0f, 0.0f, 1.0f, 1.0f);
constexpr int kSize = 200;

class PhReflectionProbeRender : public ::testing::Test {
protected:
  static bool _engineReady;

  PhScene3d scene;
  std::vector<std::shared_ptr<void>> kept;
  PhScene3dRenderer renderer;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  // Looks along -z from in front: the right of the picture is -x.
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    renderer.setSize(kSize, kSize);
    if (!renderer.isReady())
      GTEST_SKIP() << "offscreen render unavailable";
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *node = add("Camera", {0.0f, 0.0f, 6.0f});
    node->transform().lookAt(PhVector3f::Zero());
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    node->addComponent(camera);
    scene.setRuntimeCamera(camera.get());
  }

  PhNode3d *add(const std::string &name, const PhVector3f &at,
                PhNode3d *under = nullptr) {
    auto *node = (under ? under : scene.rootNode())
                     ->addChild(std::make_unique<PhNode3d>(name));
    node->transform().setPosition(at);
    return node;
  }

  std::shared_ptr<PhMesh3dResource> sphere(float radius) {
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(radius, 64, 48));
    kept.push_back(mesh);
    return mesh;
  }

  void show(PhNode3d *node, const std::shared_ptr<PhMesh3dResource> &shape,
            const std::shared_ptr<PhMaterial3dResource> &material) {
    kept.push_back(material);
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(shape));
    node->addComponent(std::move(mesh));
    auto shown = std::make_shared<PhMeshRendererComponent3d>();
    shown->setMaterialAt(0, material);
    node->addComponent(std::move(shown));
  }

  PhNode3d *addLamp(const PhVector3f &at, const PhColor &color,
                    float radius = 1.6f) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    auto *node = add("Lamp", at);
    show(node, sphere(radius), material);
    return node;
  }

  static std::shared_ptr<PhPbrMaterial3dResource> mirror() {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setBaseMetalness(1.0f);
    material->setSpecularRoughness(0.0f);
    return material;
  }

  PhReflectionProbeComponent3d *addProbe(PhNode3d *node, float size = 10.0f) {
    auto probe = std::make_shared<PhReflectionProbeComponent3d>();
    auto *raw = probe.get();
    raw->setFaceSize(128);
    raw->setSize({size, size, size});
    node->addComponent(std::move(probe));
    return raw;
  }

  void surround(const PhColor &color) {
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(PhImage::createSolid(64, 32, color));
    texture->prepareGpuResources();
    kept.push_back(texture);
    auto environment = std::make_shared<PhEnvironmentComponent3d>();
    environment->setToneMapping(PhToneMapping::None);
    environment->setTexture(PhRef<PhTextureResource>(texture));
    add("Environment", {})->addComponent(std::move(environment));
  }

  // Good until the next is drawn.
  const PhImage &draw() {
    static const PhImage kNothing(kSize, kSize, PhPixelFormat::RGBA8);
    scene.load();
    EXPECT_TRUE(renderer.render(scene));
    const PhImage *image = renderer.image();
    EXPECT_NE(image, nullptr);
    return image ? *image : kNothing;
  }

  // How much of a colour there is in the picture between two columns.
  static int count(const PhImage &image, const PhColor &color, int from,
                   int to) {
    int found = 0;
    for (int y = 0; y < image.height(); ++y)
      for (int x = from; x < to; ++x) {
        const PhColor pixel = image.getPixel(x, y);
        const float wanted =
            pixel.r * color.r + pixel.g * color.g + pixel.b * color.b;
        const float all = pixel.r + pixel.g + pixel.b;
        found += wanted > 0.3f && wanted > 0.8f * all;
      }
    return found;
  }
};

bool PhReflectionProbeRender::_engineReady = false;

} // namespace

// Out of the camera's sight, to either hand of the ball.
TEST_F(PhReflectionProbeRender, AMirrorShowsWhatIsOnEachSideOfIt) {
  auto *ball = add("Ball", {});
  show(ball, sphere(1.5f), mirror());
  addLamp({6.0f, 0.0f, 2.0f}, kRed);
  addLamp({-6.0f, 0.0f, 2.0f}, kGreen);
  const PhImage *image = &draw();
  EXPECT_EQ(count(*image, kRed, 0, kSize), 0) << "without a probe";

  addProbe(ball);
  image = &draw();
  const int half = kSize / 2;
  EXPECT_GT(count(*image, kRed, 0, half), 40);
  EXPECT_EQ(count(*image, kRed, half, kSize), 0);
  EXPECT_GT(count(*image, kGreen, half, kSize), 40);
  EXPECT_EQ(count(*image, kGreen, 0, half), 0);
}

TEST_F(PhReflectionProbeRender, WhatMovesMovesInTheSamePicture) {
  auto *ball = add("Ball", {});
  show(ball, sphere(1.5f), mirror());
  auto *lamp = addLamp({6.0f, 0.0f, 2.0f}, kRed);
  addProbe(ball);
  const int half = kSize / 2;
  EXPECT_GT(count(draw(), kRed, 0, half), 40);
  lamp->transform().setPosition({-6.0f, 0.0f, 2.0f});
  const PhImage &image = draw();
  EXPECT_EQ(count(image, kRed, 0, half), 0);
  EXPECT_GT(count(image, kRed, half, kSize), 40);
}

// The six views are of the scene's step, not of each view of it.
TEST_F(PhReflectionProbeRender, LooksOnceAStep) {
  auto *ball = add("Ball", {});
  show(ball, sphere(1.5f), mirror());
  auto *lamp = addLamp({6.0f, 0.0f, 2.0f}, kRed);
  addProbe(ball);
  scene.beginRenderEpoch();
  EXPECT_GT(count(draw(), kRed, 0, kSize / 2), 40);
  lamp->transform().setPosition({-6.0f, 0.0f, 2.0f});
  EXPECT_GT(count(draw(), kRed, 0, kSize / 2), 40);
  scene.beginRenderEpoch();
  EXPECT_EQ(count(draw(), kRed, 0, kSize / 2), 0);
}

// A ball it sits in would be all it saw.
TEST_F(PhReflectionProbeRender, ItsOwnNodeIsNotInThePictureUnlessWanted) {
  show(add("Ball", {}), sphere(1.5f), mirror());
  auto *place = add("Probe", {0.0f, 3.0f, 0.0f});
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(kBlue);
  // Out of the camera's sight.
  show(add("Moon", {4.6f, 0.0f, 2.0f}, place), sphere(0.8f), material);
  auto *probe = addProbe(place);
  EXPECT_EQ(count(draw(), kBlue, 0, kSize), 0);
  probe->setHidesNode(false);
  EXPECT_GT(count(draw(), kBlue, 0, kSize), 10);
}

// Two of one mesh and one material, which are drawn together otherwise.
TEST_F(PhReflectionProbeRender, WhatIsOutsideKeepsTheEnvironment) {
  surround(kBlue);
  auto shape = sphere(0.9f);
  auto material = mirror();
  show(add("In", {1.5f, 0.0f, 0.0f}), shape, material);
  show(add("Out", {-1.5f, 0.0f, 0.0f}), shape, material);
  auto *probe = addProbe(add("Probe", {1.5f, 3.0f, 0.0f}));
  probe->setSize({2.0f, 8.0f, 2.0f});
  addLamp({7.0f, 3.0f, 3.0f}, kRed, 2.0f);
  const PhImage *image = &draw();
  const int half = kSize / 2;
  EXPECT_GT(count(*image, kRed, 0, half), 20);
  EXPECT_EQ(count(*image, kRed, half, kSize), 0);
  // The sky is in the probe's picture as well.
  EXPECT_NEAR(image->getPixel(half + 42, half + 8).b, 1.0f, 0.05f);
  EXPECT_NEAR(image->getPixel(half - 42, half + 8).b, 1.0f, 0.05f);

  // Too small for either, neither has it.
  probe->setSize({2.0f, 2.0f, 2.0f});
  EXPECT_EQ(count(draw(), kRed, 0, kSize), 0);
}

TEST_F(PhReflectionProbeRender, TheSmallestAreaIsTaken) {
  show(add("Ball", {}), sphere(1.5f), mirror());
  // Each has a lamp the other sees and it does not.
  const auto lampUnder = [&](PhNode3d *node, const PhColor &color) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    show(add("Lamp", {6.0f, 0.0f, 2.0f}, node), sphere(1.6f), material);
  };
  auto *above = add("Above", {0.0f, 3.0f, 0.0f});
  auto *below = add("Below", {0.0f, -3.0f, 0.0f});
  lampUnder(above, kGreen);
  lampUnder(below, kRed);
  auto *red = addProbe(above, 20.0f);
  addProbe(below, 10.0f);
  const PhImage *image = &draw();
  EXPECT_GT(count(*image, kGreen, 0, kSize), 20);
  EXPECT_EQ(count(*image, kRed, 0, kSize), 0);
  red->setSize({8.0f, 8.0f, 8.0f});
  image = &draw();
  EXPECT_EQ(count(*image, kGreen, 0, kSize), 0);
  EXPECT_GT(count(*image, kRed, 0, kSize), 20);
}

// Nearer the wall the lamp is on, it is found where it is, not where it would
// be from the middle of the room.
TEST_F(PhReflectionProbeRender, ARoomHasItsWallsWhereTheyAre) {
  auto *middle = add("Probe", {});
  show(add("Ball", {0.0f, 1.4f, 0.0f}, middle), sphere(1.0f), mirror());
  addLamp({5.0f, 0.0f, 0.0f}, kRed, 0.7f);
  auto *probe = addProbe(middle);
  const auto height = [&](const PhImage &image) {
    double sum = 0.0;
    int found = 0;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x)
        if (const PhColor pixel = image.getPixel(x, y);
            pixel.r > 0.3f && pixel.g < 0.1f) {
          sum += y;
          ++found;
        }
    EXPECT_GT(found, 3);
    return sum / std::max(found, 1);
  };
  const double sky = height(draw());
  probe->setFitsRoom(true);
  const double room = height(draw());
  // The lamp is lower than the ball: lower down on it.
  EXPECT_GT(room, sky + 2.0);
}

TEST_F(PhReflectionProbeRender, AStillOneLooksAgainWhenTold) {
  auto *ball = add("Ball", {});
  show(ball, sphere(1.5f), mirror());
  auto *lamp = addLamp({6.0f, 0.0f, 2.0f}, kRed);
  auto *probe = addProbe(ball);
  probe->setUpdate(PhReflectionUpdate::Still);
  const int half = kSize / 2;
  scene.load();
  scene.start();
  // While what it shows may still be on its way, it follows.
  EXPECT_GT(count(draw(), kRed, 0, half), 40);
  for (int i = 0; i < 20; ++i)
    scene.update(0.1);
  EXPECT_GT(count(draw(), kRed, 0, half), 40);
  lamp->transform().setPosition({-6.0f, 0.0f, 2.0f});
  EXPECT_GT(count(draw(), kRed, 0, half), 40);
  probe->capture();
  EXPECT_EQ(count(draw(), kRed, 0, half), 0);
  EXPECT_GT(count(draw(), kRed, half, kSize), 40);
  scene.stop();
}

// Another size makes its maps anew, while another probe's picture is drawn
// with them.
TEST_F(PhReflectionProbeRender, TheSizeOfItsPicturesCanChange) {
  auto *ball = add("Ball", {});
  show(ball, sphere(1.5f), mirror());
  addLamp({6.0f, 0.0f, 2.0f}, kRed);
  auto *probe = addProbe(ball);
  addProbe(add("Other", {0.0f, 0.0f, 3.5f}), 1.0f);
  for (const int size : {128, 256, 64, 512}) {
    probe->setFaceSize(size);
    EXPECT_GT(count(draw(), kRed, 0, kSize / 2), 40) << size;
  }
}

// What is lit by its surroundings is lit by these: a white ball by a red lamp
// takes on red on that side.
TEST_F(PhReflectionProbeRender, ADullThingTakesOnTheLightAboutIt) {
  auto dull = std::make_shared<PhPbrMaterial3dResource>();
  dull->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  dull->setSpecularRoughness(1.0f);
  auto *ball = add("Ball", {});
  show(ball, sphere(1.5f), dull);
  addLamp({4.5f, 0.0f, 0.0f}, kRed, 2.0f);
  // A sun from behind it, or there would be a lamp at the eye.
  auto *sun = add("Sun", {0.0f, 0.0f, -5.0f});
  sun->transform().lookAt(PhVector3f::Zero());
  sun->addComponent(std::make_shared<PhLightComponent3d>());
  addProbe(ball)->setIntensity(3.0f);
  const PhImage &image = draw();
  const PhColor near = image.getPixel(kSize / 2 - 35, kSize / 2);
  const PhColor far = image.getPixel(kSize / 2 + 35, kSize / 2);
  EXPECT_GT(near.r, far.r + 0.1f);
  EXPECT_LT(near.g, 0.5f * near.r);
}

TEST_F(PhReflectionProbeRender, ADisabledOneIsNotThere) {
  auto *ball = add("Ball", {});
  show(ball, sphere(1.5f), mirror());
  addLamp({6.0f, 0.0f, 2.0f}, kRed);
  auto *probe = addProbe(ball);
  EXPECT_GT(count(draw(), kRed, 0, kSize), 40);
  probe->setEnabled(false);
  EXPECT_EQ(count(draw(), kRed, 0, kSize), 0);
  probe->setEnabled(true);
  EXPECT_GT(count(draw(), kRed, 0, kSize), 40);
}

// Neither is drawn along with the scene's other meshes.
TEST_F(PhReflectionProbeRender, WhatIsSeenThroughAndCopiesReflectToo) {
  addLamp({6.0f, 0.0f, 2.0f}, kRed);
  auto clear = mirror();
  clear->setTransparent(true);
  auto *ball = add("Ball", {});
  show(ball, sphere(1.5f), clear);
  auto *probe = addProbe(ball);
  EXPECT_GT(count(draw(), kRed, 0, kSize / 2), 25);
  probe->setEnabled(false);
  ball->setActive(false);

  auto *many = add("Many", {});
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  copies->setMesh(PhRef<PhMesh3dResource>(sphere(0.7f)));
  copies->setMaterials({mirror()});
  auto data = std::make_shared<PhMeshCopyData>();
  data->positions = {{0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f}};
  copies->change(&PhMeshCopySettings::layout, PhMeshCopyLayout::Given,
                 "layout");
  copies->setData(data);
  many->addComponent(std::move(copies));
  scene.load();
  scene.advanceContent(0.0);
  EXPECT_EQ(count(draw(), kRed, 0, kSize), 0);
  addProbe(many);
  const PhImage &image = draw();
  EXPECT_GT(count(image, kRed, 0, kSize / 2), 10);
  EXPECT_EQ(count(image, kRed, kSize / 2, kSize), 0);
}

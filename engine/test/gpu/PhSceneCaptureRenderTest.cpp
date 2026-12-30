#include <PhEngine.hpp>
#include <ai/PhToolCatalog.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhCameraComponent2d.hpp>
#include <scene/2d/components/PhSpriteComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhBouncedLightComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/3d/components/PhScreenReflectionsComponent3d.hpp>
#include <scene/3d/components/PhTemporalAntialiasComponent3d.hpp>
#include <scene/PhSceneCapture.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>

#include <algorithm>
#include <memory>

#include <gtest/gtest.h>

// A picture of a live scene taken on request: through the editor's camera, a
// free eye, a projector, or -- in 2D -- a world region or one canvas.
namespace {

class PhSceneCaptureRender : public ::testing::Test {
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
bool PhSceneCaptureRender::_engineReady = false;

bool isDrawn(const PhImage &image, int x, int y) {
  const uint8_t *p = image.data() + (y * image.width() + x) * 4;
  return p[0] > 150 && p[1] < 80 && p[2] < 80; // the red box
}

// How much of the red box lies in the left / right half.
std::pair<int, int> redByHalf(const PhImage &image) {
  int left = 0, right = 0;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x)
      if (isDrawn(image, x, y))
        (x < image.width() / 2 ? left : right)++;
  return {left, right};
}

// A red box off to +X, and a camera at +Z looking back at the origin.
struct Scene3dFixture {
  PhScene3d scene;
  PhCameraComponent3d *camera = nullptr;
  PhProjectorComponent3d *projector = nullptr;
  PhNode3d *boxNode = nullptr;

  Scene3dFixture() {
    boxNode = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Box"));
    boxNode->transform().setPosition({1.2f, 0.0f, 0.0f});
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry())));
    boxNode->addComponent(mesh);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    auto red = std::make_shared<PhUnlitMaterial3dResource>();
    red->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    renderer->setMaterials({red});
    boxNode->addComponent(renderer);

    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    cameraNode->transform().setPosition({0.0f, 0.0f, 5.0f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    auto cam = std::make_shared<PhCameraComponent3d>();
    cam->setResolution({200, 100});
    cam->setPerspective(60.0f, 0.1f, 100.0f);
    camera = cam.get();
    cameraNode->addComponent(cam);

    auto *projectorNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
    projectorNode->transform().setPosition({0.0f, 0.0f, 5.0f});
    projectorNode->transform().lookAt(PhVector3f::Zero());
    auto proj = std::make_shared<PhProjectorComponent3d>();
    proj->setPerspective(60.0f, 0.1f, 100.0f);
    proj->setResolution({1920, 1200});
    projector = proj.get();
    projectorNode->addComponent(proj);
  }
};

} // namespace

// Which side the box lands on is the renderer's business; what capture owes is
// that every way of looking agrees with a real camera at the same pose.
TEST_F(PhSceneCaptureRender, ThreeDLooksThroughWhatItIsTold) {
  Scene3dFixture f;
  const size_t children = f.scene.rootNode()->children().size();

  // The editor's view: the camera its viewport names, at the viewport's shape.
  PhSceneRenderRequest editor;
  editor.cameraId = f.camera->id();
  editor.width = 400;
  editor.height = 200;
  PhSceneCaptureRequest request;
  request.size = 320;
  auto result = PhSceneCapture::capture(f.scene, request, {editor});
  ASSERT_TRUE(result.image) << result.error;
  EXPECT_EQ(result.image->width(), 320);
  EXPECT_EQ(result.image->height(), 160);
  EXPECT_EQ(result.source, "editor");
  const auto [cameraLeft, cameraRight] = redByHalf(*result.image);
  ASSERT_GT(cameraLeft + cameraRight, 100);
  ASSERT_TRUE(cameraLeft == 0 || cameraRight == 0);
  const bool onLeft = cameraLeft > 0;

  // A projector at that pose sees the box on the same side, framed by its
  // resolution.
  request.viewId = f.projector->id();
  result = PhSceneCapture::capture(f.scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  EXPECT_EQ(result.image->height(), 200);
  auto [left, right] = redByHalf(*result.image);
  EXPECT_GT(onLeft ? left : right, 100);
  EXPECT_EQ(onLeft ? right : left, 0);

  // So does a free eye there; from the far side it flips.
  request.viewId.clear();
  request.position = PhVector3f(0.0f, 0.0f, 5.0f);
  request.target = PhVector3f::Zero();
  result = PhSceneCapture::capture(f.scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  std::tie(left, right) = redByHalf(*result.image);
  EXPECT_GT(onLeft ? left : right, 100);
  EXPECT_EQ(onLeft ? right : left, 0);

  request.position = PhVector3f(0.0f, 0.0f, -5.0f);
  result = PhSceneCapture::capture(f.scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  std::tie(left, right) = redByHalf(*result.image);
  EXPECT_GT(onLeft ? right : left, 100);
  EXPECT_EQ(onLeft ? left : right, 0);

  // Looking never adds anything to the scene.
  EXPECT_EQ(f.scene.rootNode()->children().size(), children);

  request = {};
  request.viewId = f.boxNode->id();
  result = PhSceneCapture::capture(f.scene, request, {});
  EXPECT_FALSE(result.image);
  EXPECT_FALSE(result.error.empty());
}

// What builds up over many pictures is there in the only one, whatever was
// looked at before, and who looks through the same camera sees no change.
TEST_F(PhSceneCaptureRender, OnePictureHasTheLightThatBuildsUp) {
  Scene3dFixture f;
  // Its light would be all there is to see on the floor.
  f.projector->setEnabled(false);
  f.scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  // Without any lamp a scene is given one.
  auto lamp = std::make_shared<PhLightComponent3d>();
  lamp->setIntensity(0.0f);
  f.scene.rootNode()
      ->addChild(std::make_unique<PhNode3d>("Lamp"))
      ->addComponent(lamp);
  // A floor for the box to stand on, and to throw its red on.
  auto *floor =
      f.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Floor"));
  floor->transform().setPosition({0.0f, -1.0f, 0.0f});
  auto shape = std::make_shared<PhMeshComponent3d>();
  shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(20.0f, 1.0f, 20.0f))));
  floor->addComponent(shape);
  auto gray = std::make_shared<PhPbrMaterial3dResource>();
  gray->setBaseColor(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  gray->setSpecularWeight(0.0f);
  auto drawn = std::make_shared<PhMeshRendererComponent3d>();
  drawn->setMaterials({gray});
  floor->addComponent(drawn);
  auto *effects =
      f.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Effects"));
  effects->addComponent(std::make_shared<PhBouncedLightComponent3d>());
  effects->addComponent(std::make_shared<PhScreenReflectionsComponent3d>());
  effects->addComponent(std::make_shared<PhTemporalAntialiasComponent3d>());

  // The floor's red, where the box itself is not.
  const auto floorOf = [](const PhImage &image) {
    double sum = 0.0;
    int count = 0;
    for (int y = image.height() * 2 / 3; y < image.height(); ++y)
      for (int x = 0; x < image.width(); ++x)
        if (!isDrawn(image, x, y)) {
          sum += image.data()[(y * image.width() + x) * 4];
          ++count;
        }
    return count > 0 ? sum / count : 0.0;
  };
  // Nobody has looked yet: not through the camera, and not from elsewhere.
  PhSceneCaptureRequest request;
  request.size = 320;
  request.viewId = f.camera->id();
  const auto first = PhSceneCapture::capture(f.scene, request, {});
  ASSERT_TRUE(first.image) << first.error;
  PhSceneCaptureRequest free;
  free.size = 320;
  free.position = PhVector3f(0.0f, 3.0f, -5.0f);
  free.target = PhVector3f::Zero();
  const auto elsewhere = PhSceneCapture::capture(f.scene, free, {});
  ASSERT_TRUE(elsewhere.image) << elsewhere.error;

  // What it comes to for those who look on.
  auto *there =
      f.scene.rootNode()->addChild(std::make_unique<PhNode3d>("There"));
  there->transform().setPosition(free.position);
  there->transform().lookAt(free.target);
  auto eye = std::make_shared<PhCameraComponent3d>();
  eye->setPerspective(free.fieldOfView, 0.01f, 1000.0f);
  there->addComponent(eye);
  PhScene3dRenderer live, liveThere;
  // As a capture has it.
  const PhColor kBehind(0.12f, 0.12f, 0.13f, 1.0f);
  live.setSize(first.image->width(), first.image->height());
  live.postProcess().setFxaaEnabled(f.camera->usesFxaa());
  live.setClearColor(kBehind);
  liveThere.setClearColor(kBehind);
  liveThere.setSize(elsewhere.image->width(), elsewhere.image->height());
  liveThere.postProcess().setFxaaEnabled(eye->usesFxaa());
  constexpr double kFrame = 1.0 / 60.0;
  double time = 0.0;
  for (int i = 0; i < 40; ++i) {
    f.scene.advanceContent(time += kFrame);
    ASSERT_TRUE(live.render(f.scene, *f.camera));
    ASSERT_TRUE(liveThere.render(f.scene, *eye));
  }
  const double settled = floorOf(*live.image());
  const double settledThere = floorOf(*liveThere.image());
  ASSERT_GT(settled, 2.0);
  ASSERT_GT(settledThere, 2.0);
  // To one step of the 255, and more where it is brighter.
  EXPECT_NEAR(floorOf(*first.image), settled, std::max(1.0, 0.1 * settled));
  EXPECT_NEAR(floorOf(*elsewhere.image), settledThere,
              std::max(1.0, 0.1 * settledThere));

  // Once more, with the scene standing still.
  const auto again = PhSceneCapture::capture(f.scene, request, {});
  ASSERT_TRUE(again.image) << again.error;
  EXPECT_NEAR(floorOf(*again.image), settled, std::max(1.0, 0.1 * settled));

  // The view that goes on does so.
  f.scene.advanceContent(time += kFrame);
  ASSERT_TRUE(live.render(f.scene, *f.camera));
  EXPECT_NEAR(floorOf(*live.image()), settled, 0.05 * settled);
}

// An agent looks through the scene server like any other call: the picture
// comes back as an image beside the JSON that says how it was taken.
TEST_F(PhSceneCaptureRender, TheSceneServerShowsASceneToATool) {
  Scene3dFixture f;
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_TRUE(scenes);
  const std::string path = "scenes/capture-tool.scene";
  ASSERT_TRUE(scenes->registerScene(
      path, std::shared_ptr<PhScene>(std::shared_ptr<PhScene>{}, &f.scene)));
  const std::string sceneId = scenes->getSceneId(path);

  PhToolCatalog catalog;
  catalog.installReflectionTools();
  PhArchive request = PhArchive::object({{"sceneId", sceneId}, {"size", 320}});
  request["position"] = PhArchive::object({{"x", 0.0}, {"y", 0.0}, {"z", 5.0}});
  const auto result =
      catalog.call("object_call",
                   PhArchive::object({{"subsystem", "SceneServer"},
                                      {"method", "capture"},
                                      {"args", PhArchive::array({request})}}));
  scenes->unregisterScene(path);

  ASSERT_TRUE(result.has("content")) << result.toJson();
  ASSERT_EQ(result["content"].size(), 2u) << result.toJson();
  const auto info =
      PhArchive::fromJson(result["content"][0].value("text", "{}"));
  EXPECT_EQ(info["source"], "free") << info.toJson();
  EXPECT_EQ(info["projection"], "perspective") << info.toJson();
  EXPECT_EQ(info["position"]["z"], 5.0) << info.toJson();
  EXPECT_EQ(info["image"]["$image"]["attached"], 1) << info.toJson();
  EXPECT_EQ(info["image"]["$image"]["width"], 320) << info.toJson();
  const auto &image = result["content"][1];
  EXPECT_EQ(image["type"], "image");
  EXPECT_EQ(image["mimeType"], "image/png");
  EXPECT_FALSE(image.value("data", std::string()).empty());
}

TEST_F(PhSceneCaptureRender, TwoDShowsARegionOrOneCanvas) {
  PhSceneComposite scene;
  // A 100x50 canvas filled red, sitting above the world origin.
  auto *canvasNode =
      scene.rootLayer()->addChild(std::make_unique<PhLayer>("Main"));
  canvasNode->setSize({100.0f, 50.0f});
  canvasNode->setPosition({0.0f, 100.0f});
  canvasNode->addComponent(std::make_shared<PhCanvasLayerComponent>());
  auto *fill = canvasNode->addChild(std::make_unique<PhLayer>("Fill"));
  fill->setSize({100.0f, 50.0f});
  auto renderer = std::make_shared<PhRendererLayerComponent>();
  renderer->setTint(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  fill->addComponent(renderer);

  // One canvas, at its own resolution.
  PhSceneCaptureRequest request;
  request.viewId = canvasNode->id();
  auto result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  EXPECT_EQ(result.image->width(), 100);
  EXPECT_EQ(result.image->height(), 50);
  EXPECT_TRUE(isDrawn(*result.image, 50, 25));

  // A world region around the canvas: the picture says where it is, and the
  // canvas lands where that says.
  request = {};
  request.region = PhRectf(-200.0f, -200.0f, 400.0f, 400.0f);
  request.size = 400;
  result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  EXPECT_EQ(result.image->width(), 400);
  EXPECT_EQ(result.image->height(), 400);
  const auto [top, bottom] = [&] {
    int t = 0, b = 0;
    for (int y = 0; y < 400; ++y)
      for (int x = 0; x < 400; ++x)
        if (isDrawn(*result.image, x, y))
          (y < 200 ? t : b)++;
    return std::pair{t, b};
  }();
  std::cout << "canvas at world y=+100: top half " << top << " px, bottom half "
            << bottom << " px\n";
  EXPECT_GT(top + bottom, 1000);
  EXPECT_TRUE(top == 0 || bottom == 0); // wholly on one side of the origin
}

// Half white on a clear canvas: an image of the canvas is white and half
// there, and in the viewport it is halfway from what is behind to white.
TEST_F(PhSceneCaptureRender, AClearCanvasIsSeenThroughAsMuchAsItSays) {
  PhSceneComposite scene;
  scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto *canvasNode =
      scene.rootLayer()->addChild(std::make_unique<PhLayer>("Main"));
  canvasNode->setSize({64.0f, 64.0f});
  auto canvas = std::make_shared<PhCanvasLayerComponent>();
  canvas->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  canvasNode->addComponent(std::move(canvas));
  auto *fill = canvasNode->addChild(std::make_unique<PhLayer>("Fill"));
  fill->setSize({64.0f, 64.0f});
  fill->setOpacity(0.5f);
  fill->addComponent(std::make_shared<PhRendererLayerComponent>());

  PhSceneCaptureRequest request;
  request.viewId = canvasNode->id();
  auto result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  EXPECT_NEAR(result.image->getPixel(32, 32).r, 1.0f, 0.01f);
  EXPECT_NEAR(result.image->getPixel(32, 32).a, 0.5f, 0.01f);

  request = {};
  request.region = PhRectf(-32.0f, -32.0f, 64.0f, 64.0f);
  request.size = 64;
  result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  EXPECT_NEAR(result.image->getPixel(32, 32).r, 0.5f, 0.01f);
}

// A free 2D scene (a camera's picture with a detector on it, say) is seen the
// same three ways: a world region, one of its cameras, or the editor's view --
// which is read, never moved.
TEST_F(PhSceneCaptureRender,
       AFreeTwoDSceneShowsARegionACameraOrTheEditorsView) {
  PhScene2d scene;
  // A red unit square at x 0.5..1.5, y -0.5..0.5: right of the origin.
  PhImage square(50, 50, PhPixelFormat::RGBA8);
  for (int y = 0; y < 50; ++y)
    for (int x = 0; x < 50; ++x)
      square.setPixel(x, y, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  auto red = std::make_shared<PhImageTextureResource>();
  red->pushImage(std::make_shared<PhImage>(std::move(square)));
  red->update();
  auto *spriteNode = scene.createNode("Red");
  spriteNode->setPosition({1.0f, 0.0f});
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  sprite->setPixelsPerUnit(50.0f);
  sprite->setTexture(PhRef<PhTextureResource>(red));
  spriteNode->addComponent(std::move(sprite));
  // Sees x -2..2, y -1..1.
  auto *cameraNode = scene.createNode("Camera");
  auto camera = std::make_shared<PhCameraComponent2d>();
  camera->setSize(1.0f);
  camera->setResolution({200, 100});
  cameraNode->addComponent(std::move(camera));

  const auto expectRightOnly = [](const PhSceneCaptureResult &result) {
    ASSERT_TRUE(result.image) << result.error;
    const auto [left, right] = redByHalf(*result.image);
    EXPECT_GT(right, 1000);
    EXPECT_EQ(left, 0);
  };

  // A region: the same rectangle the camera sees.
  PhSceneCaptureRequest request;
  request.region = PhRectf(-2.0f, -1.0f, 4.0f, 2.0f);
  request.size = 400;
  auto result = PhSceneCapture::capture(scene, request, {});
  expectRightOnly(result);
  EXPECT_EQ(result.image->width(), 400);
  EXPECT_EQ(result.image->height(), 200);
  EXPECT_EQ(result.source, "region");

  // With the editor's overlays drawn over it: the grid, whose x axis (red)
  // crosses the left half too.
  request.overlays = true;
  result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  {
    const auto [left, right] = redByHalf(*result.image);
    EXPECT_GT(right, 1000);
    EXPECT_GT(left, 0);
  }

  // The camera, by its node: its shape, and what it sees as a world rectangle.
  request = {};
  request.viewId = cameraNode->id();
  request.size = 400;
  result = PhSceneCapture::capture(scene, request, {});
  expectRightOnly(result);
  EXPECT_EQ(result.image->height(), 200);
  EXPECT_EQ(result.source, cameraNode->id());
  EXPECT_NEAR(result.region.x(), -2.0f, 1e-3f);
  EXPECT_NEAR(result.region.width(), 4.0f, 1e-3f);
  EXPECT_NEAR(result.region.height(), 2.0f, 1e-3f);

  // The editor's view, as the scene holds it: centred on the origin, 100
  // pixels a unit over 400x200. Capturing at another size leaves it as it was.
  scene.setViewportSize(400, 200);
  scene.setViewScale(100.0f);
  scene.setViewCenter({0.0f, 0.0f});
  request = {};
  request.size = 256;
  result = PhSceneCapture::capture(scene, request, {});
  expectRightOnly(result);
  EXPECT_EQ(result.source, "editor");
  EXPECT_NEAR(result.region.width(), 4.0f, 1e-3f);
  EXPECT_EQ(scene.viewportWidth(), 400);
  EXPECT_EQ(scene.viewportHeight(), 200);
  EXPECT_EQ(scene.viewScale(), 100.0f);

  // Something that is not a camera is said to be not one.
  request = {};
  request.viewId = spriteNode->id();
  result = PhSceneCapture::capture(scene, request, {});
  EXPECT_FALSE(result.image);
  EXPECT_FALSE(result.error.empty());
}

#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhCanvasSourceLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <memory>

#include <gtest/gtest.h>

// The whole chain a show is built from, end to end and with no viewport open
// anywhere: a video on a mesh in a 3D scene, filmed by a camera into a render
// texture, that texture placed on a 2D canvas, and that canvas tiled twice
// across a video wall canvas -- the picture an output sends to its window.
//
// Each link has its own tests. This one exists because the links meet across
// two scenes on two runtimes, and what breaks there -- a step nobody takes, a
// texture nobody pumps -- shows up as a frozen picture rather than a failure.
namespace {

constexpr const char *kStudioPath = "scenes/studio.scene";
constexpr const char *kWallPath = "scenes/wall.scene";
constexpr int kContentSize = 32;

// Stands in for a movie: live, and a new picture whenever it is updated. A
// real decoder would need a file and wall-clock time; what the chain has to do
// with it -- pump it every step, redraw because it is live -- is the same.
class FakeVideoTexture : public PhTextureResource {
public:
  PhColor color{1.0f, 0.0f, 0.0f, 1.0f};
  int updates = 0;

  void prepareGpuResources() override { upload(); }
  void update() override {
    ++updates;
    upload();
  }
  bool isLive() const override { return true; }

private:
  void upload() {
    PhImage frame(4, 4, PhImage::Format::RGBA8);
    frame.fill(color);
    uploadImageToGpu(frame);
  }
};

class PhVideoWallPipelineRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;

  std::shared_ptr<PhScene3d> _studio;
  std::shared_ptr<FakeVideoTexture> _video;
  std::shared_ptr<PhRenderTextureResource> _cameraTexture;
  std::vector<std::shared_ptr<void>> _keepAlive;

  std::shared_ptr<PhSceneComposite> _wall;
  PhCanvasLayerComponent *_wallCanvas = nullptr;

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
    _scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    ASSERT_NE(_scenes, nullptr);
    buildStudio();
    buildWall();
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _scenes->unregisterScene(kWallPath);
    _scenes->unregisterScene(kStudioPath);
    _wall.reset();
    _studio.reset();
  }

  // A plane showing the video, filling the view of a camera that films it
  // into a render texture.
  void buildStudio() {
    _studio = std::make_shared<PhScene3d>();

    _video = std::make_shared<FakeVideoTexture>();
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColorMap(PhRef<PhTextureResource>(_video));
    auto plane = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(100.0f, 100.0f));
    _keepAlive.push_back(material);
    _keepAlive.push_back(plane);

    auto *screen =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Screen"));
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(plane));
    screen->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    screen->addComponent(std::move(renderer));

    _cameraTexture = std::make_shared<PhRenderTextureResource>();
    _cameraTexture->setSize(kContentSize, kContentSize);
    _cameraTexture->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    auto *cameraNode =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    camera->setTargetTexture(PhRef<PhRenderTextureResource>(_cameraTexture));
    cameraNode->addComponent(std::move(camera));
    cameraNode->transform().setPosition({0.0f, 6.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());

    ASSERT_TRUE(_scenes->registerScene(kStudioPath, _studio));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kStudioPath)));
  }

  // "Content" shows the camera's texture; "Wall" tiles Content twice, side by
  // side, the way a two-screen wall is rigged.
  void buildWall() {
    _wall = std::make_shared<PhSceneComposite>();

    auto *content =
        _wall->rootLayer()->addChild(std::make_unique<PhLayer>("Content"));
    content->setSize({kContentSize, kContentSize});
    content->addComponent(std::make_shared<PhCanvasLayerComponent>());
    // A texture asset on a canvas is a sprite, whatever drew the texture.
    auto *feed = content->addChild(std::make_unique<PhLayer>("Camera feed"));
    feed->setSize({kContentSize, kContentSize});
    auto sprite = std::make_shared<PhSpriteLayerComponent>();
    sprite->setTexture(PhRef<PhTextureResource>(_cameraTexture));
    feed->addComponent(std::move(sprite));
    feed->addComponent(std::make_shared<PhRendererLayerComponent>());

    auto *wall =
        _wall->rootLayer()->addChild(std::make_unique<PhLayer>("Wall"));
    wall->setSize({kContentSize * 2, kContentSize});
    auto wallCanvas = std::make_shared<PhCanvasLayerComponent>();
    _wallCanvas = wallCanvas.get();
    wall->addComponent(std::move(wallCanvas));
    // Canvas space is centred on the canvas, so the two tiles sit half a
    // tile either side of it.
    for (float x : {-kContentSize / 2.0f, kContentSize / 2.0f}) {
      auto *tile = wall->addChild(std::make_unique<PhLayer>("Tile"));
      tile->setSize({kContentSize, kContentSize});
      tile->setPosition({x, 0.0f});
      auto source = std::make_shared<PhCanvasSourceLayerComponent>();
      source->setSourceCanvas("Content");
      tile->addComponent(std::move(source));
      tile->addComponent(std::make_shared<PhRendererLayerComponent>());
    }

    ASSERT_TRUE(_scenes->registerScene(kWallPath, _wall));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kWallPath)));
  }

  // One step of each runtime, then what an output on the wall does with it:
  // draw the canvases. Nothing renders the studio -- no viewport, no output --
  // so the camera texture is only ever drawn by the runtime's own pass.
  void frame() {
    auto studio =
        _scenes->findRuntimeForSceneId(_scenes->getSceneId(kStudioPath));
    auto wall = _scenes->findRuntimeForSceneId(_scenes->getSceneId(kWallPath));
    ASSERT_NE(studio, nullptr);
    ASSERT_NE(wall, nullptr);
    studio->update();
    wall->update();

    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = gs->device()->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    _wall->renderCanvases(*cb);
    cb->submit(/*waitForIdle=*/true);
  }

  // The wall canvas as an output would send it.
  bool wallImage(PhImage &image) {
    auto master = _wallCanvas->sharedGpuTexture();
    if (!master)
      return false;
    image.resize(static_cast<int>(master->width()),
                 static_cast<int>(master->height()), PhImage::Format::RGBA8);
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = gs->device()->acquireCommandBuffer();
    return cb && phDownload8Bits(*cb, *master, image.data());
  }
};

bool PhVideoWallPipelineRender::_engineReady = false;

} // namespace

TEST_F(PhVideoWallPipelineRender, TheVideoReachesBothScreensOfTheWall) {
  // A canvas shows another one a step after it first draws, so the chain
  // needs a couple of steps to fill.
  for (int i = 0; i < 3; ++i)
    frame();

  PhImage image;
  if (!wallImage(image))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_EQ(image.width(), kContentSize * 2);

  for (int x : {kContentSize / 2, kContentSize * 3 / 2}) {
    const PhColor pixel = image.getPixel(x, kContentSize / 2);
    EXPECT_GT(pixel.r, 0.5f) << "screen at x=" << x << " is not showing it";
    EXPECT_LT(pixel.g, 0.2f) << "screen at x=" << x;
  }
}

// The point of a video: the wall follows it. A new frame has to travel the
// whole way -- pumped on the mesh, filmed, placed, tiled -- with nothing but
// the runtimes stepping.
TEST_F(PhVideoWallPipelineRender, ANewVideoFrameReachesTheWall) {
  for (int i = 0; i < 3; ++i)
    frame();
  PhImage before;
  if (!wallImage(before))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(before.getPixel(kContentSize / 2, kContentSize / 2).r, 0.5f);

  const int updatesBefore = _video->updates;
  _video->color = PhColor(0.0f, 1.0f, 0.0f, 1.0f);
  for (int i = 0; i < 3; ++i)
    frame();
  EXPECT_GT(_video->updates, updatesBefore)
      << "nothing pumped the video on the mesh";

  PhImage after;
  ASSERT_TRUE(wallImage(after));
  for (int x : {kContentSize / 2, kContentSize * 3 / 2}) {
    const PhColor pixel = after.getPixel(x, kContentSize / 2);
    EXPECT_GT(pixel.g, 0.5f) << "screen at x=" << x << " froze";
    EXPECT_LT(pixel.r, 0.2f) << "screen at x=" << x;
  }
}

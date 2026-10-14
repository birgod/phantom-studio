#include <PhCamera3dSourceComponent2d.hpp>
#include <PhCameraComponent3d.hpp>
#include <PhCameraFeed.hpp>
#include <PhCanvasComponent2d.hpp>
#include <PhColor.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhImage.hpp>
#include <PhMesh3dResource.hpp>
#include <PhMeshComponent3d.hpp>
#include <PhMeshRendererComponent3d.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhPrimitiveMesh3d.hpp>
#include <PhRenderTextureResource.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <PhScene3d.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhUnlitMaterial3dResource.hpp>
#include <functional>
#include <gtest/gtest.h>
#include <memory>

// A 2D layer showing a camera of a 3D scene directly, with no render texture
// asset in between. The 3D scene is drawn by its own runtime -- the layer only
// asks for a picture at its size -- so these run both runtimes and nothing
// else: no viewport is open on either scene.
namespace {

constexpr const char *kStudioPath = "scenes/studio.scene";
constexpr const char *kShowPath = "scenes/show.scene";
// Twice as wide as tall, so a picture taken at the camera's own aspect, or
// stretched, is not the same picture.
constexpr int kLayerWidth = 48;
constexpr int kLayerHeight = 24;
constexpr PhColor kRed{1.0f, 0.0f, 0.0f, 1.0f};

class PhCamera3dSourceRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;

  std::shared_ptr<PhScene3d> _studio;
  PhCameraComponent3d *_camera = nullptr;
  std::vector<std::shared_ptr<void>> _keepAlive;

  std::shared_ptr<PhScene2d> _show;
  PhCanvasComponent2d *_canvas = nullptr;
  PhNode2d *_canvasNode = nullptr;
  PhCamera3dSourceComponent2d *_layer = nullptr;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    _scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
    ASSERT_NE(_scenes, nullptr);
    buildStudio();
    buildShow();
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _scenes->unregisterScene(kShowPath);
    _scenes->unregisterScene(kStudioPath);
    _show.reset();
    _studio.reset();
  }

  std::string studioId() const { return _scenes->getSceneId(kStudioPath); }

  // A camera at the origin looking down -Z, and a red ball above the middle
  // of its view: the top of the picture is red, the bottom is the black the
  // scene is cleared to.
  void buildStudio() {
    _studio = std::make_shared<PhScene3d>();
    _studio->setName("Studio");
    _studio->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    auto ball = PhPrimitiveMesh3d::createSphere(1.0f, 24, 16);
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(kRed);
    _keepAlive.push_back(ball);
    _keepAlive.push_back(material);
    auto *ballNode = new PhNode3d("Ball");
    _studio->getRootNode()->addChild(ballNode);
    ballNode->transform().setPosition({0.0f, 1.5f, -6.0f});
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhSharedRef<PhMesh3dResource>(ball));
    ballNode->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    ballNode->addComponent(std::move(renderer));

    auto *cameraNode = new PhNode3d("Stage Cam");
    _studio->getRootNode()->addChild(cameraNode);
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setPerspective(60.0f, 1.0f, 0.1f, 100.0f);
    _camera = camera.get();
    cameraNode->addComponent(std::move(camera));
    cameraNode->transform().lookAt(PhVector3f(0.0f, 0.0f, -1.0f));

    ASSERT_TRUE(_scenes->registerScene(kStudioPath, _studio));
    ASSERT_TRUE(_scenes->loadScene(studioId()));
  }

  void buildShow() {
    _show = std::make_shared<PhScene2d>();
    _canvasNode = new PhNode2d("Program");
    _show->getRootNode()->addChild(_canvasNode);
    _canvasNode->setSize({kLayerWidth, kLayerHeight});
    auto canvas = std::make_shared<PhCanvasComponent2d>();
    _canvas = canvas.get();
    _canvasNode->addComponent(std::move(canvas));
    _layer = addLayer(_canvasNode);

    ASSERT_TRUE(_scenes->registerScene(kShowPath, _show));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kShowPath)));
  }

  PhCamera3dSourceComponent2d *addLayer(PhNode2d *parent) {
    auto *node = new PhNode2d("Camera");
    parent->addChild(node);
    node->setSize({kLayerWidth, kLayerHeight});
    auto layer = std::make_shared<PhCamera3dSourceComponent2d>();
    auto *raw = layer.get();
    node->addComponent(std::move(layer));
    node->addComponent(std::make_shared<PhRendererComponent2d>());
    return raw;
  }

  // The camera is the whole reference: its scene is found from it.
  void point(PhCamera3dSourceComponent2d *layer) {
    layer->setSourceCamera(_camera->getId());
  }

  // An edit to the studio, the way the editor makes one: a task on its
  // runtime, which publishes the scene's objects -- cameras included -- after.
  void editStudio(const std::function<void()> &change) {
    auto studio = _scenes->getRuntimeForSceneId(studioId());
    ASSERT_NE(studio, nullptr);
    ASSERT_TRUE(studio->runTaskSync([&](PhScene &) { change(); }));
  }

  // One step of each runtime, then what an output on the canvas does: draw
  // it. Nothing ever renders the studio but its own runtime.
  void frame() {
    auto studio = _scenes->getRuntimeForSceneId(studioId());
    auto show = _scenes->getRuntimeForSceneId(_scenes->getSceneId(kShowPath));
    ASSERT_NE(studio, nullptr);
    ASSERT_NE(show, nullptr);
    studio->update();
    show->update();

    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = gs->getDevice()->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    _show->renderCanvases(*cb);
    cb->submit(/*waitForIdle=*/true);
  }

  void frames(int count) {
    for (int i = 0; i < count; ++i)
      frame();
  }

  bool canvasImage(PhImage &image) {
    auto master = _canvas->getSharedGpuTexture();
    if (!master)
      return false;
    image.resize(static_cast<int>(master->width()),
                 static_cast<int>(master->height()), PhImage::Format::RGBA8);
    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = gs->getDevice()->acquireCommandBuffer();
    return cb && master->download(*cb, image.data());
  }
};

bool PhCamera3dSourceRender::_engineReady = false;

} // namespace

// The camera's picture, at the layer's size, the right way up -- on the layer
// and on the canvas that carries it -- with nothing rendering the 3D scene
// but its own runtime.
TEST_F(PhCamera3dSourceRender, TheLayerShowsTheCameraAtItsOwnSize) {
  point(_layer);
  frames(4);

  auto *texture = _layer->texture();
  if (!texture)
    GTEST_SKIP() << "offscreen render unavailable";
  auto picture = texture->acquireImage();
  ASSERT_TRUE(picture && picture->isValid());
  EXPECT_EQ(picture->width(), kLayerWidth);
  EXPECT_EQ(picture->height(), kLayerHeight);

  const int x = kLayerWidth / 2;
  EXPECT_GT(picture->getPixel(x, kLayerHeight / 4).r, 0.5f)
      << "the ball above the middle is not at the top";
  EXPECT_LT(picture->getPixel(x, kLayerHeight * 3 / 4).r, 0.1f)
      << "the bottom of the picture is not empty";

  PhImage canvas;
  ASSERT_TRUE(canvasImage(canvas));
  EXPECT_GT(canvas.getPixel(x, kLayerHeight / 4).r, 0.5f)
      << "the canvas shows the picture upside down";
  EXPECT_LT(canvas.getPixel(x, kLayerHeight * 3 / 4).r, 0.1f);
}

// The camera's node names it as well as the camera does: what dragging the
// camera from the other scene's outliner, or a remote tool that has the node,
// gives the layer.
TEST_F(PhCamera3dSourceRender, TheCamerasNodeNamesItToo) {
  _layer->setSourceCamera(_camera->getNode()->getId());
  frames(4);

  auto *texture = _layer->texture();
  if (!texture)
    GTEST_SKIP() << "offscreen render unavailable";
  auto picture = texture->acquireImage();
  ASSERT_TRUE(picture && picture->isValid());
  EXPECT_GT(picture->getPixel(kLayerWidth / 2, kLayerHeight / 4).r, 0.5f)
      << "the node's camera is the one shown";
}

// ⚠️ Where the camera sees nothing, the layer is transparent: it is one layer
// among others on the canvas, as a render texture shown by a sprite is. The
// studio is cleared to opaque black, and that must not come with it.
TEST_F(PhCamera3dSourceRender, WhereTheCameraSeesNothingTheLayerIsClear) {
  point(_layer);
  frames(4);

  auto *texture = _layer->texture();
  if (!texture)
    GTEST_SKIP() << "offscreen render unavailable";
  auto picture = texture->acquireImage();
  ASSERT_TRUE(picture && picture->isValid());
  const int x = kLayerWidth / 2;
  EXPECT_GT(picture->getPixel(x, kLayerHeight / 4).a, 0.9f)
      << "the ball itself is not opaque";
  EXPECT_LT(picture->getPixel(x, kLayerHeight * 3 / 4).a, 0.1f)
      << "the empty part of the picture is not transparent";
}

// ⚠️ The picture's edges are anti-aliased against nothing, and what they blend
// with is how much of the pixel the ball covers, never its colour: a layer
// is composited with straight alpha, so an edge darkened towards the
// transparent black around it shows as a black rim over whatever is beneath.
TEST_F(PhCamera3dSourceRender,
       TheBallsEdgeIsNotDarkenedByTheEmptinessAroundIt) {
  point(_layer);
  _layer->getNode()->setSize({kLayerWidth * 4, kLayerHeight * 4});
  frames(4);

  auto *texture = _layer->texture();
  if (!texture)
    GTEST_SKIP() << "offscreen render unavailable";
  auto picture = texture->acquireImage();
  ASSERT_TRUE(picture && picture->isValid());
  ASSERT_EQ(picture->width(), kLayerWidth * 4);

  const float inside =
      picture->getPixel(picture->width() / 2, picture->height() / 4).r;
  ASSERT_GT(inside, 0.5f) << "the ball is not where it is expected";

  int edges = 0;
  for (int y = 0; y < picture->height(); ++y) {
    for (int x = 0; x < picture->width(); ++x) {
      const PhColor pixel = picture->getPixel(x, y);
      if (pixel.a < 0.1f)
        continue;
      if (pixel.a < 0.99f)
        ++edges;
      EXPECT_GT(pixel.r, inside * 0.9f)
          << "darkened at (" << x << ", " << y << "), alpha " << pixel.a;
      if (::testing::Test::HasFailure())
        return;
    }
  }
  EXPECT_GT(edges, 0) << "the edge is not anti-aliased at all";
}

// ⚠️ The layer's aspect is the picture's, and it is not written back: the
// camera may be shown somewhere else at another one, and changing it every
// frame would be a property change every frame.
TEST_F(PhCamera3dSourceRender, TheCameraKeepsItsOwnAspect) {
  point(_layer);
  frames(4);
  EXPECT_FLOAT_EQ(_camera->getAspectRatio(), 1.0f);
}

// Two layers of one size on one camera are one picture, drawn once.
TEST_F(PhCamera3dSourceRender, LayersOfOneSizeShareOneFeed) {
  point(_layer);
  point(addLayer(_canvasNode));
  frames(3);
  EXPECT_EQ(PhCameraFeed::forScene(studioId()).size(), 1u);
}

// A layer that grows asks for a new picture at the new size, and the old one
// goes once nothing shows it.
TEST_F(PhCamera3dSourceRender, AResizedLayerGetsAPictureOfItsNewSize) {
  point(_layer);
  frames(4);
  if (!_layer->texture())
    GTEST_SKIP() << "offscreen render unavailable";

  _layer->getNode()->setSize({kLayerWidth * 2, kLayerHeight * 2});
  frames(4);
  auto *texture = _layer->texture();
  ASSERT_NE(texture, nullptr) << "the layer went blank while resizing";
  auto picture = texture->acquireImage();
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->width(), kLayerWidth * 2);
  EXPECT_EQ(PhCameraFeed::forScene(studioId()).size(), 1u)
      << "the feed at the old size is still being drawn";
}

// ⚠️ One dropdown, filled before anything is chosen: every camera of every
// open 3D scene, stored by id and shown as "scene / camera". A choice that
// waited on another one first left the camera row an empty text box.
TEST_F(PhCamera3dSourceRender, EveryCameraIsOfferedBeforeAnythingIsChosen) {
  frames(1); // the studio publishes its objects as it steps
  const std::string options = _layer->getSourceCameraOptions();
  EXPECT_NE(options.find(_camera->getId() + "\tStudio / Stage Cam"),
            std::string::npos)
      << options;
}

// A camera no open scene has shows nothing, rather than something stale.
TEST_F(PhCamera3dSourceRender, AnUnknownCameraShowsNothing) {
  _layer->setSourceCamera("not-a-camera");
  frames(3);
  EXPECT_EQ(_layer->texture(), nullptr);
}

// Choosing another camera moves the layer to it.
TEST_F(PhCamera3dSourceRender, AnotherCameraIsAnotherPicture) {
  point(_layer);
  frames(4);
  if (!_layer->texture())
    GTEST_SKIP() << "offscreen render unavailable";

  // Looking the other way: the ball is behind it, so the picture is empty.
  PhCameraComponent3d *backCamera = nullptr;
  editStudio([&] {
    auto *backNode = new PhNode3d("Back Cam");
    _studio->getRootNode()->addChild(backNode);
    auto back = std::make_shared<PhCameraComponent3d>();
    back->setPerspective(60.0f, 1.0f, 0.1f, 100.0f);
    backCamera = back.get();
    backNode->addComponent(std::move(back));
    backNode->transform().lookAt(PhVector3f(0.0f, 0.0f, 1.0f));
  });

  _layer->setSourceCamera(backCamera->getId());
  frames(4);
  auto *texture = _layer->texture();
  ASSERT_NE(texture, nullptr);
  auto picture = texture->acquireImage();
  ASSERT_TRUE(picture);
  EXPECT_LT(picture->getPixel(kLayerWidth / 2, kLayerHeight / 4).r, 0.1f)
      << "still showing the first camera";
}

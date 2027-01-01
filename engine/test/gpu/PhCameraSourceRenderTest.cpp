#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhCameraComponent2d.hpp>
#include <scene/2d/components/PhSpriteComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/PhCameraFeed.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCameraSourceLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <functional>
#include <memory>

#include <gtest/gtest.h>

// A 2D layer showing a camera of a 3D scene directly, with no render texture
// asset in between. The 3D scene is drawn by its own runtime -- the layer only
// asks for a picture -- so these run both runtimes and nothing else: no
// viewport is open on either scene.
namespace {

constexpr const char *kStudioPath = "scenes/studio.scene";
constexpr const char *kShowPath = "scenes/show.scene";
constexpr const char *kBoardPath = "scenes/board.scene";
// The layer twice as wide as tall and the camera square, so a picture of
// either shape, or a stretched one, is not the same picture.
constexpr int kLayerWidth = 48;
constexpr int kLayerHeight = 24;
constexpr int kCameraSide = 32;
constexpr PhColor kRed{1.0f, 0.0f, 0.0f, 1.0f};

class PhCameraSourceRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;

  std::shared_ptr<PhScene3d> _studio;
  PhCameraComponent3d *_camera = nullptr;
  std::vector<std::shared_ptr<void>> _keepAlive;

  std::shared_ptr<PhSceneComposite> _show;
  PhCanvasLayerComponent *_canvas = nullptr;
  PhLayer *_canvasNode = nullptr;
  PhCameraSourceLayerComponent *_layer = nullptr;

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
    buildShow();
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _scenes->unregisterScene(kShowPath);
    _scenes->unregisterScene(kStudioPath);
    _scenes->unregisterScene(kBoardPath);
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

    auto ball = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(1.0f, 24, 16));
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(kRed);
    _keepAlive.push_back(ball);
    _keepAlive.push_back(material);
    auto *ballNode =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Ball"));
    ballNode->transform().setPosition({0.0f, 1.5f, -6.0f});
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(ball));
    ballNode->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    ballNode->addComponent(std::move(renderer));

    auto *cameraNode =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Stage Cam"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({kCameraSide, kCameraSide});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    _camera = camera.get();
    cameraNode->addComponent(std::move(camera));
    cameraNode->transform().lookAt(PhVector3f(0.0f, 0.0f, -1.0f));

    ASSERT_TRUE(_scenes->registerScene(kStudioPath, _studio));
    ASSERT_TRUE(_scenes->loadScene(studioId()));
  }

  void buildShow() {
    _show = std::make_shared<PhSceneComposite>();
    _canvasNode =
        _show->rootLayer()->addChild(std::make_unique<PhLayer>("Program"));
    _canvasNode->setSize({kLayerWidth, kLayerHeight});
    auto canvas = std::make_shared<PhCanvasLayerComponent>();
    _canvas = canvas.get();
    _canvasNode->addComponent(std::move(canvas));
    _layer = addLayer(_canvasNode);

    ASSERT_TRUE(_scenes->registerScene(kShowPath, _show));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kShowPath)));
  }

  PhCameraSourceLayerComponent *addLayer(PhLayer *parent) {
    auto *node = parent->addChild(std::make_unique<PhLayer>("Camera"));
    node->setSize({kLayerWidth, kLayerHeight});
    auto layer = std::make_shared<PhCameraSourceLayerComponent>();
    auto *raw = layer.get();
    node->addComponent(std::move(layer));
    node->addComponent(std::make_shared<PhRendererLayerComponent>());
    return raw;
  }

  // The camera is the whole reference: its scene is found from it.
  void point(PhCameraSourceLayerComponent *layer) {
    layer->setSourceCamera(_camera->id());
  }

  // An edit to the studio, the way the editor makes one: a task on its
  // runtime, which publishes the scene's objects -- cameras included -- after.
  void editStudio(const std::function<void()> &change) {
    auto studio = _scenes->findRuntimeForSceneId(studioId());
    ASSERT_NE(studio, nullptr);
    ASSERT_TRUE(studio->runTaskSync([&](PhScene &) { change(); }));
  }

  // One step of each runtime, then what an output on the canvas does: draw
  // it. Nothing ever renders the studio but its own runtime.
  void frame() {
    auto studio = _scenes->findRuntimeForSceneId(studioId());
    auto show = _scenes->findRuntimeForSceneId(_scenes->getSceneId(kShowPath));
    ASSERT_NE(studio, nullptr);
    ASSERT_NE(show, nullptr);
    studio->update();
    if (auto board =
            _scenes->findRuntimeForSceneId(_scenes->getSceneId(kBoardPath)))
      board->update();
    show->update();

    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = gs->device()->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    _show->renderCanvases(*cb);
    cb->submit(/*waitForIdle=*/true);
  }

  void frames(int count) {
    for (int i = 0; i < count; ++i)
      frame();
  }

  // What the layer shows, or null before it shows anything.
  static std::shared_ptr<const PhImage>
  pictureOf(const PhCameraSourceLayerComponent *layer) {
    auto *texture = layer->providedTexture();
    return texture ? texture->acquireImage() : nullptr;
  }

  // A ball so close to the camera that it fills the whole frame.
  void fillTheFrame() {
    editStudio([&] {
      auto ball = std::make_shared<PhMesh3dResource>(
          PhPrimitiveMesh3d::makeSphereGeometry(1.0f, 24, 16));
      auto material = std::make_shared<PhUnlitMaterial3dResource>();
      material->setBaseColor(kRed);
      _keepAlive.push_back(ball);
      _keepAlive.push_back(material);
      auto *node =
          _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Wall"));
      node->transform().setPosition({0.0f, 0.0f, -1.5f});
      auto mesh = std::make_shared<PhMeshComponent3d>();
      mesh->setMesh(PhRef<PhMesh3dResource>(ball));
      node->addComponent(std::move(mesh));
      auto renderer = std::make_shared<PhMeshRendererComponent3d>();
      renderer->setMaterialAt(0, material);
      node->addComponent(std::move(renderer));
    });
  }

  bool canvasImage(PhImage &image) {
    auto master = _canvas->sharedGpuTexture();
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

bool PhCameraSourceRender::_engineReady = false;

} // namespace

// The camera's picture, at the camera's resolution and cropped to the layer's
// shape, the right way up -- on the layer and on the canvas that carries it --
// with nothing rendering the 3D scene but its own runtime.
TEST_F(PhCameraSourceRender, TheLayerShowsTheCameraAtItsOwnResolution) {
  point(_layer);
  frames(4);

  auto picture = pictureOf(_layer);
  if (!picture)
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(picture->isValid());
  // The camera's width, and as much of its height as a 2:1 layer keeps.
  EXPECT_EQ(picture->width(), kCameraSide);
  EXPECT_EQ(picture->height(), kCameraSide / 2);

  const int px = picture->width() / 2;
  EXPECT_GT(picture->getPixel(px, picture->height() / 4).r, 0.5f)
      << "the ball above the middle is not at the top";
  EXPECT_LT(picture->getPixel(px, picture->height() * 3 / 4).r, 0.1f)
      << "the bottom of the picture is not empty";

  PhImage canvas;
  ASSERT_TRUE(canvasImage(canvas));
  const int x = kLayerWidth / 2;
  EXPECT_GT(canvas.getPixel(x, kLayerHeight / 4).r, 0.5f)
      << "the canvas shows the picture upside down";
  EXPECT_LT(canvas.getPixel(x, kLayerHeight * 3 / 4).r, 0.1f);
}

// The camera's node names it as well as the camera does: what dragging the
// camera from the other scene's outliner, or a remote tool that has the node,
// gives the layer.
TEST_F(PhCameraSourceRender, TheCamerasNodeNamesItToo) {
  _layer->setSourceCamera(_camera->node()->id());
  frames(4);

  auto picture = pictureOf(_layer);
  if (!picture)
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(picture->isValid());
  EXPECT_GT(picture->getPixel(picture->width() / 2, picture->height() / 4).r,
            0.5f)
      << "the node's camera is the one shown";
}

// ⚠️ Where the camera sees nothing, the layer is transparent: it is one layer
// among others on the canvas, as a render texture shown by a sprite is. The
// studio is cleared to opaque black, and that must not come with it.
TEST_F(PhCameraSourceRender, WhereTheCameraSeesNothingTheLayerIsClear) {
  point(_layer);
  frames(4);

  auto picture = pictureOf(_layer);
  if (!picture)
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(picture->isValid());
  const int x = picture->width() / 2;
  EXPECT_GT(picture->getPixel(x, picture->height() / 4).a, 0.9f)
      << "the ball itself is not opaque";
  EXPECT_LT(picture->getPixel(x, picture->height() * 3 / 4).a, 0.1f)
      << "the empty part of the picture is not transparent";
}

TEST_F(PhCameraSourceRender, TheBackgroundIsPartOfThePictureWhenAskedFor) {
  editStudio([&] { _studio->setClearColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f)); });
  point(_layer);
  frames(4);
  auto picture = pictureOf(_layer);
  if (!picture)
    GTEST_SKIP() << "offscreen render unavailable";
  const auto bottom = [&] {
    return picture->getPixel(picture->width() / 2, picture->height() * 3 / 4);
  };
  EXPECT_LT(bottom().a, 0.1f);
  _layer->setShowBackground(true);
  frames(4);
  picture = pictureOf(_layer);
  ASSERT_NE(picture, nullptr);
  EXPECT_GT(bottom().a, 0.9f);
  EXPECT_GT(bottom().b, 0.5f);
  EXPECT_LT(bottom().r, 0.1f);
}

// ⚠️ The picture's edges are anti-aliased against nothing, and what they blend
// with is how much of the pixel the ball covers, never its colour: a layer
// is composited with straight alpha, so an edge darkened towards the
// transparent black around it shows as a black rim over whatever is beneath.
TEST_F(PhCameraSourceRender, TheBallsEdgeIsNotDarkenedByTheEmptinessAroundIt) {
  point(_layer);
  // Drawn at the layer's size, for enough of an edge to look at.
  _layer->setResolutionMode(
      PhCameraSourceLayerComponent::ResolutionMode::Layer);
  _layer->layer()->setSize({kLayerWidth * 4, kLayerHeight * 4});
  frames(4);

  auto *texture = _layer->providedTexture();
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

// The camera's anti-aliasing decides how the ball's edge comes out. With none,
// the scene pass is single-sampled and nothing smooths the picture after it,
// so every pixel is all ball or none of it. FXAA smooths the finished picture;
// MSAA samples the edge's coverage. Either leaves partly covered pixels.
TEST_F(PhCameraSourceRender, TheCamerasAntiAliasingDecidesTheEdge) {
  using AntiAliasing = PhCameraComponent3d::AntiAliasing;
  point(_layer);
  _layer->setResolutionMode(
      PhCameraSourceLayerComponent::ResolutionMode::Layer);
  _layer->layer()->setSize({kLayerWidth * 4, kLayerHeight * 4});
  frames(4);
  if (!_layer->providedTexture())
    GTEST_SKIP() << "offscreen render unavailable";

  auto edgesWith = [&](AntiAliasing mode) {
    editStudio([&] { _camera->setAntiAliasing(mode); });
    frames(4);
    auto picture = _layer->providedTexture()->acquireImage();
    EXPECT_TRUE(picture && picture->isValid());
    if (!picture || !picture->isValid())
      return -1;
    const PhColor inside =
        picture->getPixel(picture->width() / 2, picture->height() / 4);
    EXPECT_GT(inside.a, 0.9f) << "the ball is not where it is expected";
    EXPECT_GT(inside.r, 0.5f) << "the ball is not red";
    int edges = 0;
    for (int y = 0; y < picture->height(); ++y)
      for (int x = 0; x < picture->width(); ++x)
        if (const float a = picture->getPixel(x, y).a; a > 0.01f && a < 0.99f)
          ++edges;
    return edges;
  };

  EXPECT_EQ(edgesWith(AntiAliasing::None), 0)
      << "the edge was smoothed with no anti-aliasing";
  EXPECT_GT(edgesWith(AntiAliasing::FXAA), 0) << "FXAA did not smooth it";
  EXPECT_GT(edgesWith(AntiAliasing::MSAA4x), 0) << "MSAA did not smooth it";
  // And back to a single sample: the multisampled targets go with it.
  EXPECT_EQ(edgesWith(AntiAliasing::None), 0)
      << "the multisampled pass outlived the setting";
}

// ⚠️ MSAA resolves the premultiplied scene colour, so an edge pixel is part
// ball and part nothing -- never part black. Averaged straight, the transparent
// black around the ball would darken its rim over whatever is beneath.
TEST_F(PhCameraSourceRender, AnMsaaEdgeIsNotDarkenedByTheEmptinessAroundIt) {
  point(_layer);
  _layer->setResolutionMode(
      PhCameraSourceLayerComponent::ResolutionMode::Layer);
  _layer->layer()->setSize({kLayerWidth * 4, kLayerHeight * 4});
  editStudio([&] {
    _camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::MSAA4x);
  });
  frames(4);

  auto *texture = _layer->providedTexture();
  if (!texture)
    GTEST_SKIP() << "offscreen render unavailable";
  auto picture = texture->acquireImage();
  ASSERT_TRUE(picture && picture->isValid());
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

// ⚠️ The layer's shape is not written back to the camera: the camera may be
// shown somewhere else at another one, and changing it every frame would be a
// property change every frame.
TEST_F(PhCameraSourceRender, TheCameraKeepsItsOwnResolution) {
  point(_layer);
  _layer->setResolutionMode(
      PhCameraSourceLayerComponent::ResolutionMode::Layer);
  frames(4);
  EXPECT_EQ(_camera->resolution(), PhVector2i(kCameraSide, kCameraSide));
  EXPECT_FLOAT_EQ(_camera->aspectRatio(), 1.0f);
}

// At the camera's resolution, the layer's size is only how large the picture
// is shown: the picture follows the camera instead.
TEST_F(PhCameraSourceRender, AtTheCamerasResolutionThePictureFollowsIt) {
  point(_layer);
  frames(4);
  if (!pictureOf(_layer))
    GTEST_SKIP() << "offscreen render unavailable";

  _layer->layer()->setSize({kLayerWidth * 2, kLayerHeight * 2});
  frames(4);
  auto picture = pictureOf(_layer);
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->width(), kCameraSide) << "the layer's size was taken";
  EXPECT_EQ(picture->height(), kCameraSide / 2);

  editStudio(
      [&] { _camera->setResolution({kCameraSide * 2, kCameraSide * 2}); });
  frames(4);
  picture = pictureOf(_layer);
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->width(), kCameraSide * 2)
      << "the camera's new resolution was not taken";
  EXPECT_EQ(picture->height(), kCameraSide);
}

// Fill crops the frame to the layer; Fit shows the whole frame and leaves the
// rest of the layer empty, so what is beneath shows there.
TEST_F(PhCameraSourceRender, FitShowsTheWholeFrameBetweenEmptyBars) {
  point(_layer);
  fillTheFrame();
  frames(4);
  if (!pictureOf(_layer))
    GTEST_SKIP() << "offscreen render unavailable";

  PhImage canvas;
  ASSERT_TRUE(canvasImage(canvas));
  const int middle = kLayerHeight / 2;
  EXPECT_GT(canvas.getPixel(2, middle).r, 0.5f) << "Fill left the side empty";

  _layer->setFitMode(PhCameraSourceLayerComponent::FitMode::Fit);
  frames(4);
  auto picture = pictureOf(_layer);
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->width(), kCameraSide) << "not the whole frame";
  EXPECT_EQ(picture->height(), kCameraSide);
  // A square frame in a 2:1 layer: the middle half.
  const PhRectf content = _layer->contentRect();
  EXPECT_FLOAT_EQ(content.x(), 0.25f);
  EXPECT_FLOAT_EQ(content.width(), 0.5f);
  EXPECT_FLOAT_EQ(content.height(), 1.0f);

  ASSERT_TRUE(canvasImage(canvas));
  EXPECT_GT(canvas.getPixel(kLayerWidth / 2, middle).r, 0.5f)
      << "the frame is not in the middle";
  EXPECT_LT(canvas.getPixel(2, middle).r, 0.1f) << "the left bar is not empty";
  EXPECT_LT(canvas.getPixel(kLayerWidth - 3, middle).r, 0.1f)
      << "the right bar is not empty";
}

// Stretch shows the whole frame over the whole layer.
TEST_F(PhCameraSourceRender, StretchShowsTheWholeFrameOverTheWholeLayer) {
  point(_layer);
  fillTheFrame();
  _layer->setFitMode(PhCameraSourceLayerComponent::FitMode::Stretch);
  frames(4);
  auto picture = pictureOf(_layer);
  if (!picture)
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(picture->width(), kCameraSide);
  EXPECT_EQ(picture->height(), kCameraSide);
  EXPECT_EQ(_layer->contentRect(), PhRectf(0.0f, 0.0f, 1.0f, 1.0f));

  PhImage canvas;
  ASSERT_TRUE(canvasImage(canvas));
  EXPECT_GT(canvas.getPixel(2, kLayerHeight / 2).r, 0.5f)
      << "the frame does not reach the layer's side";
}

// At the layer's resolution, each fit asks for the pixels it covers.
TEST_F(PhCameraSourceRender,
       AtTheLayersResolutionEachFitIsSizedToWhatItCovers) {
  point(_layer);
  _layer->setResolutionMode(
      PhCameraSourceLayerComponent::ResolutionMode::Layer);
  EXPECT_EQ(_layer->pictureWidth(), kLayerWidth);
  EXPECT_EQ(_layer->pictureHeight(), kLayerHeight);

  _layer->setFitMode(PhCameraSourceLayerComponent::FitMode::Fit);
  EXPECT_EQ(_layer->pictureWidth(), kLayerHeight) << "not the letterbox";
  EXPECT_EQ(_layer->pictureHeight(), kLayerHeight);

  // As many pixels as the layer, in the frame's shape.
  _layer->setFitMode(PhCameraSourceLayerComponent::FitMode::Stretch);
  EXPECT_EQ(_layer->pictureWidth(), _layer->pictureHeight());
  EXPECT_NEAR(_layer->pictureWidth() * _layer->pictureHeight(),
              kLayerWidth * kLayerHeight, kLayerWidth);
}

// Two layers of one size on one camera are one picture, drawn once.
TEST_F(PhCameraSourceRender, LayersOfOneSizeShareOneFeed) {
  point(_layer);
  point(addLayer(_canvasNode));
  frames(3);
  EXPECT_EQ(PhCameraFeed::forScene(studioId()).size(), 1u);
}

// At the layer's resolution, a layer that grows asks for a new picture at the
// new size, and the old one goes once nothing shows it.
TEST_F(PhCameraSourceRender, AResizedLayerGetsAPictureOfItsNewSize) {
  point(_layer);
  _layer->setResolutionMode(
      PhCameraSourceLayerComponent::ResolutionMode::Layer);
  frames(4);
  if (!_layer->providedTexture())
    GTEST_SKIP() << "offscreen render unavailable";

  _layer->layer()->setSize({kLayerWidth * 2, kLayerHeight * 2});
  frames(4);
  auto *texture = _layer->providedTexture();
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
TEST_F(PhCameraSourceRender, EveryCameraIsOfferedBeforeAnythingIsChosen) {
  frames(1); // the studio publishes its objects as it steps
  const std::string options = _layer->sourceCameraOptions();
  EXPECT_NE(options.find(_camera->id() + "\tStudio / Stage Cam"),
            std::string::npos)
      << options;
}

// A camera no open scene has shows nothing, rather than something stale.
TEST_F(PhCameraSourceRender, AnUnknownCameraShowsNothing) {
  _layer->setSourceCamera("not-a-camera");
  frames(3);
  EXPECT_EQ(_layer->providedTexture(), nullptr);
}

// Choosing another camera moves the layer to it.
TEST_F(PhCameraSourceRender, AnotherCameraIsAnotherPicture) {
  point(_layer);
  frames(4);
  if (!_layer->providedTexture())
    GTEST_SKIP() << "offscreen render unavailable";

  // Looking the other way: the ball is behind it, so the picture is empty.
  PhCameraComponent3d *backCamera = nullptr;
  editStudio([&] {
    auto *backNode =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Back Cam"));
    auto back = std::make_shared<PhCameraComponent3d>();
    back->setResolution({kCameraSide, kCameraSide});
    back->setPerspective(60.0f, 0.1f, 100.0f);
    backCamera = back.get();
    backNode->addComponent(std::move(back));
    backNode->transform().lookAt(PhVector3f(0.0f, 0.0f, 1.0f));
  });

  _layer->setSourceCamera(backCamera->id());
  frames(4);
  auto *texture = _layer->providedTexture();
  ASSERT_NE(texture, nullptr);
  auto picture = texture->acquireImage();
  ASSERT_TRUE(picture);
  EXPECT_LT(picture->getPixel(picture->width() / 2, picture->height() / 4).r,
            0.1f)
      << "still showing the first camera";
}

// What is sent to a projector: the scene from where it stands, through its
// lens, shift and all. A ball placed by that lens has to come out at that
// pixel.
TEST_F(PhCameraSourceRender, ALayerShowsWhatAProjectorWouldThrow) {
  PhProjectorComponent3d *projector = nullptr;
  PhCameraIntrinsics lens;
  lens.width = kLayerWidth;
  lens.height = kLayerHeight;
  lens.fx = lens.fy = static_cast<float>(kLayerWidth);
  lens.cx = 0.5f * kLayerWidth;
  lens.cy = 0.8f * kLayerHeight; // shifted, as a projector's is
  editStudio([&] {
    auto ball = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(0.12f, 24, 16));
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(kRed);
    _keepAlive.push_back(ball);
    _keepAlive.push_back(material);
    auto *target =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Target"));
    target->transform().setPosition({0.0f, 0.0f, 3.0f}); // straight ahead of it
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(ball));
    target->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    target->addComponent(std::move(renderer));

    auto *node =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
    auto component = std::make_shared<PhProjectorComponent3d>();
    projector = component.get();
    node->addComponent(std::move(component));
    projector->setIntrinsics(lens);
  });
  frames(2);
  ASSERT_TRUE(PhCameraFeed::findCamera(projector->id()).has_value())
      << "a projector is offered like a camera";
  _layer->setSourceCamera(projector->id());
  frames(6);

  const auto picture = pictureOf(_layer);
  ASSERT_NE(picture, nullptr);
  ASSERT_EQ(picture->width(), kLayerWidth);
  // Straight ahead is the lens's centre, not the picture's.
  const int x = static_cast<int>(lens.cx);
  const int y = static_cast<int>(lens.cy);
  const PhColor there = picture->getPixel(x, y);
  EXPECT_GT(there.r, 0.8f);
  EXPECT_LT(there.g, 0.2f);
  const PhColor middle = picture->getPixel(x, kLayerHeight / 2);
  EXPECT_LT(middle.r, 0.2f) << "the shift was not taken";
}

// A projector in a scene is a preview of the real one. The picture sent to the
// real one must not have the preview in it, or what it throws lights itself.
TEST_F(PhCameraSourceRender, AProjectorsPictureHasNoPreviewOfItsLightInIt) {
  PhProjectorComponent3d *projector = nullptr;
  editStudio([&] {
    auto ball = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(4.0f, 32, 16));
    auto material = std::make_shared<PhLitMaterial3dResource>();
    _keepAlive.push_back(ball);
    _keepAlive.push_back(material);
    auto *wall =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Wall"));
    // Filling the view, its outside towards the camera and the projector.
    wall->transform().setPosition({0.0f, 0.0f, 7.0f});
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(ball));
    wall->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    wall->addComponent(std::move(renderer));

    auto *node =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
    auto component = std::make_shared<PhProjectorComponent3d>();
    projector = component.get();
    node->addComponent(std::move(component));
    // A preview only shows what it is given to throw.
    auto white = std::make_shared<PhImage>(4, 4, PhPixelFormat::RGBA8);
    white->fill(255, 255, 255, 255);
    auto image = std::make_shared<PhImageTextureResource>();
    image->enable();
    image->pushImage(white);
    image->update();
    _keepAlive.push_back(image);
    projector->setTexture(PhRef<PhTextureResource>(image));
    projector->setIntensity(0.0f);
    node->transform().lookAt(PhVector3f(0.0f, 0.0f, 1.0f));
    _camera->node()->transform().lookAt(PhVector3f(0.0f, 0.0f, 1.0f));
  });
  point(_layer);
  frames(6);
  const auto cameraDark = pictureOf(_layer);
  ASSERT_NE(cameraDark, nullptr);
  const PhColor cameraBefore =
      cameraDark->getPixel(cameraDark->width() / 2, cameraDark->height() / 2);

  _layer->setSourceCamera(projector->id());
  frames(6);
  const auto dark = pictureOf(_layer);
  ASSERT_NE(dark, nullptr);
  const PhColor without = dark->getPixel(dark->width() / 2, dark->height() / 2);

  editStudio([&] { projector->setIntensity(40.0f); });

  // A camera does see it: there is a preview here to leave out. Both are looked
  // at through new feeds, each owed a frame of the scene as it is now.
  point(_layer);
  frames(6);
  const auto cameraBright = pictureOf(_layer);
  ASSERT_NE(cameraBright, nullptr);
  EXPECT_GT(
      cameraBright
          ->getPixel(cameraBright->width() / 2, cameraBright->height() / 2)
          .r,
      cameraBefore.r + 0.1f);

  _layer->setSourceCamera(projector->id());
  frames(6);
  const auto bright = pictureOf(_layer);
  ASSERT_NE(bright, nullptr);
  const PhColor with =
      bright->getPixel(bright->width() / 2, bright->height() / 2);
  EXPECT_GT(with.r, 0.1f) << "the wall is in front of it";
  EXPECT_NEAR(with.r, without.r, 0.02f);
  EXPECT_NEAR(with.g, without.g, 0.02f);
  EXPECT_NEAR(with.b, without.b, 0.02f);
}

// A 2D scene's camera is shown the same way: its own runtime draws the feed,
// cropped to the layer's shape as a 3D camera's is.
TEST_F(PhCameraSourceRender, ALayerShowsA2dCamera) {
  // Sees [-1, 1] both ways, square; a red unit square over the upper middle
  // (x in [-0.5, 0.5], y in [0, 1]) on black.
  auto board = std::make_shared<PhScene2d>();
  board->setName("Board");
  auto *cameraNode = board->createNode("Board Cam");
  auto camera = std::make_shared<PhCameraComponent2d>();
  camera->setSize(1.0f);
  camera->setResolution({kCameraSide, kCameraSide});
  camera->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto *camera2d = camera.get();
  cameraNode->addComponent(std::move(camera));

  PhImage image(8, 8, PhPixelFormat::RGBA8);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      image.setPixel(x, y, kRed);
  auto red = std::make_shared<PhImageTextureResource>();
  red->pushImage(std::make_shared<PhImage>(std::move(image)));
  red->update();
  _keepAlive.push_back(red);
  auto *spriteNode = board->createNode("Card");
  spriteNode->setPosition({0.0f, 0.5f});
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  sprite->setPixelsPerUnit(8.0f);
  sprite->setTexture(PhRef<PhTextureResource>(red));
  spriteNode->addComponent(std::move(sprite));

  ASSERT_TRUE(_scenes->registerScene(kBoardPath, board));
  ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kBoardPath)));

  // Offered with the 3D ones, and by its node too.
  const auto offered = PhCameraFeed::findCamera(cameraNode->id());
  ASSERT_TRUE(offered);
  EXPECT_EQ(offered->cameraId, camera2d->id());
  EXPECT_EQ(offered->label, "Board / Board Cam");
  EXPECT_EQ(offered->width, kCameraSide);

  _layer->setSourceCamera(cameraNode->id());
  frames(4);
  auto picture = pictureOf(_layer);
  if (!picture)
    GTEST_SKIP() << "offscreen render unavailable";
  // The camera's width and the middle half of its height (a 2:1 layer).
  ASSERT_EQ(picture->width(), kCameraSide);
  ASSERT_EQ(picture->height(), kCameraSide / 2);
  // The crop shows y in [-0.5, 0.5]: the card is the whole upper half, and
  // its top row too -- uncropped, y = 0.75 would be above the card.
  const int mid = kCameraSide / 2;
  EXPECT_GT(picture->getPixel(mid, 1).r, 0.5f) << "not cropped to the layer";
  EXPECT_GT(picture->getPixel(mid, kCameraSide / 8).r, 0.5f);
  EXPECT_LT(picture->getPixel(mid, kCameraSide * 3 / 8).r, 0.1f)
      << "the lower half is not empty";
  EXPECT_LT(picture->getPixel(2, kCameraSide / 8).r, 0.1f)
      << "the card is wider than a unit";

  PhImage canvas;
  ASSERT_TRUE(canvasImage(canvas));
  EXPECT_GT(canvas.getPixel(kLayerWidth / 2, kLayerHeight / 4).r, 0.5f)
      << "the canvas shows the picture upside down";
  EXPECT_LT(canvas.getPixel(kLayerWidth / 2, kLayerHeight * 3 / 4).r, 0.1f);
}

// Nothing in either scene moves, so neither is drawn: the canvas goes by the
// pictures the camera's scene draws, not by there being a camera.
TEST_F(PhCameraSourceRender, ACanvasShowingAStillSceneStandsStill) {
  auto shown = std::make_shared<PhRenderTextureResource>();
  shown->setSize(kLayerWidth, kLayerHeight);
  _keepAlive.push_back(shown);
  _canvas->setTargetTexture(shown);
  point(_layer);
  auto studio = _scenes->findRuntimeForSceneId(studioId());
  auto show = _scenes->findRuntimeForSceneId(_scenes->getSceneId(kShowPath));
  const auto step = [&](int count) {
    for (int i = 0; i < count; ++i) {
      studio->update();
      show->update();
    }
  };
  const auto drawnAt = [&] {
    std::lock_guard lock(PhGpuServer::renderMutex());
    const PhGpuTexture *color = shown->colorTarget();
    return color ? color->contentStamp().timeNs : 0;
  };
  step(8);
  if (!pictureOf(_layer))
    GTEST_SKIP() << "offscreen render unavailable";
  const int64_t settled = drawnAt();
  ASSERT_NE(settled, 0);
  const int row = kLayerHeight / 4;
  ASSERT_GT(shown->acquireImage()->getPixel(kLayerWidth / 2, row).r, 0.5f);
  step(5);
  EXPECT_EQ(drawnAt(), settled) << "drawn again though nothing moved";

  // In the very step the camera's scene is drawn again.
  editStudio([&] { _camera->node()->transform().setPosition({50, 0, 0}); });
  step(1);
  const int64_t moved = drawnAt();
  EXPECT_NE(moved, settled);
  EXPECT_LT(shown->acquireImage()->getPixel(kLayerWidth / 2, row).r, 0.1f);
  step(8);
  const int64_t rested = drawnAt();
  step(5);
  EXPECT_EQ(drawnAt(), rested);

  editStudio([&] { _camera->node()->transform().setPosition({0, 0, 0}); });
  step(8);
  ASSERT_GT(shown->acquireImage()->getPixel(kLayerWidth / 2, row).r, 0.5f);
  // And with the scene gone there is nothing to show.
  _scenes->unregisterScene(kStudioPath);
  studio.reset();
  for (int i = 0; i < 4; ++i)
    show->update();
  EXPECT_LT(shown->acquireImage()->getPixel(kLayerWidth / 2, row).r, 0.1f);
}

// A screen in the scene its picture is of, as one on a stage is: drawn until
// the picture on it is right, and no longer.
TEST_F(PhCameraSourceRender, ASceneShowingItsOwnPicturesComesToRest) {
  auto texture = std::make_shared<PhRenderTextureResource>();
  texture->setSize(kCameraSide, kCameraSide);
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColorMap(texture);
  auto ball = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(1.0f, 24, 16));
  _keepAlive.insert(_keepAlive.end(), {texture, material, ball});
  editStudio([&] {
    auto *node =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Screen"));
    node->transform().setPosition({0.0f, -1.5f, -6.0f});
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(ball));
    node->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
    _camera->setTargetTexture(texture);
  });
  auto feed = PhCameraFeed::acquire(studioId(), _camera->id(), kCameraSide,
                                    kCameraSide);
  auto studio = _scenes->findRuntimeForSceneId(studioId());
  for (int i = 0; i < 10; ++i)
    studio->update();
  if (!feed->hasFrame())
    GTEST_SKIP() << "offscreen render unavailable";
  const uint64_t settled = feed->frameCount();
  EXPECT_GT(settled, 1u) << "the screen has a picture one step after";
  for (int i = 0; i < 5; ++i)
    studio->update();
  EXPECT_EQ(feed->frameCount(), settled);
}

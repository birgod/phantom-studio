#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhCanvasSourceLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <memory>

#include <gtest/gtest.h>

// A mapping canvas shows another canvas of the same scene through a layer, so
// the routing is a canvas name and the whole of it is visible in one viewport.
// These check that the reference actually carries pixels, that canvases are
// drawn after the ones they show -- the one thing that is easy to get wrong
// and only shows once something moves -- and that a loop shows nothing rather
// than sampling a texture while rendering into it.
namespace {

constexpr const char *kScenePath = "scenes/show.scene";
constexpr int kSize = 32;
constexpr PhColor kFill{1.0f, 0.0f, 0.0f, 1.0f};

class PhCanvasSourceRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;
  std::shared_ptr<PhSceneComposite> _scene;
  PhLayer *_canvasNode = nullptr;
  PhLayer *_mappingNode = nullptr;
  PhCanvasSourceLayerComponent *_source = nullptr;
  PhRendererLayerComponent *_fill = nullptr;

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
    _scene = std::make_shared<PhSceneComposite>();

    // The mapping surface comes first in the hierarchy on purpose: it shows
    // "Main", so it has to render after it whatever order they were made in.
    _mappingNode =
        _scene->rootLayer()->addChild(std::make_unique<PhLayer>("Projector L"));
    _mappingNode->setSize(
        {static_cast<float>(kSize), static_cast<float>(kSize)});
    _mappingNode->addComponent(std::make_shared<PhCanvasLayerComponent>());

    // The content: a canvas with something on it.
    _canvasNode =
        _scene->rootLayer()->addChild(std::make_unique<PhLayer>("Main"));
    _canvasNode->setSize(
        {static_cast<float>(kSize), static_cast<float>(kSize)});
    _canvasNode->addComponent(std::make_shared<PhCanvasLayerComponent>());

    auto *fill = _canvasNode->addChild(std::make_unique<PhLayer>("Fill"));
    fill->setSize({static_cast<float>(kSize), static_cast<float>(kSize)});
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    renderer->setTint(kFill);
    _fill = renderer.get();
    fill->addComponent(std::move(renderer));

    // Size left unchosen on purpose: the layer fills its parent, and content
    // may then size it to itself. Setting it here would be choosing, which is
    // exactly what stops the fit.
    auto *layer = _mappingNode->addChild(std::make_unique<PhLayer>("Layer"));
    auto source = std::make_shared<PhCanvasSourceLayerComponent>();
    _source = source.get();
    layer->addComponent(std::move(source));
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());

    ASSERT_TRUE(_scenes->registerScene(kScenePath, _scene));
    // updateContent runs on loaded objects: a stopped scene still shows a
    // picture, but an unloaded one has nothing to show yet.
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kScenePath)));
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _scenes->unregisterScene(kScenePath);
    _scene.reset();
  }

  // One frame as the runtime runs it for an output's render request: draw
  // every canvas in dependency order, then let content catch up.
  void renderFrame() {
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    ASSERT_NE(gs, nullptr);
    auto cb = gs->device()->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    _scene->beginRenderEpoch();
    _scene->renderCanvases(*cb);
    cb->submit(/*waitForIdle=*/true);
    step();
  }

  // A layer on `canvas` showing the canvas named `name`.
  PhCanvasSourceLayerComponent *addLayer(PhLayer *canvas,
                                         const std::string &name) {
    auto *layer = canvas->addChild(std::make_unique<PhLayer>("Layer " + name));
    auto source = std::make_shared<PhCanvasSourceLayerComponent>();
    auto *raw = source.get();
    layer->addComponent(std::move(source));
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    raw->setSourceCanvas(name);
    return raw;
  }

  PhGpuTexture &masterOf(PhLayer *node) {
    auto *canvas = node->getComponent<PhCanvasLayerComponent>();
    EXPECT_NE(canvas, nullptr);
    auto texture = canvas->sharedGpuTexture();
    EXPECT_NE(texture, nullptr) << node->name() << " never rendered";
    return *texture;
  }

  void step() {
    auto runtime =
        _scenes->findRuntimeForSceneId(_scenes->getSceneId(kScenePath));
    ASSERT_NE(runtime, nullptr);
    ASSERT_TRUE(runtime->runTaskSync([](PhScene &) {}));
    runtime->update();
  }

  static PhColor centrePixelOf(PhGpuTexture &texture) {
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    EXPECT_NE(gs, nullptr);
    auto cb = gs->device()->acquireCommandBuffer();
    EXPECT_TRUE(cb && cb->isValid());
    PhImage image(kSize, kSize, PhImage::Format::RGBA8);
    EXPECT_TRUE(phDownload8Bits(*cb, texture, image.data()));
    cb->submit(/*waitForIdle=*/true);
    return image.getPixel(kSize / 2, kSize / 2);
  }
};

bool PhCanvasSourceRender::_engineReady = false;

} // namespace

// Naming the canvas is the whole of the routing, and no viewport has to be
// open on either one.
TEST_F(PhCanvasSourceRender, NamingACanvasBringsItsPixelsAcross) {
  _source->setSourceCanvas("Main");
  renderFrame();
  step();

  PhTextureResource *texture = _source->providedTexture();
  ASSERT_NE(texture, nullptr) << "the source resolved to nothing";
  PhGpuTexture *gpu = texture->gpuTexture();
  ASSERT_NE(gpu, nullptr) << "the canvas drew but the source shows nothing";

  const PhColor pixel = centrePixelOf(*gpu);
  EXPECT_NEAR(pixel.r, kFill.r, 0.02f);
  EXPECT_NEAR(pixel.g, kFill.g, 0.02f);
  EXPECT_NEAR(pixel.b, kFill.b, 0.02f);
}

// And the mapping canvas really carries it: with an output on it, this is the
// picture that leaves the machine.
TEST_F(PhCanvasSourceRender, TheMappingCanvasCarriesTheSourcePicture) {
  _source->setSourceCanvas("Main");
  renderFrame();
  renderFrame();

  EXPECT_NEAR(centrePixelOf(masterOf(_mappingNode)).r, kFill.r, 0.02f)
      << "the mapping canvas is not showing it";
}

// ⚠️ A canvas renders after the canvases it shows, whatever the hierarchy
// says. Backwards costs a frame of lag that only shows once something moves.
TEST_F(PhCanvasSourceRender, ACanvasRendersAfterTheCanvasesItShows) {
  _source->setSourceCanvas("Main");
  const auto order = _scene->canvasRenderOrder();
  ASSERT_EQ(order.size(), 2u);
  EXPECT_EQ(order.front(), _canvasNode);
  EXPECT_EQ(order.back(), _mappingNode);

  const auto hierarchy = _scene->canvases();
  EXPECT_EQ(hierarchy.front(), _mappingNode)
      << "the render order must not reorder what the viewport draws";
}

// ⚠️ A canvas is referred to by id, so two canvases of one name stay two. The
// case that broke: a new canvas is called "Canvas", so a mapping canvas and
// its content can easily share the name -- and resolving it by name found the
// mapping canvas first, which then refused to show itself.
TEST_F(PhCanvasSourceRender, ACanvasSharingTheMappingsNameStillShows) {
  _canvasNode->setName("Projector L");
  _source->setSourceCanvas(_canvasNode->id());
  renderFrame();
  step();

  PhTextureResource *texture = _source->providedTexture();
  ASSERT_NE(texture, nullptr);
  ASSERT_NE(texture->gpuTexture(), nullptr)
      << "the layer resolved to its own canvas";
  EXPECT_NEAR(centrePixelOf(*texture->gpuTexture()).r, kFill.r, 0.02f);
}

// A scene saved before ids holds the name. It resolves -- never to the canvas
// the layer is drawn into, which is the one it cannot mean -- and is replaced
// by the id it resolved to, so the next save stores that.
TEST_F(PhCanvasSourceRender, AnOldNameIsResolvedAndBecomesTheId) {
  _canvasNode->setName("Projector L");
  _source->setSourceCanvas("Projector L");
  renderFrame();
  step();

  EXPECT_EQ(_source->sourceCanvas(), _canvasNode->id())
      << "the name was not replaced by the id of the canvas it meant";
  PhTextureResource *texture = _source->providedTexture();
  ASSERT_NE(texture, nullptr);
  ASSERT_NE(texture->gpuTexture(), nullptr);
  EXPECT_NEAR(centrePixelOf(*texture->gpuTexture()).r, kFill.r, 0.02f);
}

// Renaming the canvas shown is a rename, not a reconnection.
TEST_F(PhCanvasSourceRender, RenamingTheShownCanvasKeepsTheRouting) {
  _source->setSourceCanvas(_canvasNode->id());
  renderFrame();
  step();
  _canvasNode->setName("Content");
  renderFrame();
  step();

  EXPECT_EQ(_source->sourceCanvasLayer(), _canvasNode);
  PhTextureResource *texture = _source->providedTexture();
  ASSERT_NE(texture, nullptr);
  ASSERT_NE(texture->gpuTexture(), nullptr) << "the rename cut the routing";
}

// The dropdown stores the id and shows the name; where names repeat, the size
// tells the choices apart.
TEST_F(PhCanvasSourceRender, TheChoicesShowNamesAndStoreIds) {
  _canvasNode->setName("Projector L");
  const std::string options = _source->sourceCanvasOptions();
  EXPECT_NE(options.find(_canvasNode->id() + "\tProjector L (32x32)"),
            std::string::npos)
      << options;
  EXPECT_EQ(options.find(_mappingNode->id()), std::string::npos)
      << "the layer's own canvas was offered";
}

// Naming nothing is not an error -- a mapping being rigged has no source yet.
TEST_F(PhCanvasSourceRender, NoSourceIsEmptyRatherThanBroken) {
  step();
  PhTextureResource *texture = _source->providedTexture();
  EXPECT_TRUE(texture == nullptr || texture->gpuTexture() == nullptr);
}

// ⚠️ And a source with no picture draws nothing. It used to draw the renderer's
// white fallback, so a movie that was not playing yet -- or a mapping still
// being rigged -- was a white rectangle on whatever it was layered over.
TEST_F(PhCanvasSourceRender, ASourceWithNoPictureLeavesTheSurfaceAlone) {
  renderFrame();
  const PhColor empty = centrePixelOf(masterOf(_mappingNode));
  EXPECT_LT(empty.r + empty.g + empty.b, 0.05f)
      << "a layer with nothing to show painted over the canvas";

  // The same layer, once it has something.
  _source->setSourceCanvas("Main");
  renderFrame();
  renderFrame();
  EXPECT_GT(centrePixelOf(masterOf(_mappingNode)).r, 0.9f);
}

// A canvas is never offered to itself, nor to a canvas it shows: both are
// loops, and neither is ever what was meant.
TEST_F(PhCanvasSourceRender, LoopsAreNotOffered) {
  _source->setSourceCanvas("Main");
  const std::string options = _source->sourceCanvasOptions();
  EXPECT_NE(options.find("Main"), std::string::npos);
  EXPECT_EQ(options.find("Projector L"), std::string::npos)
      << "a canvas was offered to itself";

  auto *back = addLayer(_canvasNode, "");
  EXPECT_EQ(back->sourceCanvasOptions().find("Projector L"), std::string::npos)
      << "a canvas was offered to one it already shows";
}

// ⚠️ And one typed in anyway shows nothing. A canvas cannot sample the texture
// it is rendering into, and a longer loop has no order to render in.
TEST_F(PhCanvasSourceRender, ALoopShowsNothing) {
  auto *self = addLayer(_mappingNode, "Projector L");
  _source->setSourceCanvas("Main");
  auto *back = addLayer(_canvasNode, "Projector L");
  EXPECT_TRUE(_scene->canvasShows(_mappingNode, _canvasNode));
  EXPECT_TRUE(_scene->canvasShows(_canvasNode, _mappingNode));

  renderFrame();
  renderFrame();

  for (auto *loop : {self, back}) {
    PhTextureResource *texture = loop->providedTexture();
    EXPECT_TRUE(texture == nullptr || texture->gpuTexture() == nullptr)
        << "a looping layer showed a canvas";
  }
}

// Deleting the mapping leaves the content exactly as it was: the reference
// went one way, so there is nothing in the canvas to clean up.
TEST_F(PhCanvasSourceRender, RemovingTheMappingLeavesTheCanvasIntact) {
  _source->setSourceCanvas("Main");
  renderFrame();
  step();
  ASSERT_NE(_source->providedTexture(), nullptr);

  _scene->removeLayerSafe(_mappingNode);
  _mappingNode = nullptr;
  _source = nullptr;
  step();

  auto *canvas = _canvasNode->getComponent<PhCanvasLayerComponent>();
  ASSERT_NE(canvas, nullptr);
  int width = 0, height = 0;
  auto master = canvas->renderToTexture(width, height);
  ASSERT_NE(master, nullptr);
  EXPECT_NEAR(centrePixelOf(*master).r, kFill.r, 0.02f);
}

// A layer takes its content's size when the content arrives -- a picture is
// worth seeing at its own resolution before anyone decides to scale it.
TEST_F(PhCanvasSourceRender, ALayerTakesItsContentsSize) {
  // A canvas of a different size, so the fit has somewhere to move to.
  _canvasNode->setSize({64.0f, 48.0f});
  _source->setSourceCanvas("Main");
  renderFrame();
  step();

  PhLayer *layer = _source->layer();
  ASSERT_NE(layer, nullptr);
  EXPECT_FLOAT_EQ(layer->size().x(), 64.0f);
  EXPECT_FLOAT_EQ(layer->size().y(), 48.0f);
}

// And a size chosen afterwards survives: the same picture arriving again every
// frame is not a reason to undo a decision.
TEST_F(PhCanvasSourceRender, AHandChosenSizeSurvivesTheNextFrames) {
  _canvasNode->setSize({64.0f, 48.0f});
  _source->setSourceCanvas("Main");
  renderFrame();
  step();

  PhLayer *layer = _source->layer();
  ASSERT_NE(layer, nullptr);
  layer->setSize({10.0f, 10.0f});
  renderFrame();
  step();
  step();
  EXPECT_FLOAT_EQ(layer->size().x(), 10.0f)
      << "the fit fought the author on a later frame";
}

// ⚠️ Why whatever reads a canvas master off the runtime's thread records *and*
// submits under PhGpuServer::renderMutex() (PhOutputTarget::present). The
// master is rendered with cycle=true, and SDL binds a cycled texture's backing
// when a pass is recorded, not when it is submitted. So a read recorded after
// the canvas's pass but submitted before it runs first and never sees that
// frame -- with a cycled backing it sees an older one or uninitialized memory.
// That was the Window output's occasional one-frame flash: the window
// composited on the main thread without the lock, in between.
//
// Replayed here on one thread so the order is deterministic. The lock is what
// makes the two threads' record-and-submit indivisible, which is the second
// half: in that order the read does see the frame.
TEST_F(PhCanvasSourceRender, AReadSubmittedBeforeTheCanvasMissesItsFrame) {
  auto *canvas = _canvasNode->getComponent<PhCanvasLayerComponent>();
  ASSERT_NE(canvas, nullptr);
  renderFrame(); // red, fully submitted
  _fill->setTint({0.0f, 1.0f, 0.0f, 1.0f});

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gs, nullptr);
  auto writer = gs->device()->acquireCommandBuffer();
  ASSERT_TRUE(writer && writer->isValid());
  _scene->beginRenderEpoch();
  ASSERT_TRUE(canvas->render(*writer)); // recorded, not yet submitted

  auto master = canvas->sharedGpuTexture();
  ASSERT_NE(master, nullptr);
  const PhColor early = centrePixelOf(*master); // submits and waits
  writer->submit(/*waitForIdle=*/true);

  EXPECT_LT(early.g, 0.5f)
      << "a read submitted before the canvas saw its frame -- if SDL now "
         "orders by recording, the output lock may no longer be needed";
  EXPECT_NEAR(centrePixelOf(*master).g, 1.0f, 0.02f)
      << "recorded and submitted after the canvas, the read sees the frame";
}

// ⚠️ A canvas holds its colour premultiplied, which no other picture a layer
// shows does. White at half on a clear canvas is half white wherever that
// canvas is shown, as it would be drawn there directly.
TEST_F(PhCanvasSourceRender, AClearCanvasShowsWhatIsOnItAsItIs) {
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  auto *source = _canvasNode->getComponent<PhCanvasLayerComponent>();
  source->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  _fill->setTint(white);
  _fill->layer()->setOpacity(0.5f);
  _source->setSourceCanvas("Main");
  renderFrame();
  renderFrame();
  EXPECT_NEAR(centrePixelOf(masterOf(_mappingNode)).r, 0.5f, 0.01f);

  // Another half, on the layer that shows it: once each.
  _source->layer()->setOpacity(0.5f);
  renderFrame();
  renderFrame();
  EXPECT_NEAR(centrePixelOf(masterOf(_mappingNode)).r, 0.25f, 0.01f);

  // A see-through background is as much there as it says, and one wholly
  // clear is not there whatever its colour.
  _source->layer()->setOpacity(1.0f);
  _fill->layer()->setOpacity(0.0f);
  source->setBackgroundColor(PhColor(1.0f, 1.0f, 1.0f, 0.5f));
  renderFrame();
  renderFrame();
  EXPECT_NEAR(centrePixelOf(masterOf(_mappingNode)).r, 0.5f, 0.01f);
  source->setBackgroundColor(PhColor(1.0f, 1.0f, 1.0f, 0.0f));
  renderFrame();
  renderFrame();
  EXPECT_NEAR(centrePixelOf(masterOf(_mappingNode)).r, 0.0f, 0.01f);
}

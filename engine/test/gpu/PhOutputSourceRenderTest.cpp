#include <PhCanvasComponent2d.hpp>
#include <PhColor.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhImage.hpp>
#include <PhNode2d.hpp>
#include <PhOutputComponent2d.hpp>
#include <PhOutputResource.hpp>
#include <PhOutputSourceComponent2d.hpp>
#include <PhOutputTarget.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhTextureResource.hpp>
#include <gtest/gtest.h>
#include <memory>

// The canvas being drawn and the output showing it live in one scene, so the
// routing is a node reference and the whole of it is visible in one viewport.
// These check that the reference actually carries pixels -- and that the two
// surfaces are drawn in the right order, which is the one thing that is easy to
// get wrong and only shows once something moves.
namespace {

constexpr const char *kScenePath = "scenes/show.scene";
constexpr int kSize = 32;
constexpr PhColor kFill{1.0f, 0.0f, 0.0f, 1.0f};

// A device that speaks BGRA. It never opens anything: the question here is what
// layout the surface is built in, and that is answered before any target is.
class BgraOutputResource : public PhOutputResource {
public:
  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &) override {
    return nullptr;
  }
  PhGpuTextureFormat surfaceFormat() const override {
    return PhGpuTextureFormat::BGRA8;
  }
};

class PhOutputSourceRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;
  std::shared_ptr<PhScene2d> _scene;
  PhNode2d *_canvasNode = nullptr;
  PhOutputComponent2d *_output = nullptr;
  PhOutputSourceComponent2d *_source = nullptr;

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
    _scene = std::make_shared<PhScene2d>();

    // The content: a canvas with something on it.
    _canvasNode = new PhNode2d("Main");
    _scene->getRootNode()->addChild(_canvasNode);
    _canvasNode->setSize(
        {static_cast<float>(kSize), static_cast<float>(kSize)});
    _canvasNode->addComponent(std::make_shared<PhCanvasComponent2d>());

    auto *fill = new PhNode2d("Fill");
    _canvasNode->addChild(fill);
    fill->setSize({static_cast<float>(kSize), static_cast<float>(kSize)});
    auto renderer = std::make_shared<PhRendererComponent2d>();
    renderer->setTint(kFill);
    fill->addComponent(std::move(renderer));

    // The device: an output surface with one layer showing that canvas.
    auto *outputNode = new PhNode2d("Projector L");
    _scene->getRootNode()->addChild(outputNode);
    outputNode->setSize({static_cast<float>(kSize), static_cast<float>(kSize)});
    auto output = std::make_shared<PhOutputComponent2d>();
    _output = output.get();
    outputNode->addComponent(std::move(output));

    // Size left unchosen on purpose: the layer fills its parent, and content
    // may then size it to itself. Setting it here would be choosing, which is
    // exactly what stops the fit.
    auto *layer = new PhNode2d("Layer");
    outputNode->addChild(layer);
    auto source = std::make_shared<PhOutputSourceComponent2d>();
    _source = source.get();
    layer->addComponent(std::move(source));
    layer->addComponent(std::make_shared<PhRendererComponent2d>());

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

  // What the output server's render request does: draw the canvases this
  // output shows, then the output itself.
  void renderOutput() {
    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    ASSERT_NE(gs, nullptr);
    auto cb = gs->getDevice()->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    _scene->beginRenderEpoch();
    _scene->renderSourceCanvases(*cb);
    cb->submit(/*waitForIdle=*/true);
    step();
  }

  void step() {
    auto runtime =
        _scenes->getRuntimeForSceneId(_scenes->getSceneId(kScenePath));
    ASSERT_NE(runtime, nullptr);
    ASSERT_TRUE(runtime->runTaskSync([](PhScene &) {}));
    runtime->update();
  }

  static PhColor centrePixelOf(PhGpuTexture &texture) {
    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    EXPECT_NE(gs, nullptr);
    auto cb = gs->getDevice()->acquireCommandBuffer();
    EXPECT_TRUE(cb && cb->isValid());
    PhImage image(kSize, kSize, PhImage::Format::RGBA8);
    EXPECT_TRUE(texture.download(*cb, image.data()));
    cb->submit(/*waitForIdle=*/true);
    return image.getPixel(kSize / 2, kSize / 2);
  }
};

bool PhOutputSourceRender::_engineReady = false;

} // namespace

// Naming the canvas is the whole of the routing. The canvas is drawn because
// the output asks for it -- no viewport has to be open on either one.
TEST_F(PhOutputSourceRender, NamingACanvasBringsItsPixelsAcross) {
  _source->setSourceCanvas("Main");
  renderOutput();
  step();

  PhTextureResource *texture = _source->texture();
  ASSERT_NE(texture, nullptr) << "the source resolved to nothing";
  PhGpuTexture *gpu = texture->getGpuTexture();
  ASSERT_NE(gpu, nullptr) << "the canvas drew but the source shows nothing";

  const PhColor pixel = centrePixelOf(*gpu);
  EXPECT_NEAR(pixel.r, kFill.r, 0.02f);
  EXPECT_NEAR(pixel.g, kFill.g, 0.02f);
  EXPECT_NEAR(pixel.b, kFill.b, 0.02f);
}

// And the output surface really carries it: this is the picture that leaves the
// machine, so reading it is reading what the projector would show.
TEST_F(PhOutputSourceRender, TheOutputSurfaceCarriesTheSourcePicture) {
  _source->setSourceCanvas("Main");
  renderOutput();
  step();

  int width = 0, height = 0;
  auto surface = _output->renderToTexture(width, height);
  ASSERT_NE(surface, nullptr);
  EXPECT_EQ(width, kSize);
  const PhColor pixel = centrePixelOf(*surface);
  EXPECT_NEAR(pixel.r, kFill.r, 0.02f)
      << "the output surface is not showing it";
}

// Naming nothing is not an error -- an output being rigged has no source yet.
TEST_F(PhOutputSourceRender, NoSourceIsEmptyRatherThanBroken) {
  step();
  PhTextureResource *texture = _source->texture();
  EXPECT_TRUE(texture == nullptr || texture->getGpuTexture() == nullptr);
}

// An output must never be offered as a source to itself or to another output:
// that is a loop, and it is never what was meant.
TEST_F(PhOutputSourceRender, OutputsAreNotOfferedAsSources) {
  const std::string options = _source->getSourceCanvasOptions();
  EXPECT_NE(options.find("Main"), std::string::npos);
  EXPECT_EQ(options.find("Projector L"), std::string::npos);
}

// Deleting the output leaves the content exactly as it was: the reference went
// one way, so there is nothing in the canvas to clean up.
TEST_F(PhOutputSourceRender, RemovingTheOutputLeavesTheCanvasIntact) {
  _source->setSourceCanvas("Main");
  renderOutput();
  step();
  ASSERT_NE(_source->texture(), nullptr);

  _scene->removeNodeSafe(_output->getNode());
  _output = nullptr;
  _source = nullptr;
  step();

  auto *canvas = _canvasNode->getComponent<PhCanvasComponent2d>();
  ASSERT_NE(canvas, nullptr);
  int width = 0, height = 0;
  auto master = canvas->renderToTexture(width, height);
  ASSERT_NE(master, nullptr);
  EXPECT_NEAR(centrePixelOf(*master).r, kFill.r, 0.02f);
}

// A layer takes its content's size when the content arrives -- a picture is
// worth seeing at its own resolution before anyone decides to scale it. The
// output here is 32x32 and the canvas it shows is too, so the check is the
// mechanism firing at all rather than the number changing.
TEST_F(PhOutputSourceRender, ALayerTakesItsContentsSize) {
  // A canvas of a different size, so the fit has somewhere to move to.
  _canvasNode->setSize({64.0f, 48.0f});
  _source->setSourceCanvas("Main");
  renderOutput();
  step();

  PhNode2d *layer = _source->getNode();
  ASSERT_NE(layer, nullptr);
  EXPECT_FLOAT_EQ(layer->size().x(), 64.0f);
  EXPECT_FLOAT_EQ(layer->size().y(), 48.0f);
}

// And a size chosen afterwards survives: the same picture arriving again every
// frame is not a reason to undo a decision.
TEST_F(PhOutputSourceRender, AHandChosenSizeSurvivesTheNextFrames) {
  _canvasNode->setSize({64.0f, 48.0f});
  _source->setSourceCanvas("Main");
  renderOutput();
  step();

  PhNode2d *layer = _source->getNode();
  ASSERT_NE(layer, nullptr);
  layer->setSize({10.0f, 10.0f});
  renderOutput();
  step();
  step();
  EXPECT_FLOAT_EQ(layer->size().x(), 10.0f)
      << "the fit fought the author on a later frame";
}

// The surface is built in the layout the device speaks, which is what keeps
// the pixel conversion absent rather than cheap. Nobody chooses it here: the
// device is asked, because it is the only thing that knows.
TEST_F(PhOutputSourceRender, TheSurfaceTakesTheDevicesFormat) {
  _output->setTarget(
      PhSharedRef<PhOutputResource>(std::make_shared<BgraOutputResource>()));
  _source->setSourceCanvas("Main");
  renderOutput();
  step();

  int width = 0, height = 0;
  auto surface = _output->renderToTexture(width, height);
  ASSERT_NE(surface, nullptr);
  EXPECT_EQ(surface->format(), PhGpuTextureFormat::BGRA8);

  // Read as RGBA, the red fill comes back blue -- the bytes really are in the
  // other order. Which also proves it drew at all: the pipeline is built
  // against the attachment format, and one made for the wrong surface draws
  // nothing while saying nothing.
  const PhColor pixel = centrePixelOf(*surface);
  EXPECT_NEAR(pixel.b, kFill.r, 0.02f) << "nothing was drawn into the surface";
  EXPECT_NEAR(pixel.r, kFill.b, 0.02f) << "the bytes are still in RGBA order";
}

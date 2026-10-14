#include <PhCanvasComponent2d.hpp>
#include <PhColor.hpp>
#include <PhEdgeBlend.hpp>
#include <PhEdgeBlendComponent2d.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhImage.hpp>
#include <PhNode2d.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <PhTextComponent2d.hpp>
#include <PhVectorShapeComponent2d.hpp>
#include <gtest/gtest.h>
#include <memory>

// What a blend mode is worth can only be read off the pixels where two layers
// meet. Additive exists here for edge blending, whose whole premise is that the
// overlap of two ramps sums to one -- so "does the overlap add up" is the
// contract, not "is the enum plumbed through".
namespace {

constexpr int kCanvasSize = 64;
constexpr float kHalf = 0.4f; // each layer's grey, well clear of 0 and of 1

class PhBlend2dRender : public ::testing::Test {
protected:
  static bool _engineReady;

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
  }
};

bool PhBlend2dRender::_engineReady = false;

// Two grey rects on one canvas, overlapping in the middle third. Untextured, so
// the renderer draws its white fallback modulated by the tint -- the colour
// read back is the one authored here.
struct OverlapFixture {
  PhScene2d scene;
  PhCanvasComponent2d *canvas = nullptr;
  PhRendererComponent2d *left = nullptr;
  PhRendererComponent2d *right = nullptr;
  PhNode2d *leftNode = nullptr;
  PhNode2d *rightNode = nullptr;

  OverlapFixture() {
    auto *canvasNode = new PhNode2d("Canvas");
    scene.getRootNode()->addChild(canvasNode);
    canvasNode->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    auto canvasComp = std::make_shared<PhCanvasComponent2d>();
    canvasComp->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = canvasComp.get();
    canvasNode->addComponent(std::move(canvasComp));

    // Each covers three quarters of the width, offset either way, so they meet
    // over the middle half: pixels 16..48 see both, 0..16 and 48..64 see one.
    left = addRect(canvasNode, "Left", -kCanvasSize * 0.125f);
    leftNode = left->getNode();
    right = addRect(canvasNode, "Right", kCanvasSize * 0.125f);
    rightNode = right->getNode();
  }

  // A full-height rect centred at `centerX` in canvas coordinates, which run
  // from -kCanvasSize/2 to +kCanvasSize/2 about the canvas pivot.
  PhRendererComponent2d *addRect(PhNode2d *canvasNode, const char *name,
                                 float centerX) {
    auto *node = new PhNode2d(name);
    canvasNode->addChild(node);
    node->setSize({kCanvasSize * 0.75f, static_cast<float>(kCanvasSize)});
    node->setPosition({centerX, 0.0f});

    auto renderer = std::make_shared<PhRendererComponent2d>();
    renderer->setTint(PhColor(kHalf, kHalf, kHalf, 1.0f));
    auto *raw = renderer.get();
    node->addComponent(std::move(renderer));
    return raw;
  }

  // Render the canvas and read its master texture back.
  bool readBack(PhImage &out) {
    int w = 0, h = 0;
    auto texture = canvas->renderToTexture(w, h);
    if (!texture || w <= 0 || h <= 0)
      return false;

    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    if (!gs || !gs->getDevice())
      return false;
    auto cb = gs->getDevice()->acquireCommandBuffer();
    if (!cb || !cb->isValid())
      return false;
    out.resize(w, h, PhImage::Format::RGBA8);
    if (!texture->download(*cb, out.data()))
      return false;
    cb->submit(/*waitForIdle=*/true);
    return true;
  }
};

} // namespace

TEST_F(PhBlend2dRender, NormalCoversWhatIsUnderIt) {
  OverlapFixture fixture;
  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));

  // Middle of the overlap. Opaque alpha-over: the top layer replaces the one
  // below, so the overlap reads the same as either layer on its own.
  const PhColor overlap = image.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  const PhColor single = image.getPixel(kCanvasSize / 8, kCanvasSize / 2);

  EXPECT_NEAR(single.r, kHalf, 0.02f);
  EXPECT_NEAR(overlap.r, kHalf, 0.02f) << "alpha-over should not brighten";
}

TEST_F(PhBlend2dRender, AdditiveSumsTheOverlap) {
  OverlapFixture fixture;
  fixture.left->setBlendMode(PhRendererComponent2d::BlendMode::Additive);
  fixture.right->setBlendMode(PhRendererComponent2d::BlendMode::Additive);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));

  const PhColor overlap = image.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  const PhColor single = image.getPixel(kCanvasSize / 8, kCanvasSize / 2);

  EXPECT_NEAR(single.r, kHalf, 0.02f) << "one layer alone must not change";
  EXPECT_NEAR(overlap.r, kHalf * 2.0f, 0.03f)
      << "two projections landing on the same pixel have to add up";
}

TEST_F(PhBlend2dRender, BlendModeIsPerNode) {
  // Two nodes drawn by the same shader with different blend modes have to get
  // different pipelines -- the cache is keyed on the shader, so the mode has to
  // be part of that key or the second node silently inherits the first's.
  OverlapFixture fixture;
  // Siblings draw front-to-back by index, so child 0 lands on top: making that
  // one additive puts the two modes in one pass, in that order.
  fixture.left->setBlendMode(PhRendererComponent2d::BlendMode::Additive);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));

  const PhColor overlap = image.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  EXPECT_NEAR(overlap.r, kHalf * 2.0f, 0.03f)
      << "the additive layer on top should add to the normal one below";

  // Right of the overlap only the Normal layer is drawn.
  const PhColor normalOnly =
      image.getPixel(kCanvasSize * 7 / 8, kCanvasSize / 2);
  EXPECT_NEAR(normalOnly.r, kHalf, 0.02f);
}

// The claim the whole feature rests on: two complementary ramps sum to exactly
// one, so where two projectors overlap the wall is as bright as it is anywhere
// else. Each output is dimmed by its own ramp and the light adds up in the
// room, so this reads the two surfaces and adds them -- no compositing
// involved, which is the point of moving the ramp to a layer.
//
// Read with grey rather than white so a doubled value could not hide in the
// clamp at 1.0.
TEST_F(PhBlend2dRender, ComplementaryRampsSumToOne) {
  auto rampedSurface = [](bool rightEdge, PhImage &out) {
    OverlapFixture fixture;
    // Child 0: siblings draw front-to-back by index, so a layer that dims what
    // is under it has to be the first child, not the last one added.
    auto *node = new PhNode2d("Blend");
    fixture.canvas->getNode()->insertChild(node, 0);
    node->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    PhEdgeBlend blend;
    (rightEdge ? blend.widthR : blend.widthL) = 1.0f;
    auto edge = std::make_shared<PhEdgeBlendComponent2d>();
    edge->setBlend(blend);
    node->addComponent(std::move(edge));
    auto renderer = std::make_shared<PhRendererComponent2d>();
    renderer->setBlendMode(PhRendererComponent2d::BlendMode::Multiply);
    node->addComponent(std::move(renderer));
    return fixture.readBack(out);
  };

  PhImage a;
  PhImage b;
  ASSERT_TRUE(rampedSurface(true, a));
  ASSERT_TRUE(rampedSurface(false, b));

  // Only where both plain layers cover, so the thing being dimmed is the same
  // on both sides and the sum is the ramps alone.
  const int y = kCanvasSize / 2;
  for (int x : {kCanvasSize * 3 / 8, kCanvasSize / 2, kCanvasSize * 5 / 8}) {
    const float sum = a.getPixel(x, y).r + b.getPixel(x, y).r;
    EXPECT_NEAR(sum, kHalf, 0.03f)
        << "the two ramps do not sum to one at x=" << x;
  }
}

// A multiply layer may only ever darken. If it brightened anywhere, an overlap
// would show as a bright band -- the exact artefact edge blending removes.
TEST_F(PhBlend2dRender, AMultiplyLayerOnlyDarkens) {
  OverlapFixture fixture;

  // Child 0: siblings draw front-to-back by index, so a layer that dims what is
  // under it has to be the first child, not the last one added.
  auto *node = new PhNode2d("Blend");
  fixture.canvas->getNode()->insertChild(node, 0);
  node->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  PhEdgeBlend blend;
  blend.widthL = 1.0f;
  auto edge = std::make_shared<PhEdgeBlendComponent2d>();
  edge->setBlend(blend);
  node->addComponent(std::move(edge));
  auto renderer = std::make_shared<PhRendererComponent2d>();
  renderer->setBlendMode(PhRendererComponent2d::BlendMode::Multiply);
  node->addComponent(std::move(renderer));

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));

  const int y = kCanvasSize / 2;
  const PhColor left = image.getPixel(2, y);
  const PhColor middle = image.getPixel(kCanvasSize / 2, y);
  EXPECT_LT(left.r, middle.r) << "the ramp is not running the right way";
  for (int x = 0; x < kCanvasSize; ++x)
    ASSERT_LE(image.getPixel(x, y).r, kHalf + 0.02f)
        << "a multiply layer brightened the picture at x=" << x;
}

// Reported: adding an edge blend covered everything in white. The ramp was
// composited alpha-over, because the mode was arranged by the component from
// onStart -- which never runs in a stopped editor, and which would have needed
// the renderer to exist first anyway.
//
// The scene here is never started, exactly as an editor's is not.
TEST_F(PhBlend2dRender, AFreshEdgeBlendDoesNotPaintOverTheShow) {
  OverlapFixture fixture;

  PhImage before;
  ASSERT_TRUE(fixture.readBack(before));
  const PhColor was = before.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  ASSERT_NEAR(was.r, kHalf, 0.02f);

  // Added the way a person does: default settings, nothing configured.
  auto *node = new PhNode2d("Blend");
  fixture.canvas->getNode()->insertChild(node, 0);
  node->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  node->addComponent(std::make_shared<PhEdgeBlendComponent2d>());
  node->addComponent(std::make_shared<PhRendererComponent2d>());

  PhImage after;
  ASSERT_TRUE(fixture.readBack(after));
  const PhColor now = after.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  EXPECT_NEAR(now.r, was.r, 0.02f)
      << "adding an edge blend changed the picture before it was configured";
  EXPECT_LT(now.r, 0.9f) << "the show went white";
}

// And the flat rows really drive it: this is what the property panel writes.
TEST_F(PhBlend2dRender, TheFlatWidthRowsShapeTheRamp) {
  OverlapFixture fixture;

  auto *node = new PhNode2d("Blend");
  fixture.canvas->getNode()->insertChild(node, 0);
  node->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  auto edge = std::make_shared<PhEdgeBlendComponent2d>();
  auto *raw = edge.get();
  node->addComponent(std::move(edge));
  node->addComponent(std::make_shared<PhRendererComponent2d>());

  raw->setWidthLeft(1.0f);
  EXPECT_FLOAT_EQ(raw->getBlend().widthL, 1.0f) << "the row missed the value";

  // A slider cannot leave its track, and neither can a value typed into the
  // field beside it: past 1 the ramp would run off the end of the node.
  raw->setWidthLeft(3.0f);
  EXPECT_FLOAT_EQ(raw->getBlend().widthL, 1.0f);
  raw->setWidthLeft(-1.0f);
  EXPECT_FLOAT_EQ(raw->getBlend().widthL, 0.0f);
  raw->setWidthLeft(1.0f);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  const int y = kCanvasSize / 2;
  EXPECT_LT(image.getPixel(2, y).r, image.getPixel(kCanvasSize / 2, y).r)
      << "the ramp the panel asked for is not there";
}

TEST_F(PhBlend2dRender, LinearVectorShapeFadeRendersFromDistanceField) {
  PhScene2d scene;
  auto *canvasNode = new PhNode2d("Canvas");
  scene.getRootNode()->addChild(canvasNode);
  canvasNode->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  auto canvas = std::make_shared<PhCanvasComponent2d>();
  canvas->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto *canvasRaw = canvas.get();
  canvasNode->addComponent(std::move(canvas));

  auto *shapeNode = new PhNode2d("Vector Shape");
  canvasNode->addChild(shapeNode);
  shapeNode->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  auto shape = std::make_shared<PhVectorShapeComponent2d>();
  auto *shapeRaw = shape.get();
  shapeRaw->setFillColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  PhVectorShape2d vectorShape;
  vectorShape.setInterpolation(PhSplineInterpolation::Linear);
  vectorShape.setPoints({PhVector2f(0.45f, 0.2f), PhVector2f(0.55f, 0.2f),
                         PhVector2f(0.85f, 0.8f), PhVector2f(0.15f, 0.8f)});
  vectorShape.setFadeWidth(0.1f);
  shapeRaw->setVectorShape(std::move(vectorShape));
  shapeNode->addComponent(std::move(shape));
  shapeNode->addComponent(std::make_shared<PhRendererComponent2d>());
  shapeRaw->onUpdateContent();

  int width = 0;
  int height = 0;
  auto texture = canvasRaw->renderToTexture(width, height);
  ASSERT_NE(texture, nullptr);
  ASSERT_EQ(width, kCanvasSize);
  ASSERT_EQ(height, kCanvasSize);

  auto *gpu = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  ASSERT_NE(gpu, nullptr);
  ASSERT_NE(gpu->getDevice(), nullptr);
  auto cb = gpu->getDevice()->acquireCommandBuffer();
  ASSERT_NE(cb, nullptr);
  PhImage image(width, height, PhImage::Format::RGBA8);
  ASSERT_TRUE(texture->download(*cb, image.data()));
  cb->submit(/*waitForIdle=*/true);

  const int middleY = kCanvasSize / 2;
  EXPECT_LT(image.getPixel(10, middleY).r, 0.05f);
  EXPECT_GT(image.getPixel(16, middleY).r, 0.05f);
  EXPECT_LT(image.getPixel(16, middleY).r, 0.95f);
  EXPECT_GT(image.getPixel(24, middleY).r, 0.95f);

  // GPU downloads are bottom-up: the broad local bottom is in the low rows and
  // the narrow local top is in the high rows. Reversing the field V coordinate
  // swaps these two samples and catches the on-screen vertical mirror.
  EXPECT_GT(image.getPixel(16, 16).r, 0.95f);
  EXPECT_LT(image.getPixel(16, 48).r, 0.05f);
}

// A text with no font has no shape yet. It is a layer with nothing to draw,
// not a rectangle filled with the text's colour.
TEST_F(PhBlend2dRender, ATextWithNoFontDrawsNothing) {
  OverlapFixture fixture;
  auto text = std::make_shared<PhTextComponent2d>();
  text->setText("no font yet");
  text->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  fixture.leftNode->addComponent(std::move(text));

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  // Left of where the other layer starts: only the text's layer is here.
  const PhColor where = image.getPixel(kCanvasSize / 8, kCanvasSize / 2);
  EXPECT_NEAR(where.r, 0.0f, 0.02f) << "the canvas shows through";
}

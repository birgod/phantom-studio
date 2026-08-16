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

// The point of the whole feature: where two projections overlap, the pair has
// to come to exactly the brightness either one has on its own. Without the
// ramp the overlap is twice as bright (a bright band); with a ramp that is not
// the symmetric S-gain it is merely close, and "close" is a visible seam.
//
// Read with grey rather than white, because a doubled white would clip to the
// same 1.0 the correct answer gives -- the error would hide in the clamp.
TEST_F(PhBlend2dRender, OverlappingRampsSumToOne) {
  OverlapFixture fixture;

  // Each rect is 3/4 of the canvas wide and they meet over the middle half, so
  // the shared band is 2/3 of each rect: that is the ramp's width in its UVs.
  constexpr float kBandUv = 2.0f / 3.0f;

  PhEdgeBlend leftBlend;
  leftBlend.widthR = kBandUv;
  auto leftEdge = std::make_shared<PhEdgeBlendComponent2d>();
  leftEdge->setBlend(leftBlend);
  fixture.leftNode->addComponent(std::move(leftEdge));

  PhEdgeBlend rightBlend;
  rightBlend.widthL = kBandUv;
  auto rightEdge = std::make_shared<PhEdgeBlendComponent2d>();
  rightEdge->setBlend(rightBlend);
  fixture.rightNode->addComponent(std::move(rightEdge));

  fixture.left->setBlendMode(PhRendererComponent2d::BlendMode::Additive);
  fixture.right->setBlendMode(PhRendererComponent2d::BlendMode::Additive);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));

  const int y = kCanvasSize / 2;
  // Left of the band, the middle of it, and right of it: one uniform surface.
  for (int x : {kCanvasSize / 8, kCanvasSize / 2, kCanvasSize * 7 / 8}) {
    const PhColor pixel = image.getPixel(x, y);
    EXPECT_NEAR(pixel.r, kHalf, 0.02f)
        << "brightness is not uniform across the blend at x=" << x;
  }

  // A quarter and three quarters into the band, where the two ramps are at
  // their most unequal. A curve that merely looks like a fade fails here.
  for (int x : {kCanvasSize * 3 / 8, kCanvasSize * 5 / 8}) {
    const PhColor pixel = image.getPixel(x, y);
    EXPECT_NEAR(pixel.r, kHalf, 0.02f)
        << "the two ramps do not sum to one at x=" << x;
  }
}

// The ramp is not free-standing: it needs the additive mode to be what sums.
// Left on Normal the overlap is covered rather than added, so the ramped edge
// shows up as the dark band it was meant to remove.
TEST_F(PhBlend2dRender, ARampWithoutAdditiveDarkensTheOverlap) {
  OverlapFixture fixture;

  PhEdgeBlend leftBlend;
  leftBlend.widthR = 2.0f / 3.0f;
  auto leftEdge = std::make_shared<PhEdgeBlendComponent2d>();
  leftEdge->setBlend(leftBlend);
  fixture.leftNode->addComponent(std::move(leftEdge));

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));

  // Child 0 draws last, so the ramped left rect covers the plain right one.
  const PhColor overlap = image.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  EXPECT_LT(overlap.r, kHalf * 0.75f)
      << "a ramp composited with alpha-over has to darken -- if this passes, "
         "the additive requirement is not actually load-bearing and the test "
         "above proves less than it claims";
}

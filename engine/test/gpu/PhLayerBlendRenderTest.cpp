#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhEdgeBlend.hpp>
#include <resource/font/PhFileFontResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhEdgeBlendLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhTextAnimatorLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// What a blend mode is worth can only be read off the pixels where two layers
// meet. Additive exists here for edge blending, whose whole premise is that the
// overlap of two ramps sums to one -- so "does the overlap add up" is the
// contract, not "is the enum plumbed through".
namespace {

constexpr int kCanvasSize = 64;
constexpr float kHalf = 0.4f; // each layer's grey, well clear of 0 and of 1

class PhLayerBlendRender : public ::testing::Test {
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

bool PhLayerBlendRender::_engineReady = false;

// Two grey rects on one canvas, overlapping in the middle third. Untextured, so
// the renderer draws its white fallback modulated by the tint -- the colour
// read back is the one authored here.
struct OverlapFixture {
  PhSceneComposite scene;
  PhCanvasLayerComponent *canvas = nullptr;
  PhRendererLayerComponent *left = nullptr;
  PhRendererLayerComponent *right = nullptr;
  PhLayer *leftNode = nullptr;
  PhLayer *rightNode = nullptr;

  OverlapFixture() {
    auto *canvasLayer =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    auto canvasComp = std::make_shared<PhCanvasLayerComponent>();
    canvasComp->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = canvasComp.get();
    canvasLayer->addComponent(std::move(canvasComp));

    // Each covers three quarters of the width, offset either way, so they meet
    // over the middle half: pixels 16..48 see both, 0..16 and 48..64 see one.
    left = addRect(canvasLayer, "Left", -kCanvasSize * 0.125f);
    leftNode = left->layer();
    right = addRect(canvasLayer, "Right", kCanvasSize * 0.125f);
    rightNode = right->layer();
  }

  // A full-height rect centred at `centerX` in canvas coordinates, which run
  // from -kCanvasSize/2 to +kCanvasSize/2 about the canvas pivot.
  PhRendererLayerComponent *addRect(PhLayer *canvasLayer, const char *name,
                                    float centerX) {
    auto *node = canvasLayer->addChild(std::make_unique<PhLayer>(name));
    node->setSize({kCanvasSize * 0.75f, static_cast<float>(kCanvasSize)});
    node->setPosition({centerX, 0.0f});

    auto renderer = std::make_shared<PhRendererLayerComponent>();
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

    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return false;
    auto cb = gs->device()->acquireCommandBuffer();
    if (!cb || !cb->isValid())
      return false;
    out.resize(w, h, PhImage::Format::RGBA8);
    if (!phDownload8Bits(*cb, *texture, out.data()))
      return false;
    cb->submit(/*waitForIdle=*/true);
    return true;
  }
};

} // namespace

TEST_F(PhLayerBlendRender, NormalCoversWhatIsUnderIt) {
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

TEST_F(PhLayerBlendRender, AdditiveSumsTheOverlap) {
  OverlapFixture fixture;
  fixture.left->setBlendMode(PhRendererLayerComponent::BlendMode::Additive);
  fixture.right->setBlendMode(PhRendererLayerComponent::BlendMode::Additive);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));

  const PhColor overlap = image.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  const PhColor single = image.getPixel(kCanvasSize / 8, kCanvasSize / 2);

  EXPECT_NEAR(single.r, kHalf, 0.02f) << "one layer alone must not change";
  EXPECT_NEAR(overlap.r, kHalf * 2.0f, 0.03f)
      << "two projections landing on the same pixel have to add up";
}

TEST_F(PhLayerBlendRender, BlendModeIsPerNode) {
  // Two nodes drawn by the same shader with different blend modes have to get
  // different pipelines -- the cache is keyed on the shader, so the mode has to
  // be part of that key or the second node silently inherits the first's.
  OverlapFixture fixture;
  // Siblings draw back to front by index, so the last child lands on top:
  // making that one additive puts the two modes in one pass, in that order.
  fixture.right->setBlendMode(PhRendererLayerComponent::BlendMode::Additive);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));

  const PhColor overlap = image.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  EXPECT_NEAR(overlap.r, kHalf * 2.0f, 0.03f)
      << "the additive layer on top should add to the normal one below";

  // Left of the overlap only the Normal layer is drawn.
  const PhColor normalOnly = image.getPixel(kCanvasSize / 8, kCanvasSize / 2);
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
TEST_F(PhLayerBlendRender, ComplementaryRampsSumToOne) {
  auto rampedSurface = [](bool rightEdge, PhImage &out) {
    OverlapFixture fixture;
    // Last: siblings draw back to front by index, so a layer that dims what
    // is under it goes after them.
    auto *node =
        fixture.canvas->layer()->addChild(std::make_unique<PhLayer>("Blend"));
    node->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    PhEdgeBlend blend;
    (rightEdge ? blend.widthR : blend.widthL) = 1.0f;
    auto edge = std::make_shared<PhEdgeBlendLayerComponent>();
    edge->setBlend(blend);
    node->addComponent(std::move(edge));
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    renderer->setBlendMode(PhRendererLayerComponent::BlendMode::Multiply);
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
TEST_F(PhLayerBlendRender, AMultiplyLayerOnlyDarkens) {
  OverlapFixture fixture;

  // Last: siblings draw back to front by index, so a layer that dims what is
  // under it goes after them.
  auto *node =
      fixture.canvas->layer()->addChild(std::make_unique<PhLayer>("Blend"));
  node->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  PhEdgeBlend blend;
  blend.widthL = 1.0f;
  auto edge = std::make_shared<PhEdgeBlendLayerComponent>();
  edge->setBlend(blend);
  node->addComponent(std::move(edge));
  auto renderer = std::make_shared<PhRendererLayerComponent>();
  renderer->setBlendMode(PhRendererLayerComponent::BlendMode::Multiply);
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
TEST_F(PhLayerBlendRender, AFreshEdgeBlendDoesNotPaintOverTheShow) {
  OverlapFixture fixture;

  PhImage before;
  ASSERT_TRUE(fixture.readBack(before));
  const PhColor was = before.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  ASSERT_NEAR(was.r, kHalf, 0.02f);

  // Added the way a person does: default settings, nothing configured.
  auto *node =
      fixture.canvas->layer()->addChild(std::make_unique<PhLayer>("Blend"));
  node->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  node->addComponent(std::make_shared<PhEdgeBlendLayerComponent>());
  node->addComponent(std::make_shared<PhRendererLayerComponent>());

  PhImage after;
  ASSERT_TRUE(fixture.readBack(after));
  const PhColor now = after.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  EXPECT_NEAR(now.r, was.r, 0.02f)
      << "adding an edge blend changed the picture before it was configured";
  EXPECT_LT(now.r, 0.9f) << "the show went white";
}

// And the flat rows really drive it: this is what the property panel writes.
TEST_F(PhLayerBlendRender, TheFlatWidthRowsShapeTheRamp) {
  OverlapFixture fixture;

  auto *node =
      fixture.canvas->layer()->addChild(std::make_unique<PhLayer>("Blend"));
  node->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  auto edge = std::make_shared<PhEdgeBlendLayerComponent>();
  auto *raw = edge.get();
  node->addComponent(std::move(edge));
  node->addComponent(std::make_shared<PhRendererLayerComponent>());

  raw->setWidthLeft(1.0f);
  EXPECT_FLOAT_EQ(raw->blend().widthL, 1.0f) << "the row missed the value";

  // A slider cannot leave its track, and neither can a value typed into the
  // field beside it: past 1 the ramp would run off the end of the node.
  raw->setWidthLeft(3.0f);
  EXPECT_FLOAT_EQ(raw->blend().widthL, 1.0f);
  raw->setWidthLeft(-1.0f);
  EXPECT_FLOAT_EQ(raw->blend().widthL, 0.0f);
  raw->setWidthLeft(1.0f);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  const int y = kCanvasSize / 2;
  EXPECT_LT(image.getPixel(2, y).r, image.getPixel(kCanvasSize / 2, y).r)
      << "the ramp the panel asked for is not there";
}

TEST_F(PhLayerBlendRender, LinearVectorShapeFadeRendersFromDistanceField) {
  PhSceneComposite scene;
  auto *canvasLayer =
      scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvasLayer->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  auto canvas = std::make_shared<PhCanvasLayerComponent>();
  canvas->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto *canvasRaw = canvas.get();
  canvasLayer->addComponent(std::move(canvas));

  auto *shapeNode =
      canvasLayer->addChild(std::make_unique<PhLayer>("Vector Shape"));
  shapeNode->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  auto shape = std::make_shared<PhShapeLayerComponent>();
  auto *shapeRaw = shape.get();
  shapeRaw->setKind(PhShapeLayerComponent::Kind::Path);
  shapeRaw->setFillColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  PhVectorShape2d vectorShape;
  vectorShape.setInterpolation(PhSplineInterpolation::Linear);
  vectorShape.setPoints({PhVector2f(0.45f, 0.2f), PhVector2f(0.55f, 0.2f),
                         PhVector2f(0.85f, 0.8f), PhVector2f(0.15f, 0.8f)});
  vectorShape.setFadeWidth(0.1f);
  shapeRaw->setVectorShape(std::move(vectorShape));
  shapeNode->addComponent(std::move(shape));
  shapeNode->addComponent(std::make_shared<PhRendererLayerComponent>());
  shapeRaw->onUpdateContent();

  int width = 0;
  int height = 0;
  auto texture = canvasRaw->renderToTexture(width, height);
  ASSERT_NE(texture, nullptr);
  ASSERT_EQ(width, kCanvasSize);
  ASSERT_EQ(height, kCanvasSize);

  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gpu, nullptr);
  ASSERT_NE(gpu->device(), nullptr);
  auto cb = gpu->device()->acquireCommandBuffer();
  ASSERT_NE(cb, nullptr);
  PhImage image(width, height, PhImage::Format::RGBA8);
  ASSERT_TRUE(phDownload8Bits(*cb, *texture, image.data()));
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
TEST_F(PhLayerBlendRender, ATextWithNoFontDrawsNothing) {
  OverlapFixture fixture;
  auto text = std::make_shared<PhTextLayerComponent>();
  text->setText("no font yet");
  text->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  fixture.leftNode->addComponent(std::move(text));

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  // Left of where the other layer starts: only the text's layer is here.
  const PhColor where = image.getPixel(kCanvasSize / 8, kCanvasSize / 2);
  EXPECT_NEAR(where.r, 0.0f, 0.02f) << "the canvas shows through";
}

// Letters an animator gives a colour and an opacity of their own.
TEST_F(PhLayerBlendRender, LettersHaveTheirOwnColours) {
  std::string path;
  for (const char *candidate :
       {"/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/arial.ttf"})
    if (path.empty() && std::filesystem::exists(candidate))
      path = candidate;
  if (path.empty())
    GTEST_SKIP() << "no TrueType font available on host";
  OverlapFixture fixture;
  fixture.leftNode->setOpacity(0.0f);
  fixture.rightNode->setOpacity(0.0f);
  auto *node =
      fixture.canvas->layer()->addChild(std::make_unique<PhLayer>("Text"));
  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(path);
  auto text = std::make_shared<PhTextLayerComponent>();
  text->setFont(
      PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
  text->setFontSize(40);
  text->setText("HH");
  text->setColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  node->addComponent(text);
  auto animator = std::make_shared<PhTextAnimatorLayerComponent>();
  animator->setSelection(PhTextAnimatorLayerComponent::Selection::Range);
  animator->setEnd(0.5f);
  animator->setRecolors(true);
  animator->setColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  animator->setOpacity(0.5f);
  node->addComponent(animator);
  auto renderer = std::make_shared<PhRendererLayerComponent>();
  node->addComponent(renderer);
  text->onUpdateContent();
  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  // The most of red and green on either side.
  const auto most = [&](int from, int to) {
    PhColor all(0.0f, 0.0f, 0.0f, 1.0f);
    for (int y = 0; y < kCanvasSize; ++y)
      for (int x = from; x < to; ++x) {
        const PhColor at = image.getPixel(x, y);
        all.r = std::max(all.r, at.r);
        all.g = std::max(all.g, at.g);
      }
    return all;
  };
  const PhColor left = most(0, 31), right = most(33, 64);
  EXPECT_NEAR(left.r, 0.5f, 0.02f);
  EXPECT_NEAR(left.g, 0.0f, 0.02f);
  EXPECT_NEAR(right.r, 0.0f, 0.02f);
  EXPECT_NEAR(right.g, 1.0f, 0.02f);
  // The renderer's tint is over all of them.
  renderer->setTint(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  fixture.scene.beginRenderEpoch();
  ASSERT_TRUE(fixture.readBack(image));
  EXPECT_NEAR(most(0, 31).r, 0.25f, 0.02f);
  EXPECT_NEAR(most(33, 64).g, 0.5f, 0.02f);

  // A line around them fades with its letter, and may have its own colour too.
  renderer->setTint(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  text->setOutlineWidth(4.0f);
  text->setOutlineColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  const auto mostBlue = [&](int from, int to) {
    float blue = 0.0f;
    for (int y = 0; y < kCanvasSize; ++y)
      for (int x = from; x < to; ++x)
        blue = std::max(blue, image.getPixel(x, y).b);
    return blue;
  };
  const auto draw = [&] {
    text->onUpdateContent();
    fixture.scene.beginRenderEpoch();
    return fixture.readBack(image);
  };
  ASSERT_TRUE(draw());
  EXPECT_NEAR(mostBlue(0, 28), 0.5f, 0.02f);
  EXPECT_NEAR(mostBlue(36, 64), 1.0f, 0.02f);
  EXPECT_NEAR(most(36, 64).g, 1.0f, 0.02f) << "the letters are over it";
  animator->setRecolorsOutline(true);
  animator->setOutlineColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  ASSERT_TRUE(draw());
  EXPECT_NEAR(mostBlue(0, 28), 0.0f, 0.02f);
  EXPECT_NEAR(mostBlue(36, 64), 1.0f, 0.02f);
}

// What can be seen through is not twice there where letters that lie close
// together have it: a line, a shadow or an extrusion of them is as one.
TEST_F(PhLayerBlendRender, LinesOfLettersAreOnceWhereTheyOverlap) {
  using Outline = PhTextOutlineLayerComponent;
  using Blend = PhRendererLayerComponent::BlendMode;
  std::string path;
  for (const char *candidate :
       {"/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/arial.ttf"})
    if (path.empty() && std::filesystem::exists(candidate))
      path = candidate;
  if (path.empty())
    GTEST_SKIP() << "no TrueType font available on host";
  OverlapFixture fixture;
  fixture.leftNode->setOpacity(0.0f);
  fixture.rightNode->setOpacity(0.0f);
  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(path);
  struct Title {
    PhLayer *node;
    std::shared_ptr<PhTextLayerComponent> text;
    std::shared_ptr<Outline> line;
    std::shared_ptr<PhRendererLayerComponent> renderer;
  };
  const auto add = [&] {
    Title made{
        fixture.canvas->layer()->addChild(std::make_unique<PhLayer>("Text")),
        std::make_shared<PhTextLayerComponent>(), std::make_shared<Outline>(),
        std::make_shared<PhRendererLayerComponent>()};
    made.text->setFont(
        PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
    made.text->setFontSize(30);
    made.text->setText("HH");
    made.text->setFill(PhTextLayerComponent::Fill::None);
    made.line->setLineWidth(16.0f);
    made.line->setOffset({6.0f, -6.0f});
    made.line->setLineColor(PhColor(1.0f, 0.0f, 0.0f, 0.5f));
    made.node->addComponent(made.text);
    made.node->addComponent(made.line);
    made.node->addComponent(made.renderer);
    return made;
  };
  const Title one = add();
  PhImage image;
  // The most red there is, and how many pixels have that.
  const auto most = [&] {
    one.text->onUpdateContent();
    fixture.scene.beginRenderEpoch();
    EXPECT_TRUE(fixture.readBack(image));
    float red = 0.0f;
    int count = 0;
    for (int y = 0; y < kCanvasSize; ++y)
      for (int x = 0; x < kCanvasSize; ++x)
        red = std::max(red, image.getPixel(x, y).r);
    for (int y = 0; y < kCanvasSize; ++y)
      for (int x = 0; x < kCanvasSize; ++x)
        count += image.getPixel(x, y).r > red - 0.02f;
    return std::pair(red, count);
  };
  for (const auto style : {Outline::Style::Line, Outline::Style::Shadow,
                           Outline::Style::Extrusion}) {
    SCOPED_TRACE(static_cast<int>(style));
    one.line->setStyle(style);
    one.line->setLineColor(PhColor(1.0f, 0.0f, 0.0f, 0.5f));
    const auto [red, count] = most();
    EXPECT_NEAR(red, 0.5f, 0.02f);
    EXPECT_GT(count, 400);
    // And of a gradient.
    one.line->setLineGradient(
        PhGradient({{0.0f, PhColor(1.0f, 0.0f, 0.0f, 0.5f)},
                    {1.0f, PhColor(1.0f, 0.5f, 0.0f, 0.5f)}}));
    one.line->setPaint(PhShapeLayerComponent::Fill::Linear);
    EXPECT_NEAR(most().first, 0.5f, 0.02f);
    EXPECT_EQ(most().second, count);
    one.line->setPaint(PhShapeLayerComponent::Fill::Solid);
    // And where the layer is what is faded, or adds its light.
    one.line->setLineColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    one.node->setOpacity(0.5f);
    EXPECT_NEAR(most().first, 0.5f, 0.02f);
    EXPECT_EQ(most().second, count);
    one.node->setOpacity(1.0f);
    one.renderer->setTint(PhColor(0.4f, 1.0f, 1.0f, 1.0f));
    one.renderer->setBlendMode(Blend::Additive);
    EXPECT_NEAR(most().first, 0.4f, 0.02f);
    EXPECT_EQ(most().second, count);
    one.renderer->setTint(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    one.renderer->setBlendMode(Blend::Normal);

    // Of two that are not alike the one that is there more.
    const auto whole = most();
    auto animator = std::make_shared<PhTextAnimatorLayerComponent>();
    animator->setSelection(PhTextAnimatorLayerComponent::Selection::Range);
    animator->setOpacity(0.5f);
    one.node->addComponent(animator);
    std::pair<float, int> last, first;
    animator->setEnd(0.5f);
    last = most();
    animator->setEnd(1.0f);
    animator->setStart(0.5f);
    first = most();
    EXPECT_NEAR(first.first, 1.0f, 0.02f);
    EXPECT_NEAR(last.first, 1.0f, 0.02f);
    EXPECT_GT(first.second + last.second, whole.second)
        << "each has what both lie on";
    one.node->removeComponent(animator.get());
  }

  // Another layer over it is there as well: nothing is left in the stencil.
  one.line->setLineColor(PhColor(1.0f, 0.0f, 0.0f, 0.5f));
  const int count = most().second;
  const Title two = add();
  two.line->setStyle(one.line->style());
  two.text->onUpdateContent();
  const auto both = most();
  EXPECT_NEAR(both.first, 0.75f, 0.02f);
  EXPECT_EQ(both.second, count);
  two.node->setOpacity(0.0f);

  // Shapes drawn by way of the stencil too, in the same pass: one under it,
  // and one over it that is as see-through all over.
  const auto addShape = [&](const PhColor &color) {
    auto *node =
        fixture.canvas->layer()->addChild(std::make_unique<PhLayer>("Shape"));
    node->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    auto shape = std::make_shared<PhShapeLayerComponent>();
    shape->setKind(PhShapeLayerComponent::Kind::Path);
    shape->setVectorShape(PhVectorShape2d());
    shape->setFillColor(color);
    node->addComponent(shape);
    node->addComponent(std::make_shared<PhRendererLayerComponent>());
    shape->onUpdateContent();
  };
  addShape(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  const Title last = add();
  one.node->setOpacity(0.0f);
  last.line->setStyle(one.line->style());
  last.text->onUpdateContent();
  const auto over = most();
  EXPECT_NEAR(over.first, 0.5f, 0.02f);
  EXPECT_EQ(over.second, count);
  addShape(PhColor(0.0f, 0.0f, 1.0f, 0.5f));
  most();
  for (int y = 16; y < 48; ++y)
    for (int x = 16; x < 48; ++x)
      ASSERT_NEAR(image.getPixel(x, y).b, 0.5f, 0.02f) << x << ", " << y;
}

// A line around a shape is drawn over its fill, and without one alone: both by
// the one renderer, with its tint and the layer's opacity.
TEST_F(PhLayerBlendRender, AVectorShapeHasALineOverItsFill) {
  OverlapFixture fixture;
  fixture.leftNode->setOpacity(0.0f);
  fixture.rightNode->setOpacity(0.0f);
  auto *node =
      fixture.canvas->layer()->addChild(std::make_unique<PhLayer>("Shape"));
  node->setSize(
      {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
  auto shape = std::make_shared<PhShapeLayerComponent>();
  shape->setKind(PhShapeLayerComponent::Kind::Path);
  shape->setVectorShape(PhVectorShape2d());
  shape->setFillColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  shape->setLineColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  shape->setLineWidth(8.0f);
  node->addComponent(shape);
  node->addComponent(std::make_shared<PhRendererLayerComponent>());

  // The left side of the shape is at a fifth: 12.8 pixels.
  shape->onUpdateContent();
  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  EXPECT_NEAR(image.getPixel(32, 32).g, 1.0f, 0.02f);
  EXPECT_NEAR(image.getPixel(12, 32).r, 1.0f, 0.02f);
  EXPECT_NEAR(image.getPixel(12, 32).g, 0.0f, 0.02f);
  EXPECT_NEAR(image.getPixel(4, 32).r, 0.0f, 0.02f);

  // Open, there is no fill and no left side, which is from the last point to
  // the first.
  shape->setClosed(false);
  node->setOpacity(0.5f);
  fixture.scene.beginRenderEpoch(); // a canvas draws once a step
  shape->onUpdateContent();
  ASSERT_TRUE(fixture.readBack(image));
  EXPECT_NEAR(image.getPixel(32, 32).g, 0.0f, 0.02f);
  EXPECT_NEAR(image.getPixel(12, 32).r, 0.0f, 0.02f);
  EXPECT_NEAR(image.getPixel(51, 32).r, 0.5f, 0.02f);
}

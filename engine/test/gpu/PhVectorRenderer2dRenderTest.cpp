#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhShape2d.hpp>
#include <render/PhShapeRenderer2d.hpp>
#include <render/PhSpriteMaterial2d.hpp>
#include <render/PhVectorCanvas2d.hpp>
#include <render/PhVectorRenderer2d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// Pictures of paths, drawn and read back: what is inside, what a pen covers,
// and what clips, layers, masks, blends and blurs leave of it.
namespace {

using Canvas = PhVectorCanvas2d;
using Path = Canvas::Path;
using Blend = Canvas::Blend;
using Mask = Canvas::Mask;
constexpr int kSize = 64;
constexpr Canvas::Transform kPlain = Canvas::kIdentity;

const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f);
const PhColor kGreen(0.0f, 1.0f, 0.0f, 1.0f);
const PhColor kWhite(1.0f, 1.0f, 1.0f, 1.0f);

struct Picture {
  int width = 0;
  std::vector<uint8_t> pixels;
  std::array<int, 4> at(int x, int y) const {
    const uint8_t *p = &pixels[(static_cast<size_t>(y) * width + x) * 4];
    return {p[0], p[1], p[2], p[3]};
  }
  // How many whole pixels are covered.
  double covered() const {
    double sum = 0.0;
    for (size_t i = 3; i < pixels.size(); i += 4)
      sum += pixels[i] / 255.0;
    return sum;
  }
};

using Texel = std::array<int, 4>;
constexpr Texel kNothing = {0, 0, 0, 0};

::testing::AssertionResult near(const Texel &is, const Texel &expected,
                                int off = 1) {
  for (size_t i = 0; i < 4; ++i)
    if (std::abs(is[i] - expected[i]) > off)
      return ::testing::AssertionFailure()
             << "(" << is[0] << ", " << is[1] << ", " << is[2] << ", " << is[3]
             << ") instead of (" << expected[0] << ", " << expected[1] << ", "
             << expected[2] << ", " << expected[3] << ")";
  return ::testing::AssertionSuccess();
}

float halfToFloat(uint16_t half) {
  const int exponent = (half >> 10) & 0x1f;
  const auto mantissa = static_cast<float>(half & 0x3ff);
  const float value = exponent == 0
                          ? std::ldexp(mantissa, -24)
                          : std::ldexp(mantissa + 1024.0f, exponent - 25);
  return half & 0x8000 ? -value : value;
}

using Light = std::array<float, 4>;
// What a signal is as linear light.
float lightOf(float signal) { return std::pow(signal, 2.2f); }

::testing::AssertionResult near(const Light &is, const Light &expected,
                                float off = 0.004f) {
  for (size_t i = 0; i < 4; ++i)
    if (!(std::abs(is[i] - expected[i]) <=
          std::max(off, std::abs(expected[i]) * 0.01f)))
      return ::testing::AssertionFailure()
             << "(" << is[0] << ", " << is[1] << ", " << is[2] << ", " << is[3]
             << ") instead of (" << expected[0] << ", " << expected[1] << ", "
             << expected[2] << ", " << expected[3] << ")";
  return ::testing::AssertionSuccess();
}

class PhVectorRenderer2dRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhGpuDevice *_device = nullptr;
  PhVectorRenderer2d _renderer;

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
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    ASSERT_NE(gs, nullptr);
    _device = gs->device();
    ASSERT_NE(_device, nullptr);
  }
  void TearDown() override { _renderer.release(); }

  Picture render(const Canvas &canvas,
                 PhGpuSampleCount samples = PhGpuSampleCount::Count4) {
    Picture picture;
    picture.width = canvas.width();
    picture.pixels.assign(
        static_cast<size_t>(canvas.width()) * canvas.height() * 4, 0);
    auto target = _device->newTexture();
    target->setFormat(PhGpuTextureFormat::RGBA8);
    target->setSize(canvas.width(), canvas.height());
    target->setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
    EXPECT_TRUE(target->create());
    auto commands = _device->acquireCommandBuffer();
    EXPECT_TRUE(commands && commands->isValid());
    EXPECT_TRUE(_renderer.draw(*commands, canvas, *target, samples));
    EXPECT_TRUE(target->download(*commands, picture.pixels.data()));
    return picture;
  }

  // One in Terms::LinearLight, at places of it.
  std::vector<Light> light(const Canvas &canvas,
                           const std::vector<std::array<int, 2>> &places) {
    const auto width = static_cast<size_t>(canvas.width());
    std::vector<uint16_t> halves(width * canvas.height() * 4);
    auto target = _device->newTexture();
    target->setFormat(PhGpuTextureFormat::RGBA16F);
    target->setSize(canvas.width(), canvas.height());
    target->setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
    EXPECT_TRUE(target->create());
    auto commands = _device->acquireCommandBuffer();
    EXPECT_TRUE(commands && commands->isValid());
    EXPECT_TRUE(_renderer.draw(*commands, canvas, *target));
    EXPECT_TRUE(target->download(*commands, halves.data()));
    std::vector<Light> found;
    for (const auto &[x, y] : places) {
      const uint16_t *p = &halves[(static_cast<size_t>(y) * width + x) * 4];
      found.push_back({halfToFloat(p[0]), halfToFloat(p[1]), halfToFloat(p[2]),
                       halfToFloat(p[3])});
    }
    return found;
  }
  // As blend(), in linear light.
  Light blendLight(Blend how, const PhColor &layer, const PhColor &under) {
    Canvas canvas(kSize, kSize, Canvas::Terms::LinearLight);
    canvas.fill(Path::rect(0, 0, 32, kSize), kPlain, under);
    canvas.beginLayer();
    canvas.fill(Path::rect(0, 0, kSize, kSize), kPlain, layer);
    const int made = canvas.endLayer();
    Canvas::Show show;
    show.blend = how;
    canvas.show(made, show);
    return light(canvas, {{16, 32}})[0];
  }

  // `layer` over all of the canvas, blended with `under` in its left half.
  Texel blend(Blend how, const PhColor &layer, const PhColor &under,
              Texel *beside = nullptr) {
    Canvas canvas(kSize, kSize);
    canvas.fill(Path::rect(0, 0, 32, kSize), kPlain, under);
    canvas.beginLayer();
    canvas.fill(Path::rect(0, 0, kSize, kSize), kPlain, layer);
    const int made = canvas.endLayer();
    Canvas::Show show;
    show.blend = how;
    canvas.show(made, show);
    const Picture picture = render(canvas);
    if (beside)
      *beside = picture.at(48, 32);
    return picture.at(16, 32);
  }
};

bool PhVectorRenderer2dRender::_engineReady = false;

// A star of five points in one line that crosses itself.
Path star(float middle, float radius) {
  Path path;
  for (int i = 0; i < 5; ++i) {
    const float a = static_cast<float>(i) * 2.0f * 2.0f * 3.14159265f / 5.0f;
    const PhVector2f p(middle + radius * std::sin(a),
                       middle - radius * std::cos(a));
    if (i == 0)
      path.moveTo(p);
    else
      path.lineTo(p);
  }
  return path.close();
}

} // namespace

TEST_F(PhVectorRenderer2dRender, NothingDrawnIsTransparent) {
  const Picture picture = render(Canvas(kSize, kSize));
  EXPECT_EQ(picture.covered(), 0.0);
}

TEST_F(PhVectorRenderer2dRender, FillsWhatIsInsideAndPremultiplies) {
  Canvas canvas(kSize, kSize);
  canvas.fill(Path::rect(8, 16, 32, 24), kPlain,
              PhColor(1.0f, 0.5f, 0.0f, 0.5f));
  const Picture picture = render(canvas);
  EXPECT_TRUE(near(picture.at(8, 16), {128, 64, 0, 128}));
  EXPECT_TRUE(near(picture.at(39, 39), {128, 64, 0, 128}));
  EXPECT_EQ(picture.at(7, 16), kNothing);
  EXPECT_EQ(picture.at(8, 40), kNothing) << "Y goes down";
}

TEST_F(PhVectorRenderer2dRender, CurvesAreRoundAndTheirEdgesSmooth) {
  Canvas canvas(kSize, kSize);
  canvas.fill(Path::ellipse({32.0f, 32.0f}, {20.0f, 20.0f}), kPlain, kWhite);
  const Picture picture = render(canvas);
  EXPECT_NEAR(picture.covered(), 3.14159 * 400.0, 6.0);
  const auto partly =
      std::count_if(picture.pixels.begin(), picture.pixels.end(),
                    [](uint8_t value) { return value > 0 && value < 255; });
  EXPECT_GT(partly, 100);
}

TEST_F(PhVectorRenderer2dRender, TheRuleSaysWhatIsInsideOfALineThatCrosses) {
  Canvas canvas(kSize, kSize);
  canvas.fill(star(32.0f, 28.0f), kPlain, kRed);
  EXPECT_TRUE(near(render(canvas).at(32, 32), {255, 0, 0, 255}));

  canvas.reset(kSize, kSize);
  canvas.fill(star(32.0f, 28.0f), kPlain, kRed, PhOutlines::Rule::EvenOdd);
  // What is counted and not drawn must be gone for the next one.
  canvas.fill(Path::rect(0, 60, 4, 4), kPlain, kGreen);
  const Picture odd = render(canvas);
  EXPECT_EQ(odd.at(32, 32), kNothing);
  EXPECT_TRUE(near(odd.at(32, 12), {255, 0, 0, 255})) << "a point of it";
  EXPECT_TRUE(near(odd.at(1, 61), {0, 255, 0, 255}));
}

// A hole goes the other way round.
TEST_F(PhVectorRenderer2dRender, APathThatGoesBackCutsAHole) {
  Path path = Path::rect(8, 8, 48, 48);
  path.moveTo({24, 24})
      .lineTo({24, 40})
      .lineTo({40, 40})
      .lineTo({40, 24})
      .close();
  Canvas canvas(kSize, kSize);
  canvas.fill(path, kPlain, kRed);
  const Picture picture = render(canvas);
  EXPECT_EQ(picture.at(32, 32), kNothing);
  EXPECT_NEAR(picture.covered(), 48.0 * 48.0 - 16.0 * 16.0, 0.1);
}

TEST_F(PhVectorRenderer2dRender, APenCoversItsWidthOnceWhereItOverlaps) {
  Path path;
  path.moveTo({12, 12}).lineTo({52, 12}).lineTo({52, 52});
  Canvas::Pen pen;
  pen.width = 8.0f;
  Canvas canvas(kSize, kSize);
  canvas.stroke(path, kPlain, pen, PhColor(1.0f, 1.0f, 1.0f, 0.5f));
  Picture picture = render(canvas);
  EXPECT_TRUE(near(picture.at(52, 13), {128, 128, 128, 128}))
      << "both sides are here, and it is as see-through as anywhere";
  // Two sides, and the outer corner that a mitre fills.
  EXPECT_NEAR(picture.covered(), (40.0 * 8.0 * 2.0) * 0.5, 2.0);
  EXPECT_TRUE(near(picture.at(55, 8), {128, 128, 128, 128})) << "the mitre";
  EXPECT_EQ(picture.at(11, 12), kNothing) << "a butt end";

  pen.join = PhOutlines::Pen::Join::Bevel;
  pen.cap = PhOutlines::Pen::Cap::Square;
  canvas.reset(kSize, kSize);
  canvas.stroke(path, kPlain, pen, kWhite);
  picture = render(canvas);
  EXPECT_EQ(picture.at(55, 8), kNothing) << "bevelled";
  EXPECT_TRUE(near(picture.at(9, 12), {255, 255, 255, 255})) << "a square end";

  pen.join = PhOutlines::Pen::Join::Round;
  pen.cap = PhOutlines::Pen::Cap::Round;
  canvas.reset(kSize, kSize);
  canvas.stroke(path, kPlain, pen, kWhite);
  EXPECT_NEAR(render(canvas).covered(),
              40.0 * 8.0 * 2.0 - 16.0 + 3.14159 * 16.0 * 1.25, 2.5);
}

// Whichever way it goes, there is half a circle past the end.
TEST_F(PhVectorRenderer2dRender, ALineThatTurnsBackIsRoundThere) {
  const PhVector2f ways[] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {0.6f, 0.8f}};
  for (const PhVector2f &way : ways) {
    const PhVector2f middle(32.0f, 32.0f);
    Path path;
    path.moveTo(middle)
        .lineTo(PhVector2f(middle + way * 20.0f))
        .lineTo(PhVector2f(middle + way * 4.0f));
    Canvas::Pen pen;
    pen.width = 12.0f;
    pen.join = PhOutlines::Pen::Join::Round;
    Canvas canvas(kSize, kSize);
    canvas.stroke(path, kPlain, pen, kWhite);
    EXPECT_NEAR(render(canvas).covered(), 20.0 * 12.0 + 3.14159 * 18.0, 1.5)
        << way.x() << ", " << way.y();
  }
}

TEST_F(PhVectorRenderer2dRender, DashesAreDrawnAndLeftOutInTurn) {
  Path path;
  path.moveTo({0, 32}).lineTo({64, 32});
  Canvas::Pen pen;
  pen.width = 4.0f;
  pen.dashes = {8.0f, 8.0f};
  pen.dashOffset = 4.0f;
  Canvas canvas(kSize, kSize);
  canvas.stroke(path, kPlain, pen, kWhite);
  const Picture picture = render(canvas);
  EXPECT_NEAR(picture.covered(), 32.0 * 4.0, 0.5);
  EXPECT_EQ(picture.at(2, 32)[3], 255);
  EXPECT_EQ(picture.at(8, 32), kNothing);
  EXPECT_EQ(picture.at(16, 32)[3], 255);

  // Too small to see, and too many to count.
  pen.dashes = {1e-7f, 1e-7f};
  canvas.reset(kSize, kSize);
  canvas.stroke(path, kPlain, pen, kWhite);
  EXPECT_NEAR(render(canvas).covered(), 64.0 * 4.0, 0.5);
}

TEST_F(PhVectorRenderer2dRender, ALineThinnerThanAPixelIsFaintAndUnbroken) {
  Path path;
  path.moveTo({4, 10}).lineTo({60, 31});
  Canvas::Pen pen;
  pen.width = 0.25f;
  Canvas canvas(kSize, kSize);
  canvas.stroke(path, kPlain, pen, kWhite);
  const Picture picture = render(canvas);
  const double length = std::hypot(56.0, 21.0);
  EXPECT_NEAR(picture.covered(), length * 0.25, 1.5);
  for (int x = 6; x < 58; ++x) {
    int most = 0;
    for (int y = 0; y < kSize; ++y)
      most = std::max(most, picture.at(x, y)[3]);
    EXPECT_GT(most, 20) << "broken at " << x;
  }
}

// Against what PhVectorPaint says itself.
TEST_F(PhVectorRenderer2dRender, GradientsAreAsThePaintSays) {
  // As they are, and moved on.
  for (const float offset : {0.0f, 0.3f, -7.45f})
    for (const auto kind :
         {PhVectorPaint::Kind::Linear, PhVectorPaint::Kind::Radial,
          PhVectorPaint::Kind::Angular})
      for (const auto spread :
           {PhVectorPaint::Spread::Pad, PhVectorPaint::Spread::Reflect,
            PhVectorPaint::Spread::Repeat}) {
        PhVectorPaint paint;
        paint.kind = kind;
        paint.spread = spread;
        paint.offset = offset;
        paint.stops = {{0.1f, kRed},
                       {0.5f, {0.0f, 1.0f, 0.0f, 0.5f}},
                       {0.9f, {0.0f, 0.0f, 1.0f, 1.0f}}};
        paint.toGradient = {0.04f, 0.01f, -0.01f, 0.05f, -0.5f, -0.9f};
        paint.focal = {0.3f, -0.4f};
        paint.focalRadius = 0.1f;
        Canvas canvas(kSize, kSize);
        // The shape is twice as large as it says, and the gradient with it.
        const Canvas::Transform twice = {2.0f, 0.0f, 0.0f, 2.0f, 4.0f, 0.0f};
        canvas.fill(Path::rect(-4, 0, 64, 64), twice, paint);
        const Picture picture = render(canvas);
        int off = 0, steps = 0;
        for (int y = 1; y < kSize; y += 3)
          for (int x = 1; x < kSize; x += 3) {
            const auto at = [&](float right, float down) {
              return paint.colorAt(
                  {(static_cast<float>(x) + 0.5f + right - 4.0f) / 2.0f,
                   (static_cast<float>(y) + 0.5f + down) / 2.0f});
            };
            const PhColor c = at(0.0f, 0.0f);
            // Where it starts again there is a step, and a pixel on it has some
            // of both.
            const auto isStep = [](const PhColor &a, const PhColor &b) {
              return std::abs(a.r - b.r) + std::abs(a.b - b.b) > 0.7f;
            };
            if (isStep(at(-1.0f, 0.0f), at(1.0f, 0.0f)) ||
                isStep(at(0.0f, -1.0f), at(0.0f, 1.0f))) {
              ++steps;
              continue;
            }
            const auto is = picture.at(x, y);
            const auto to = [&](float v) {
              return static_cast<int>(std::lround(v * c.a * 255.0f));
            };
            off += !near(is, {to(c.r), to(c.g), to(c.b), to(1.0f)}, 3);
          }
        const bool again = spread == PhVectorPaint::Spread::Repeat ||
                           kind == PhVectorPaint::Kind::Angular;
        EXPECT_LT(steps, again ? 100 : 5);
        // One may be off where one that goes round starts.
        EXPECT_LE(off, kind == PhVectorPaint::Kind::Linear ? 0 : 1)
            << " kind " << static_cast<int>(kind) << " spread "
            << static_cast<int>(spread) << " offset " << offset;
      }
}

// One colour ends where another begins: the pixels on the way have some of
// both, and no other does.
TEST_F(PhVectorRenderer2dRender, AHardEdgeOfAGradientHasNoSteps) {
  using Kind = PhVectorPaint::Kind;
  const PhColor black{0.0f, 0.0f, 0.0f, 1.0f};
  const auto drawn = [&](Kind kind, const Canvas::Transform &toGradient,
                         std::vector<PhVectorPaint::Stop> stops) {
    PhVectorPaint paint;
    paint.kind = kind;
    paint.stops = std::move(stops);
    paint.toGradient = toGradient;
    Canvas canvas(kSize, kSize);
    canvas.fill(Path::rect(0, 0, kSize, kSize), kPlain, paint);
    return render(canvas);
  };
  const std::vector<PhVectorPaint::Stop> halves{{0.5f, kWhite}, {0.5f, black}};
  // Of a line that rises by one in four, each row has the part that is so.
  const float n = 1.0f / 64;
  const Picture line =
      drawn(Kind::Linear, {n, 0.0f, 0.25f * n, 0.0f, -0.12f, 0.0f}, halves);
  for (int y = 8; y < kSize - 8; ++y) {
    double white = 0.0;
    int between = 0;
    for (int x = 0; x < kSize; ++x) {
      const int is = line.at(x, y)[0];
      white += is / 255.0;
      between += is > 5 && is < 250;
    }
    EXPECT_NEAR(white, 0.62 * 64 - 0.25 * (y + 0.5), 0.1) << y;
    EXPECT_LE(between, 2) << y;
  }
  // Where it comes around, along the edge of a row, the two sides are apart.
  const Canvas::Transform middle{n, 0.0f, 0.0f, n, -0.5f, -0.5f};
  const Picture turn =
      drawn(Kind::Angular, middle, {{0.0f, black}, {1.0f, kWhite}});
  EXPECT_LT(turn.at(60, 33)[0], 12) << "where it begins, towards Y";
  EXPECT_NEAR(turn.at(31, 60)[0], 255 / 4, 4);
  EXPECT_NEAR(turn.at(4, 31)[0], 255 / 2, 4);
  EXPECT_GT(turn.at(60, 30)[0], 243);
  // Of a line that begins halfway through a pixel, that has half of both.
  const Canvas::Transform lower{n, 0.0f, 0.0f, n, -0.5f, -0.5f - 0.5f * n};
  EXPECT_NEAR(drawn(Kind::Angular, lower, {{0.0f, black}, {1.0f, kWhite}})
                  .at(56, 32)[0],
              255 / 2, 12);
  // Where one is seen through, what is left has the colour of the other.
  const Picture faint =
      drawn(Kind::Linear, {n, 0.0f, 0.0f, 0.0f, -0.5f * n, 0.0f},
            {{0.5f, kWhite}, {0.5f, {0.0f, 0.0f, 0.0f, 0.0f}}});
  const auto edge = faint.at(32, 20);
  EXPECT_NEAR(edge[3], 255 / 2, 4);
  EXPECT_NEAR(edge[0], edge[3], 2);
}

TEST_F(PhVectorRenderer2dRender, ARadialGradientStartsFromItsFocus) {
  Canvas::Paint paint;
  paint.kind = PhVectorPaint::Kind::Radial;
  paint.stops = {{0.0f, kWhite}, {1.0f, {0.0f, 0.0f, 0.0f, 1.0f}}};
  paint.toGradient = {1.0f / 32, 0.0f, 0.0f, 1.0f / 32, -1.0f, -1.0f};
  paint.focal = {0.5f, 0.0f};
  Canvas canvas(kSize, kSize);
  canvas.fill(Path::rect(0, 0, kSize, kSize), kPlain, paint);
  const Picture picture = render(canvas);
  EXPECT_GT(picture.at(48, 32)[0], 235) << "white where it starts";
  // From there to the edge, to the right and to the left.
  EXPECT_NEAR(picture.at(56, 32)[0], 255.0f * (1.0f - 8.5f / 16.0f), 3);
  EXPECT_NEAR(picture.at(24, 32)[0], 255.0f * (1.0f - 23.5f / 48.0f), 3);
}

TEST_F(PhVectorRenderer2dRender, ClipsCutEachOtherAndEndWithTheirPop) {
  Canvas canvas(kSize, kSize);
  canvas.pushClip(Path::ellipse({32, 32}, {24, 24}), kPlain);
  canvas.pushClip(Path::ellipse({48, 32}, {24, 24}), kPlain);
  canvas.fill(Path::rect(0, 0, kSize, kSize), kPlain, kRed);
  canvas.popClip();
  canvas.fill(Path::rect(0, 0, 16, kSize), kPlain, kGreen);
  canvas.popClip();
  canvas.fill(Path::rect(0, 0, 4, 4), kPlain, kWhite);
  const Picture picture = render(canvas);
  EXPECT_TRUE(near(picture.at(40, 32), {255, 0, 0, 255})) << "in both";
  EXPECT_EQ(picture.at(20, 32), kNothing) << "in the first alone";
  EXPECT_EQ(picture.at(60, 32), kNothing) << "in the second alone";
  EXPECT_TRUE(near(picture.at(12, 32), {0, 255, 0, 255}));
  EXPECT_EQ(picture.at(2, 32), kNothing) << "the first one still cuts";
  EXPECT_TRUE(near(picture.at(1, 1), {255, 255, 255, 255}));
}

TEST_F(PhVectorRenderer2dRender, AnEvenOddClipLeavesItsHoleOut) {
  Path rings = Path::rect(8, 8, 48, 48);
  const Path inner = Path::rect(24, 24, 16, 16);
  rings.steps.insert(rings.steps.end(), inner.steps.begin(), inner.steps.end());
  rings.points.insert(rings.points.end(), inner.points.begin(),
                      inner.points.end());
  Canvas canvas(kSize, kSize);
  canvas.pushClip(rings, kPlain, PhOutlines::Rule::EvenOdd);
  canvas.fill(Path::rect(0, 0, kSize, kSize), kPlain, kRed);
  const Picture picture = render(canvas);
  EXPECT_NEAR(picture.covered(), 48.0 * 48.0 - 16.0 * 16.0, 0.1);
  EXPECT_EQ(picture.at(32, 32), kNothing);
}

// Its last line leads back to where it began, or two of its points are one: the
// triangles that are nothing then may not take the others with them.
TEST_F(PhVectorRenderer2dRender, ARectangleClosedOnItselfIsWhole) {
  using Step = Path::Step;
  const std::array<PhVector2f, 4> corners{
      PhVector2f(20.25f, 56.0f), PhVector2f(20.25f, 8.5f),
      PhVector2f(42.75f, 8.5f), PhVector2f(42.75f, 56.0f)};
  const double area = 22.5 * 47.5;
  for (size_t first = 0; first < 4; ++first)
    for (size_t twice = 0; twice < 5; ++twice) { // 4: the one it began at
      Path path;
      const auto add = [&](size_t i) {
        path.steps.push_back(path.steps.empty() ? Step::Move : Step::Line);
        path.points.push_back(corners[(first + i) % 4]);
      };
      for (size_t i = 0; i < 4; ++i) {
        add(i);
        if (i == twice)
          add(i);
      }
      if (twice == 4)
        add(0);
      path.steps.push_back(Step::Close);
      Canvas canvas(kSize, kSize);
      canvas.fill(path, kPlain, kWhite);
      EXPECT_NEAR(render(canvas).covered(), area, 40.0)
          << "from corner " << first << ", " << twice << " twice";
    }
}

// As one: where they overlap is no less see-through.
TEST_F(PhVectorRenderer2dRender, ALayerFadesItsShapesAsOne) {
  Canvas canvas(kSize, kSize);
  canvas.beginLayer();
  canvas.fill(Path::rect(8, 8, 32, 32), kPlain, kRed);
  canvas.fill(Path::rect(24, 24, 32, 32), kPlain, kGreen);
  const int layer = canvas.endLayer();
  Canvas::Show show;
  show.opacity = 0.5f;
  canvas.show(layer, show);
  const Picture picture = render(canvas);
  EXPECT_TRUE(near(picture.at(10, 10), {128, 0, 0, 128}));
  EXPECT_TRUE(near(picture.at(30, 30), {0, 128, 0, 128}));
  EXPECT_EQ(picture.at(4, 4), kNothing);
}

TEST_F(PhVectorRenderer2dRender, MasksLeaveWhatTheySay) {
  const auto masked = [&](Mask how, int x) {
    Canvas canvas(kSize, kSize);
    canvas.beginLayer();
    canvas.fill(Path::rect(8, 8, 32, 48), kPlain, kRed);
    const int layer = canvas.endLayer();
    canvas.beginLayer();
    // Half there, and green: a luminance of 0.7152.
    canvas.fill(Path::rect(24, 0, 32, kSize), kPlain,
                PhColor(0.0f, 1.0f, 0.0f, 0.5f));
    const int mask = canvas.endLayer();
    Canvas::Show show;
    show.how = how;
    show.mask = mask;
    canvas.show(layer, show);
    return render(canvas).at(x, 32);
  };
  // At 12 the layer alone, at 32 both, at 48 the mask alone.
  EXPECT_EQ(masked(Mask::Alpha, 12), kNothing);
  EXPECT_TRUE(near(masked(Mask::Alpha, 32), {128, 0, 0, 128}));
  EXPECT_EQ(masked(Mask::Alpha, 48), kNothing);
  EXPECT_TRUE(near(masked(Mask::InvertedAlpha, 12), {255, 0, 0, 255}));
  EXPECT_TRUE(near(masked(Mask::InvertedAlpha, 32), {127, 0, 0, 127}));
  EXPECT_TRUE(near(masked(Mask::Luma, 32), {92, 0, 0, 92}, 2));
  EXPECT_TRUE(near(masked(Mask::InvertedLuma, 32), {163, 0, 0, 163}, 2));
  EXPECT_TRUE(near(masked(Mask::Add, 48), {128, 128, 128, 128}));
  EXPECT_TRUE(near(masked(Mask::Subtract, 32), {127, 127, 127, 127}));
  EXPECT_TRUE(near(masked(Mask::Intersect, 32), {128, 128, 128, 128}));
  EXPECT_TRUE(near(masked(Mask::Difference, 48), {128, 128, 128, 128}));
  EXPECT_TRUE(near(masked(Mask::Lighten, 32), {255, 255, 255, 255}));
  EXPECT_TRUE(near(masked(Mask::Darken, 32), {128, 128, 128, 128}));
}

TEST_F(PhVectorRenderer2dRender, BlendsWithWhatIsUnderIt) {
  const PhColor s(0.8f, 0.4f, 0.2f, 1.0f), d(0.25f, 0.5f, 0.75f, 1.0f);
  struct Case {
    Blend how;
    std::array<float, 3> expected;
  };
  const auto lum = [](float r, float g, float b) {
    return 0.3f * r + 0.59f * g + 0.11f * b;
  };
  const float up = lum(0.25f, 0.5f, 0.75f) - lum(0.8f, 0.4f, 0.2f);
  const Case cases[] = {
      {Blend::Normal, {0.8f, 0.4f, 0.2f}},
      {Blend::Multiply, {0.2f, 0.2f, 0.15f}},
      {Blend::Screen, {0.85f, 0.7f, 0.8f}},
      {Blend::Overlay, {0.4f, 0.4f, 0.6f}},
      {Blend::Darken, {0.25f, 0.4f, 0.2f}},
      {Blend::Lighten, {0.8f, 0.5f, 0.75f}},
      {Blend::ColorDodge, {1.0f, 0.8333f, 0.9375f}},
      {Blend::ColorBurn, {0.0625f, 0.0f, 0.0f}},
      {Blend::HardLight, {0.7f, 0.4f, 0.3f}},
      {Blend::SoftLight, {0.4f, 0.45f, 0.6375f}},
      {Blend::Difference, {0.55f, 0.1f, 0.55f}},
      {Blend::Exclusion, {0.65f, 0.5f, 0.65f}},
      {Blend::Hue, {0.7042f, 0.3708f, 0.2042f}},
      {Blend::Saturation, {0.2095f, 0.5095f, 0.8095f}},
      {Blend::Color, {0.8f + up, 0.4f + up, 0.2f + up}},
      {Blend::Luminosity, {0.25f - up, 0.5f - up, 0.75f - up}},
      {Blend::Add, {1.0f, 0.9f, 0.95f}},
      {Blend::HardMix, {1.0f, 0.0f, 0.0f}},
  };
  for (const Case &each : cases) {
    Texel beside{};
    const Texel is = blend(each.how, s, d, &beside);
    const auto to = [](float v) {
      return static_cast<int>(std::lround(v * 255.0f));
    };
    EXPECT_TRUE(near(
        is,
        {to(each.expected[0]), to(each.expected[1]), to(each.expected[2]), 255},
        2))
        << "blend " << static_cast<int>(each.how);
    EXPECT_TRUE(near(beside, {204, 102, 51, 255}))
        << "over nothing it is as it is, blend " << static_cast<int>(each.how);
  }
}

// Half there over half there, as the W3C puts them together.
TEST_F(PhVectorRenderer2dRender, ABlendMindsHowSeeThroughBothAre) {
  const Texel is = blend(Blend::Multiply, {1.0f, 0.5f, 0.0f, 0.5f},
                         {0.5f, 1.0f, 1.0f, 0.5f});
  // (1 - 0.5) S + (1 - 0.5) D + 0.25 S D, premultiplied.
  EXPECT_NEAR(is[0], (0.25f + 0.125f + 0.125f) * 255.0f, 2);
  EXPECT_NEAR(is[1], (0.125f + 0.25f + 0.125f) * 255.0f, 2);
  EXPECT_NEAR(is[2], (0.0f + 0.25f + 0.0f) * 255.0f, 2);
  EXPECT_NEAR(is[3], 0.75f * 255.0f, 2);
}

// A blend that reads what is there ends a pass: what was drawn before stays,
// what comes after lies over it, and a clip cuts the blend alone.
TEST_F(PhVectorRenderer2dRender, ABlendKeepsWhatIsAroundIt) {
  Canvas canvas(kSize, kSize);
  canvas.fill(Path::rect(0, 0, kSize, kSize), kPlain, kGreen);
  canvas.beginLayer();
  canvas.fill(Path::rect(0, 0, kSize, 32), kPlain, kRed);
  const int layer = canvas.endLayer();
  canvas.pushClip(Path::ellipse({32, 16}, {12, 12}), kPlain);
  Canvas::Show show;
  show.blend = Blend::Multiply;
  canvas.show(layer, show);
  canvas.popClip();
  canvas.fill(Path::rect(0, 60, kSize, 4), kPlain, kWhite);
  const Picture picture = render(canvas);
  EXPECT_TRUE(near(picture.at(32, 16), {0, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(4, 16), {0, 255, 0, 255}));
  EXPECT_TRUE(near(picture.at(32, 48), {0, 255, 0, 255}));
  EXPECT_TRUE(near(picture.at(32, 62), {255, 255, 255, 255}));
}

TEST_F(PhVectorRenderer2dRender, ABlurIsAsWideAsItSaysAndLosesNothing) {
  constexpr int kLarge = 256;
  for (const float sigma : {1.5f, 3.0f, 9.0f, 20.0f}) {
    Canvas canvas(kLarge, kLarge);
    canvas.beginLayer();
    canvas.fill(Path::rect(112, 112, 32, 32), kPlain, kWhite);
    const int layer = canvas.blur(canvas.endLayer(), {sigma, sigma});
    canvas.show(layer);
    const Picture picture = render(canvas);
    EXPECT_NEAR(picture.covered(), 1024.0, 30.0) << "sigma " << sigma;
    // Along the middle it is the difference of two error functions.
    const auto along = [&](double from) {
      const double k = 1.0 / (sigma * std::sqrt(2.0));
      return 0.5 * (std::erf((from + 16.0) * k) - std::erf((from - 16.0) * k));
    };
    for (const int x : {128, 140, 144, 150, 165})
      EXPECT_NEAR(picture.at(x, 128)[3] / 255.0,
                  along(x + 0.5 - 128.0) * along(0.5), 0.02)
          << "sigma " << sigma << " at " << x;
  }
}

TEST_F(PhVectorRenderer2dRender, ABlurAlongOneAxisLeavesTheOtherSharp) {
  Canvas canvas(kSize, kSize);
  canvas.beginLayer();
  canvas.fill(Path::rect(24, 24, 16, 16), kPlain, kWhite);
  canvas.show(canvas.blur(canvas.endLayer(), {6.0f, 0.0f}));
  const Picture picture = render(canvas);
  EXPECT_GT(picture.at(20, 32)[3], 20);
  EXPECT_EQ(picture.at(32, 22), kNothing);
  EXPECT_EQ(picture.at(32, 41), kNothing);
}

// Layers in layers, of different parts of the picture.
TEST_F(PhVectorRenderer2dRender, LayersLieWhereTheyWereDrawn) {
  Canvas canvas(200, 120);
  canvas.beginLayer();
  canvas.fill(Path::rect(150, 90, 20, 20), kPlain, kRed);
  canvas.beginLayer();
  canvas.fill(Path::rect(10, 10, 20, 20), kPlain, kGreen);
  canvas.show(canvas.endLayer());
  canvas.show(canvas.endLayer());
  const Picture picture = render(canvas);
  EXPECT_NEAR(picture.covered(), 800.0, 0.1);
  EXPECT_TRUE(near(picture.at(150, 90), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(169, 109), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(10, 10), {0, 255, 0, 255}));
  EXPECT_TRUE(near(picture.at(29, 29), {0, 255, 0, 255}));
}

TEST_F(PhVectorRenderer2dRender, OneSampleAPixelDrawsToo) {
  Canvas canvas(kSize, kSize);
  canvas.beginLayer();
  canvas.fill(Path::rect(8, 8, 16, 16), kPlain, kRed);
  canvas.show(canvas.endLayer());
  const Picture picture = render(canvas, PhGpuSampleCount::Count1);
  EXPECT_NEAR(picture.covered(), 256.0, 0.1);
}

// However many layers there are and whatever parts they are of, the textures
// they are drawn on are few.
TEST_F(PhVectorRenderer2dRender, LayersTakeTurnsOnFewTextures) {
  constexpr int kLarge = 1024;
  Canvas canvas(kLarge, kLarge);
  uint64_t most = 0;
  for (int frame = 0; frame < 30; ++frame) {
    canvas.reset(kLarge, kLarge);
    for (int i = 0; i < 20; ++i) {
      canvas.beginLayer();
      const float size =
          30.0f + static_cast<float>((i * 53 + frame * 37) % 990);
      canvas.fill(Path::rect(3.5f, 3.5f, size, 1000.0f - size), kPlain, kRed);
      canvas.show(canvas.endLayer());
    }
    render(canvas);
    most = std::max(most, _renderer.lastCost().sharedBytes);
    // Broken off now and then to let go of what it has shown.
    EXPECT_LT(_renderer.lastCost().passes, 40u);
  }
  // What is drawn on, with 4 samples of 8 bytes, or of 12 where the stencil has
  // a depth of 32 bits with it (Apple's GPUs), and up to 4 pictures' worth of
  // layers; of each the smaller sizes, too. All 20 at once would be more.
  const bool isSmall = _device->supportsTextureFormat(
      PhGpuTextureFormat::D24S8, PhGpuTextureType::Texture2D,
      PhGpuTextureUsage::DepthStencilTarget);
  EXPECT_LT(most,
            uint64_t{kLarge} * kLarge * ((isSmall ? 32 : 48) + 4 * 4) * 4 / 3);
}

// Breaking a pass off must not be seen: the first and the last are there, in
// their order, and so is what lies between.
TEST_F(PhVectorRenderer2dRender, ManyLayersLieOverOneAnotherInTheirOrder) {
  Canvas canvas(kSize, kSize);
  canvas.fill(Path::rect(0, 0, kSize, kSize), kPlain, kGreen);
  for (int i = 0; i < 12; ++i) {
    canvas.beginLayer();
    canvas.fill(Path::rect(static_cast<float>(i * 4), 0, 60.0f - i * 4, kSize),
                kPlain, i % 2 ? kRed : kWhite);
    canvas.show(canvas.endLayer());
  }
  const Picture picture = render(canvas);
  EXPECT_GT(_renderer.lastCost().passes, 13u);
  for (int i = 0; i < 12; ++i)
    EXPECT_TRUE(near(picture.at(i * 4 + 1, 32),
                     i % 2 ? Texel{255, 0, 0, 255} : Texel{255, 255, 255, 255}))
        << i;
  EXPECT_TRUE(near(picture.at(62, 32), {0, 255, 0, 255}));
}

// Red, green / blue, half a white: each `side` pixels large.
std::shared_ptr<PhImage> fourColors(int side) {
  auto image =
      std::make_shared<PhImage>(side * 2, side * 2, PhPixelFormat::RGBA8);
  for (int y = 0; y < side * 2; ++y)
    for (int x = 0; x < side * 2; ++x)
      image->setPixel(x, y,
                      y < side   ? x < side ? kRed : kGreen
                      : x < side ? PhColor(0.0f, 0.0f, 1.0f, 1.0f)
                                 : PhColor(1.0f, 1.0f, 1.0f, 0.5f));
  return image;
}

TEST_F(PhVectorRenderer2dRender, DrawsAnImageWhereItIsPut) {
  Canvas canvas(kSize, kSize);
  // Turned by a quarter: what was right is down, and what was down is left.
  canvas.drawImage(fourColors(8), {0.0f, 2.0f, -2.0f, 0.0f, 48.0f, 16.0f});
  const Picture picture = render(canvas);
  EXPECT_TRUE(near(picture.at(40, 24), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(40, 40), {0, 255, 0, 255}));
  EXPECT_TRUE(near(picture.at(24, 24), {0, 0, 255, 255}));
  EXPECT_TRUE(near(picture.at(24, 40), {128, 128, 128, 128}));
  EXPECT_EQ(picture.at(15, 40), kNothing);
  EXPECT_EQ(picture.at(48, 40), kNothing);
  EXPECT_NEAR(picture.covered(), 1024.0 * 7.0 / 8.0, 4.0);
}

TEST_F(PhVectorRenderer2dRender, AnImageMadeSmallShowsAllOfIt) {
  auto image = std::make_shared<PhImage>(256, 256, PhPixelFormat::RGBA8);
  for (int y = 0; y < 256; ++y) // every fourth line
    for (int x = 0; x < 256; ++x)
      image->setPixel(x, y, y % 4 ? PhColor(0.0f, 0.0f, 0.0f, 1.0f) : kWhite);
  Canvas canvas(kSize, kSize);
  canvas.drawImage(image, {0.125f, 0.0f, 0.0f, 0.125f, 0.0f, 0.0f}, 0.5f);
  const Picture picture = render(canvas);
  for (int y = 4; y < 28; ++y)
    EXPECT_TRUE(near(picture.at(16, y), {32, 32, 32, 128}, 3)) << y;
}

TEST_F(PhVectorRenderer2dRender, AnImageFillsAnyPathAndIsClipped) {
  Canvas canvas(kSize, kSize);
  Canvas::Paint paint;
  paint.image = fourColors(16);
  paint.toGradient = {1.0f / 64.0f, 0.0f, 0.0f, 1.0f / 64.0f, 0.0f, 0.0f};
  canvas.pushClip(Path::rect(0, 0, 32, 64), kPlain);
  canvas.fill(Path::ellipse({32.0f, 32.0f}, {30.0f, 30.0f}), kPlain, paint);
  canvas.popClip();
  // Another one, and the same again, in one picture.
  canvas.drawImage(fourColors(1), {4.0f, 0.0f, 0.0f, 4.0f, 56.0f, 0.0f});
  canvas.fill(Path::rect(56, 56, 8, 8), kPlain, paint);
  const Picture picture = render(canvas);
  EXPECT_TRUE(near(picture.at(20, 20), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(20, 44), {0, 0, 255, 255}));
  EXPECT_EQ(picture.at(1, 1), kNothing);
  EXPECT_EQ(picture.at(40, 32), kNothing);
  EXPECT_TRUE(near(picture.at(56, 0), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(60, 60), {128, 128, 128, 128}));
}

TEST_F(PhVectorRenderer2dRender, TonesTakeThePlaceOfALayersColours) {
  Canvas canvas(kSize, kSize);
  const auto layer = [&] {
    canvas.beginLayer();
    canvas.fill(Path::rect(0, 0, 16, kSize), kPlain,
                PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas.fill(Path::rect(16, 0, 16, kSize), kPlain,
                PhColor(0.5f, 0.5f, 0.5f, 1.0f));
    canvas.fill(Path::rect(32, 0, 16, kSize), kPlain,
                PhColor(1.0f, 1.0f, 1.0f, 0.5f));
    return canvas.endLayer();
  };
  Canvas::Show show;
  show.tones = {kRed, kGreen, PhColor(0.0f, 0.0f, 1.0f, 1.0f), 1.0f};
  canvas.show(layer(), show);
  Picture picture = render(canvas);
  EXPECT_TRUE(near(picture.at(8, 32), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(24, 32), {0, 254, 1, 255}, 2));
  EXPECT_TRUE(near(picture.at(40, 32), {0, 0, 128, 128}));
  EXPECT_EQ(picture.at(56, 32), kNothing);

  // One colour, half seen through, for half of its own; and faded as a whole.
  canvas.reset(kSize, kSize);
  const PhColor half(1.0f, 0.0f, 0.0f, 0.5f);
  show.tones = {half, half, half, 0.5f};
  show.opacity = 0.5f;
  canvas.show(layer(), show);
  picture = render(canvas);
  EXPECT_TRUE(near(picture.at(8, 32), {32, 0, 0, 96}));
  EXPECT_TRUE(near(picture.at(40, 32), {48, 32, 32, 48}));
}

TEST_F(PhVectorRenderer2dRender, AMovedLayerLeavesItsMaskWhereItIs) {
  Canvas canvas(kSize, kSize);
  canvas.beginLayer();
  canvas.fill(Path::rect(8, 8, 16, 16), kPlain, kRed);
  const int layer = canvas.endLayer();
  canvas.beginLayer();
  canvas.fill(Path::rect(0, 0, 36, kSize), kPlain, kWhite);
  const int mask = canvas.endLayer();
  Canvas::Show show;
  show.offset = {16.0f, 24.0f};
  show.how = Mask::Alpha;
  show.mask = mask;
  canvas.show(layer, show);
  Picture picture = render(canvas);
  EXPECT_TRUE(near(picture.at(24, 32), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(35, 47), {255, 0, 0, 255}));
  EXPECT_NEAR(picture.covered(), 12.0 * 16.0, 0.1);

  // By less than a pixel, and out of the picture.
  canvas.reset(kSize, kSize);
  canvas.beginLayer();
  canvas.fill(Path::rect(8, 8, 16, 16), kPlain, kRed);
  const int again = canvas.endLayer();
  show = {};
  show.offset = {0.5f, 0.0f};
  canvas.show(again, show);
  show.offset = {-1e9f, 1e30f};
  canvas.show(again, show);
  picture = render(canvas);
  EXPECT_TRUE(near(picture.at(8, 12), {128, 0, 0, 128}));
  EXPECT_TRUE(near(picture.at(24, 12), {128, 0, 0, 128}));
  EXPECT_NEAR(picture.covered(), 256.0, 0.5);
}

// What a file may say must not take all the memory: a line in dashes too small
// to be seen is a whole one, and at some point nothing more is taken.
TEST_F(PhVectorRenderer2dRender, SmallDashesAndCountlessShapesHaveAnEnd) {
  Canvas canvas(kSize, kSize);
  Canvas::Pen pen;
  pen.width = 2.0f;
  pen.cap = PhOutlines::Pen::Cap::Round;
  Path line;
  line.moveTo({0.0f, 32.0f}).lineTo({64.0f, 32.0f});
  pen.dashes = {1e-6f, 1e-6f};
  canvas.stroke(line, kPlain, pen, kRed);
  EXPECT_LT(canvas.corners().size(), 1000u);
  pen.dashes.assign(1000, 1e-3f);
  pen.dashes.push_back(1.0f);
  canvas.stroke(line, kPlain, pen, kRed);
  EXPECT_LT(canvas.corners().size(), 8000u * 100u);
  EXPECT_TRUE(near(render(canvas).at(32, 32), {255, 0, 0, 255}));

  canvas.reset(kSize, kSize);
  Path many;
  for (int i = 0; i < 100000; ++i)
    many.lineTo({static_cast<float>(i % 64), static_cast<float>(i % 63)});
  for (int i = 0; i < 200; ++i)
    canvas.fill(many, kPlain, kRed);
  EXPECT_LT(canvas.corners().size(), size_t{20} << 20);
}

// Numbers no picture has must not hang or bring anything down.
TEST_F(PhVectorRenderer2dRender, SurvivesWhatIsNoShape) {
  const float inf = INFINITY, nan = NAN;
  Path path;
  path.moveTo({nan, 0}).lineTo({inf, 5}).cubicTo({0, 0}, {-inf, 1}, {nan, nan});
  path.close();
  Path torn; // more steps than points
  torn.steps = {Path::Step::Cubic, Path::Step::Line, Path::Step::Close};
  torn.points = {{1, 1}};
  Canvas::Pen pen;
  pen.width = 3.0f;
  pen.dashes = {nan, 2.0f};
  Canvas canvas(kSize, kSize);
  for (const Path &each : {path, torn, Path{}}) {
    canvas.fill(each, kPlain, kRed);
    canvas.stroke(each, kPlain, pen, kRed);
    canvas.stroke(each, {nan, 0, 0, 1, 0, 0}, pen, kRed);
    canvas.pushClip(each, kPlain);
    canvas.popClip();
  }
  canvas.popClip();
  EXPECT_EQ(canvas.endLayer(), -1);
  canvas.show(7);
  canvas.show(canvas.blur(-1, {3.0f, 3.0f}));
  canvas.fill(Path::rect(0, 0, 8, 8), kPlain, kGreen);
  EXPECT_TRUE(near(render(canvas).at(4, 4), {0, 255, 0, 255}));
}

TEST_F(PhVectorRenderer2dRender, LinearLightHasTheSameColours) {
  Canvas canvas(kSize, kSize, Canvas::Terms::LinearLight);
  canvas.fill(Path::rect(0, 0, 16, 16), kPlain, PhColor(0.5f, 0.2f, 1.0f));
  canvas.fill(Path::rect(16, 0, 16, 16), kPlain,
              PhColor(0.5f, 3.0f, 0.0f, 0.5f));
  Canvas::Paint paint;
  paint.kind = PhVectorPaint::Kind::Linear;
  paint.stops = {{0.0f, PhColor(0.0f, 1.0f, 0.0f, 1.0f)},
                 {1.0f, PhColor(2.0f, 0.0f, 0.0f, 1.0f)}};
  paint.toGradient = {1.0f / 65.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
  canvas.fill(Path::rect(0, 16, kSize, 16), kPlain, paint);
  auto image = std::make_shared<PhImage>(16, 16, PhPixelFormat::RGBA8);
  for (size_t i = 0; i < 16 * 16; ++i) {
    const uint8_t texel[] = {128, 255, 0, 128};
    std::copy(std::begin(texel), std::end(texel), image->data() + i * 4);
  }
  canvas.drawImage(image, {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 32.0f}, 0.5f);
  const auto is = light(canvas, {{8, 8}, {24, 8}, {32, 24}, {8, 40}, {40, 50}});
  EXPECT_TRUE(near(is[0], {lightOf(0.5f), lightOf(0.2f), 1.0f, 1.0f}));
  EXPECT_TRUE(
      near(is[1], {lightOf(0.5f) * 0.5f, lightOf(3.0f) * 0.5f, 0.0f, 0.5f}));
  EXPECT_TRUE(near(is[2], {1.0f, lightOf(0.5f), 0.0f, 1.0f}))
      << "halfway between two colours is where it is as a signal";
  const float there = 128.0f / 255.0f * 0.5f;
  EXPECT_TRUE(near(
      is[3], {lightOf(128.0f / 255.0f) * there, there, 0.0f, there}, 0.006f));
  EXPECT_TRUE(near(is[4], {0.0f, 0.0f, 0.0f, 0.0f}));
}

// A blend is about what the eye sees; light itself adds up.
TEST_F(PhVectorRenderer2dRender, BlendsLookTheSameInLinearLight) {
  const PhColor s(0.8f, 0.4f, 0.2f, 1.0f), d(0.25f, 0.5f, 0.75f, 1.0f);
  for (int i = 0; i <= static_cast<int>(Blend::HardMix); ++i) {
    const auto how = static_cast<Blend>(i);
    if (how == Blend::Add)
      continue;
    const Texel signal = blend(how, s, d);
    const Light is = blendLight(how, s, d);
    for (size_t c = 0; c < 3; ++c)
      EXPECT_NEAR(std::pow(std::max(is[c], 0.0f), 1.0f / 2.2f),
                  signal[c] / 255.0f, 0.01f)
          << "blend " << i << ", " << c;
    EXPECT_NEAR(is[3], 1.0f, 0.002f) << "blend " << i;
  }
  EXPECT_TRUE(
      near(blendLight(Blend::Add, s, d),
           {lightOf(0.8f) + lightOf(0.25f), lightOf(0.4f) + lightOf(0.5f),
            lightOf(0.2f) + lightOf(0.75f), 1.0f}));
  // Half there over half there.
  const PhColor a(1.0f, 0.5f, 0.0f, 0.5f), b(0.5f, 1.0f, 1.0f, 0.5f);
  const float half = lightOf(0.5f);
  EXPECT_TRUE(near(blendLight(Blend::Multiply, a, b),
                   {0.25f + 0.25f * half + 0.25f * half,
                    0.25f * half + 0.25f + 0.25f * half, 0.25f, 0.75f}));
  EXPECT_TRUE(near(blendLight(Blend::Screen, a, b),
                   {0.25f + 0.25f * half + 0.25f, 0.25f * half + 0.25f + 0.25f,
                    0.25f + 0.25f, 0.75f}));
}

TEST_F(PhVectorRenderer2dRender, LightAboveWhiteComesThroughLayers) {
  Canvas canvas(kSize, kSize, Canvas::Terms::LinearLight);
  const float bright = lightOf(2.0f);
  canvas.beginLayer();
  canvas.fill(Path::rect(-200, -200, 600, 600), kPlain,
              PhColor(2.0f, 1.0f, 0.0f, 1.0f));
  const int layer = canvas.endLayer();
  canvas.beginLayer();
  // Of a mask nothing is brighter than white.
  canvas.fill(Path::rect(0, 16, kSize, 16), kPlain, PhColor(0.5f, 0.5f, 0.5f));
  canvas.fill(Path::rect(0, 32, kSize, 16), kPlain, PhColor(3.0f, 3.0f, 3.0f));
  const int mask = canvas.endLayer();
  Canvas::Show show;
  show.mask = mask;
  show.how = Mask::Luma;
  canvas.pushClip(Path::rect(0, 0, 32, kSize), kPlain);
  canvas.show(layer, show);
  canvas.popClip();
  show.how = Mask::InvertedLuma;
  show.opacity = 0.5f;
  canvas.pushClip(Path::rect(32, 0, 32, kSize), kPlain);
  canvas.show(layer, show);
  canvas.popClip();
  const auto is =
      light(canvas, {{16, 8}, {16, 24}, {16, 40}, {48, 8}, {48, 24}, {48, 40}});
  EXPECT_TRUE(near(is[0], {0.0f, 0.0f, 0.0f, 0.0f}));
  EXPECT_TRUE(near(is[1], {bright * 0.5f, 0.5f, 0.0f, 0.5f}));
  EXPECT_TRUE(near(is[2], {bright, 1.0f, 0.0f, 1.0f}));
  EXPECT_TRUE(near(is[3], {bright * 0.5f, 0.5f, 0.0f, 0.5f}));
  EXPECT_TRUE(near(is[4], {bright * 0.25f, 0.25f, 0.0f, 0.25f}));
  EXPECT_TRUE(near(is[5], {0.0f, 0.0f, 0.0f, 0.0f}));

  // Out of focus, twice over itself and in other colours.
  canvas.reset(kSize, kSize, Canvas::Terms::LinearLight);
  canvas.beginLayer();
  canvas.fill(Path::rect(0, 0, 32, kSize), kPlain,
              PhColor(2.0f, 0.5f, 0.0f, 1.0f));
  const int edge = canvas.endLayer();
  const int soft = canvas.blur(edge, {3.0f, 0.0f});
  canvas.show(soft);
  show = {};
  show.blend = Blend::Add;
  canvas.pushClip(Path::rect(0, 0, kSize, 16), kPlain);
  canvas.show(edge, show);
  canvas.popClip();
  show = {};
  const PhColor black(0.0f, 0.0f, 0.0f, 1.0f), grey(0.5f, 0.5f, 0.5f, 1.0f);
  show.tones = {black, grey, kWhite, 1.0f};
  canvas.beginLayer();
  canvas.fill(Path::rect(0, 48, kSize, 16), kPlain, grey);
  canvas.show(canvas.endLayer(), show);
  const auto then = light(canvas, {{16, 8}, {16, 32}, {31, 32}, {16, 56}});
  EXPECT_TRUE(near(then[0], {bright * 2.0f, lightOf(0.5f) * 2.0f, 0.0f, 1.0f}));
  EXPECT_TRUE(near(then[1], {bright, lightOf(0.5f), 0.0f, 1.0f}));
  const float left = 0.5f * std::erfc(-0.5f / 3.0f / std::sqrt(2.0f));
  EXPECT_TRUE(
      near(then[2], {bright * left, lightOf(0.5f) * left, 0.0f, left}, 0.03f));
  EXPECT_TRUE(near(then[3], {lightOf(0.5f), lightOf(0.5f), lightOf(0.5f), 1.0f},
                   0.01f));
}

TEST_F(PhVectorRenderer2dRender, OnlyATextureOfItsTermsIsDrawnInto) {
  for (const auto terms : {Canvas::Terms::Signal, Canvas::Terms::LinearLight}) {
    Canvas canvas(kSize, kSize, terms);
    canvas.fill(Path::rect(0, 0, 16, 16), kPlain, kRed);
    auto target = _device->newTexture();
    target->setFormat(terms == Canvas::Terms::Signal
                          ? PhGpuTextureFormat::RGBA16F
                          : PhGpuTextureFormat::RGBA8);
    target->setSize(kSize, kSize);
    target->setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
    ASSERT_TRUE(target->create());
    auto commands = _device->acquireCommandBuffer();
    ASSERT_TRUE(commands && commands->isValid());
    EXPECT_FALSE(_renderer.draw(*commands, canvas, *target));
  }
}

// Several of them in one pass, and other things in between: as if each had a
// pass of its own.
TEST_F(PhVectorRenderer2dRender, SeveralShareAPassWithWhatIsBetween) {
  std::vector<Canvas> pictures(4, Canvas(kSize, kSize));
  // One that is still clipped at its end, one with a layer and a curve, one of
  // nothing, and one all over.
  pictures[0].pushClip(star(32.0f, 30.0f), kPlain);
  pictures[0].fill(Path::rect(0, 0, kSize, kSize), kPlain, kRed);
  pictures[1].beginLayer();
  pictures[1].fill(star(24.0f, 20.0f), kPlain, kGreen);
  Canvas::Pen pen;
  pen.width = 5.0f;
  pictures[1].stroke(star(40.0f, 20.0f), kPlain, pen, kWhite);
  Canvas::Show show;
  show.opacity = 0.5f;
  pictures[1].show(pictures[1].endLayer(), show);
  pictures[3].fill(star(40.0f, 22.0f), kPlain, PhColor(0.2f, 0.4f, 1.0f, 0.7f));
  const std::array<const Canvas *, 4> all = {&pictures[0], &pictures[1],
                                             &pictures[2], &pictures[3]};
  // A bar after each.
  const PhShape2d rect = PhShape2d::rect();
  const PhSpriteMaterial2d material;
  std::array<PhShapeRenderer2d, 4> bars;

  for (const auto samples :
       {PhGpuSampleCount::Count1, PhGpuSampleCount::Count4}) {
    SCOPED_TRACE(static_cast<int>(samples));
    const auto draw = [&](bool together) {
      Picture picture;
      picture.width = kSize;
      picture.pixels.assign(kSize * kSize * 4, 0);
      const auto texture = [&](PhGpuSampleCount count) {
        auto made = _device->newTexture();
        made->setFormat(PhGpuTextureFormat::RGBA8);
        made->setSize(kSize, kSize);
        made->setSampleCount(count);
        made->setUsage(count == PhGpuSampleCount::Count1
                           ? PhGpuTextureUsage::ColorTarget |
                                 PhGpuTextureUsage::Sampler
                           : PhGpuTextureUsage::ColorTarget);
        EXPECT_TRUE(made->create());
        return made;
      };
      const auto result = texture(PhGpuSampleCount::Count1);
      const auto drawn =
          samples == PhGpuSampleCount::Count1 ? nullptr : texture(samples);
      PhGpuColorTargetInfo onto;
      onto.texture = drawn ? drawn.get() : result.get();
      onto.resolveTexture = drawn ? result.get() : nullptr;
      onto.keepSamples = drawn != nullptr;
      onto.clear = true;
      onto.clearColor = PhColor(0.1f, 0.1f, 0.1f, 1.0f);
      auto commands = _device->acquireCommandBuffer();
      EXPECT_TRUE(commands && commands->isValid());
      const auto bar = [&](size_t i) {
        PhShapeDraw2d what;
        what.shape = &rect;
        what.material = &material;
        what.mvp(0, 0) = 2.0f;
        what.mvp(0, 3) = -1.0f;
        what.mvp(1, 1) = 0.3f;
        what.mvp(1, 3) = 0.6f - 0.4f * static_cast<float>(i);
        what.tint = PhColor(0.9f, 0.3f * static_cast<float>(i), 0.6f, 0.8f);
        what.sampleCount = samples;
        commands->setScissor({0, 0, kSize, kSize});
        EXPECT_TRUE(bars[i].draw(*commands, what));
      };
      if (together) {
        auto stencil = PhVectorRenderer2d::stencilTarget(
            _renderer.begin(*commands, all, *onto.texture));
        EXPECT_NE(stencil.texture, nullptr);
        EXPECT_EQ(commands->depthStencilFormat(), PhGpuTextureFormat::Unknown);
        if (!stencil.texture || !commands->beginRenderPass(&onto, 1, &stencil))
          return picture;
        EXPECT_EQ(commands->depthStencilFormat(),
                  PhVectorRenderer2d::stencilFormat());
        for (size_t i = 0; i < all.size(); ++i) {
          _renderer.drawNext(*commands);
          bar(i);
        }
        commands->endRenderPass();
        _renderer.end();
      } else {
        for (size_t i = 0; i < all.size(); ++i) {
          EXPECT_TRUE(_renderer.drawOver(*commands, *all[i], onto));
          onto.clear = false;
          EXPECT_TRUE(commands->beginRenderPass(&onto, 1));
          bar(i);
          commands->endRenderPass();
        }
      }
      EXPECT_TRUE(result->download(*commands, picture.pixels.data()));
      return picture;
    };
    const Picture apart = draw(false), together = draw(true);
    // The clip of the first one is not that of the last.
    EXPECT_GT(apart.at(57, 34)[2], 180);
    int wrong = 0;
    for (size_t i = 0; i < apart.pixels.size(); ++i)
      wrong += std::abs(apart.pixels[i] - together.pixels[i]) > 1;
    EXPECT_EQ(wrong, 0);
  }
}

// What cannot be one pass is not begun, and the next one can be.
TEST_F(PhVectorRenderer2dRender, OnlyPicturesOfOneSizeShareAPass) {
  auto target = _device->newTexture();
  target->setFormat(PhGpuTextureFormat::RGBA8);
  target->setSize(kSize, kSize);
  target->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  ASSERT_TRUE(target->create());
  auto commands = _device->acquireCommandBuffer();
  ASSERT_TRUE(commands && commands->isValid());
  Canvas one(kSize, kSize), wide(kSize * 2, kSize),
      light(kSize, kSize, Canvas::Terms::LinearLight);
  for (Canvas *each : {&one, &wide, &light})
    each->fill(star(32.0f, 20.0f), kPlain, kRed);
  for (const Canvas *other : {&wide, &light}) {
    const std::array<const Canvas *, 2> both = {&one, other};
    EXPECT_EQ(_renderer.begin(*commands, both, *target), nullptr);
  }
  EXPECT_EQ(_renderer.begin(*commands, {}, *target), nullptr);
  const std::array<const Canvas *, 2> both = {&one, &one};
  EXPECT_NE(_renderer.begin(*commands, both, *target), nullptr);
  _renderer.end();
}

// Over what is there already, in a pass that somebody else set up.
TEST_F(PhVectorRenderer2dRender, DrawsOverWhatIsThere) {
  auto target = _device->newTexture();
  target->setFormat(PhGpuTextureFormat::RGBA8);
  target->setSize(kSize, kSize);
  target->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  ASSERT_TRUE(target->create());
  auto commands = _device->acquireCommandBuffer();
  ASSERT_TRUE(commands && commands->isValid());
  PhGpuColorTargetInfo onto;
  onto.texture = target.get();
  onto.clear = true;
  onto.clearColor = PhColor(0.0f, 0.0f, 1.0f, 1.0f);
  Canvas canvas(kSize, kSize);
  canvas.fill(Path::rect(0, 0, 32, kSize), kPlain, PhColor(0.6f, 0, 0, 1.0f));
  ASSERT_TRUE(_renderer.drawOver(*commands, canvas, onto));

  onto.clear = false;
  canvas.reset(kSize, kSize);
  Canvas::Paint paint(PhColor(0.5f, 0.4f, 0.2f, 1.0f));
  paint.blend = PhBlendMode2d::Additive;
  canvas.fill(Path::rect(0, 0, kSize, 16), kPlain, paint);
  paint.blend = PhBlendMode2d::Multiply;
  canvas.fill(Path::rect(0, 16, kSize, 16), kPlain, paint);
  paint.opacity = 0.5f;
  canvas.fill(Path::rect(0, 32, kSize, 16), kPlain, paint);
  ASSERT_TRUE(_renderer.drawOver(*commands, canvas, onto));

  // One of another size is not drawn, and nothing is begun.
  canvas.reset(kSize * 2, kSize);
  EXPECT_FALSE(_renderer.drawOver(*commands, canvas, onto));

  Picture picture;
  picture.width = kSize;
  picture.pixels.assign(kSize * kSize * 4, 0);
  ASSERT_TRUE(target->download(*commands, picture.pixels.data()));
  EXPECT_TRUE(near(picture.at(16, 8), {255, 102, 51, 255}, 2));
  EXPECT_TRUE(near(picture.at(48, 8), {128, 102, 255, 255}, 2));
  EXPECT_TRUE(near(picture.at(16, 24), {77, 0, 0, 255}, 2));
  EXPECT_TRUE(near(picture.at(48, 24), {0, 0, 51, 255}, 2));
  EXPECT_TRUE(near(picture.at(48, 40), {0, 0, 153, 255}, 2));
  EXPECT_TRUE(near(picture.at(16, 56), {153, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(48, 56), {0, 0, 255, 255}));
}

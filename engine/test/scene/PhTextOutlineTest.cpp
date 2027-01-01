#include "core/PhGradient.hpp"
#include "core/PhVectorDocument.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "render/PhMaterial2d.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhTextMaterial2d.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/composite/components/PhTextOutlineLayerComponent.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// The lines around a Text beside the one of its own.
namespace {

using Animator = PhTextAnimatorLayerComponent;
using Outline = PhTextOutlineLayerComponent;
using Text = PhTextLayerComponent;
using Fill = Text::Fill;

const PhColor kRed{1.0f, 0.0f, 0.0f, 1.0f};
const PhColor kBlue{0.0f, 0.0f, 1.0f, 0.5f};

class PhTextOutlineTest : public ::testing::Test {
protected:
  void SetUp() override {
    text = std::make_shared<Text>();
    for (const char *path :
         {"/usr/share/fonts/TTF/DejaVuSans.ttf",
          "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
          "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
          "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
          "/System/Library/Fonts/Supplemental/Arial.ttf",
          "C:/Windows/Fonts/arial.ttf"})
      if (std::filesystem::exists(path)) {
        auto font = std::make_shared<PhFileFontResource>();
        font->setSourcePath(path);
        text->setFont(PhRef<PhFontResource>(
            std::static_pointer_cast<PhFontResource>(font)));
        text->setFontSize(100);
        text->setText("HIH");
        layer.addComponent(text);
        return;
      }
    GTEST_SKIP() << "no TrueType font available on host";
  }
  std::shared_ptr<Outline> around(float width, const PhColor &color) {
    auto made = std::make_shared<Outline>();
    made->setLineWidth(width);
    made->setLineColor(color);
    layer.addComponent(made);
    return made;
  }
  std::shared_ptr<Animator> animate() {
    auto made = std::make_shared<Animator>();
    made->setSelection(Animator::Selection::Range);
    layer.addComponent(made);
    return made;
  }
  std::vector<Text::Overlay> drawn() {
    text->onUpdateContent();
    const auto all = text->overlays();
    return {all.begin(), all.end()};
  }
  // How far a shape reaches to the left, in pixels of the layer.
  float leftOf(const PhShape2d &shape) const {
    float left = std::numeric_limits<float>::infinity();
    for (size_t i = 0; i < shape.vertices.size(); i += shape.floatsPerVertex())
      left = std::min(left, shape.vertices[i]);
    return left * text->contentSize().x();
  }
  // How large the area is that its triangles cover, in pixels, and where that
  // begins and ends.
  struct Covers {
    float area = 0.0f, left = 1e9f, right = -1e9f, bottom = 1e9f, top = -1e9f;
  };
  Covers coveredBy(const PhShape2d &shape) const {
    const size_t stride = shape.floatsPerVertex();
    const auto at = [&](uint32_t index) {
      return PhVector2f(
          shape.vertices[index * stride] * text->contentSize().x(),
          shape.vertices[index * stride + 1] * text->contentSize().y());
    };
    Covers covers;
    for (size_t i = 0; i + 2 < shape.indices.size(); i += 3) {
      const PhVector2f a = at(shape.indices[i]), b = at(shape.indices[i + 1]),
                       c = at(shape.indices[i + 2]);
      covers.area += std::abs((b.x() - a.x()) * (c.y() - a.y()) -
                              (b.y() - a.y()) * (c.x() - a.x())) *
                     0.5f;
      for (const PhVector2f &p : {a, b, c}) {
        covers.left = std::min(covers.left, p.x());
        covers.right = std::max(covers.right, p.x());
        covers.bottom = std::min(covers.bottom, p.y());
        covers.top = std::max(covers.top, p.y());
      }
    }
    return covers;
  }
  static PhColor colorOf(const Text::Overlay &overlay) {
    const auto *solid =
        dynamic_cast<const PhTextMaterial2d *>(overlay.material);
    EXPECT_TRUE(solid);
    return solid ? solid->color : PhColor();
  }

  PhLayer layer{"Text"};
  std::shared_ptr<Text> text;
};

} // namespace

TEST_F(PhTextOutlineTest, EachLiesAroundTheOneBeforeIt) {
  text->setOutlineWidth(4.0f);
  text->setOutlineColor(kRed);
  auto first = around(6.0f, kBlue), second = around(10.0f, kRed);
  auto all = drawn();
  const float left = leftOf(*text->shape());
  ASSERT_EQ(all.size(), 3u);
  // What is farthest out is under all others.
  const float reach[] = {10.0f, 5.0f, 2.0f};
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_TRUE(all[i].under);
    EXPECT_NEAR(leftOf(*all[i].shape), left - reach[i], 0.02f) << i;
  }
  EXPECT_EQ(colorOf(all[1]), kBlue);
  EXPECT_NEAR(text->shownBeyond(), 10.0f, 1e-5f);

  // Only the text's own can be over the letters.
  text->setOutlineBehind(false);
  all = drawn();
  ASSERT_EQ(all.size(), 3u);
  EXPECT_TRUE(all[0].under && all[1].under);
  EXPECT_FALSE(all[2].under);

  // One that is not there takes no room.
  first->setEnabled(false);
  all = drawn();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_NEAR(leftOf(*all[0].shape), left - 7.0f, 0.02f);
  first->setEnabled(true);
  first->setPaint(Fill::None);
  text->setOutlineWidth(0.0f);
  all = drawn();
  ASSERT_EQ(all.size(), 1u);
  EXPECT_NEAR(leftOf(*all[0].shape), left - 5.0f, 0.02f);
  EXPECT_NEAR(text->shownBeyond(), 5.0f, 1e-5f);
  layer.removeComponent(second.get());
  EXPECT_TRUE(drawn().empty());
  EXPECT_EQ(text->shownBeyond(), 0.0f);
}

// What one was drawn in stays for as long as it may be asked for.
TEST_F(PhTextOutlineTest, IsGoneWithItsComponent) {
  auto one = around(6.0f, kRed);
  one->setPaint(Fill::Linear);
  ASSERT_EQ(drawn().size(), 1u);
  layer.removeComponent(one.get());
  one.reset();
  for (const auto &overlay : text->overlays())
    EXPECT_STREQ(overlay.material->shaderKey(), "shape2dMixedGradient");
  EXPECT_TRUE(drawn().empty());
  around(6.0f, kBlue);
  const auto all = drawn();
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(colorOf(all[0]), kBlue);
}

TEST_F(PhTextOutlineTest, ItsColoursMakeNoOtherLetters) {
  auto one = around(6.0f, kRed);
  auto all = drawn();
  ASSERT_EQ(all.size(), 1u);
  const uint64_t revision = all[0].shape->revision;
  one->setLineColor(kBlue);
  all = drawn();
  EXPECT_EQ(all[0].shape->revision, revision);
  EXPECT_EQ(colorOf(all[0]), kBlue);

  one->setPaint(Fill::Linear);
  all = drawn();
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].shape->layout, PhVertexLayout2d::PosUVMix);
  EXPECT_STREQ(all[0].material->shaderKey(), "shape2dMixedGradient");
  const uint64_t mixed = all[0].shape->revision;
  EXPECT_NE(mixed, revision);
  one->setGradientOffset(0.5f);
  one->setLineGradient(PhGradient({{0.0f, kRed}, {1.0f, kBlue}}));
  EXPECT_EQ(drawn()[0].shape->revision, mixed);
  one->setLineJoin(Outline::Join::Miter);
  EXPECT_NE(drawn()[0].shape->revision, mixed);
}

// Only what can be seen through has to be drawn once everywhere, and of letters
// that differ the most opaque ones come first.
TEST_F(PhTextOutlineTest, TellsWhatIsToBeDrawnOnce) {
  using Overlaps = Text::Overlay::Overlaps;
  auto one = around(6.0f, kRed);
  EXPECT_EQ(drawn()[0].overlaps, Overlaps::FirstIfFaded);
  one->setLineColor(kBlue);
  EXPECT_EQ(drawn()[0].overlaps, Overlaps::First);
  one->setPaint(Fill::Linear);
  EXPECT_EQ(drawn()[0].overlaps, Overlaps::FirstIfFaded);
  one->setLineGradient(PhGradient({{0.0f, kRed}, {1.0f, kBlue}}));
  EXPECT_EQ(drawn()[0].overlaps, Overlaps::First);

  one->setPaint(Fill::Solid);
  one->setLineColor(kRed);
  auto animator = animate();
  const auto startsAt = [&] { // from its left to its right
    const auto all = drawn();
    const PhShape2d &shape = *all[0].shape;
    const Covers covers = coveredBy(shape);
    return std::pair(
        all[0].overlaps,
        (shape.vertices.front() * text->contentSize().x() - covers.left) /
            (covers.right - covers.left));
  };
  animator->setPosition({1.0f, 0.0f});
  const auto alike = startsAt();
  EXPECT_EQ(alike.first, Overlaps::FirstIfFaded);
  EXPECT_LT(alike.second, 0.5f) << "the first letter";
  animator->setEnd(0.5f);
  animator->setOpacity(0.5f);
  const auto varied = startsAt();
  EXPECT_EQ(varied.first, Overlaps::First);
  EXPECT_GT(varied.second, 0.5f) << "the last, as it is not faded";
  animator->setOpacity(std::numeric_limits<float>::quiet_NaN());
  startsAt();
}

// It goes along with its letter and fades with it, and has its own colour.
TEST_F(PhTextOutlineTest, FollowsTheLetters) {
  text->setOutlineWidth(4.0f);
  auto solid = around(6.0f, kBlue), mixed = around(6.0f, kRed);
  mixed->setPaint(Fill::Radial);
  const auto still = drawn();
  ASSERT_EQ(still.size(), 3u);
  const float left = leftOf(*still[0].shape);
  auto animator = animate();
  animator->setPosition({30.0f, 0.0f});
  animator->setOpacity(0.5f);
  animator->setRecolorsOutline(true);
  animator->setOutlineColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  for (const float blue : {1.0f, 0.25f}) {
    solid->setLineColor(PhColor(0.0f, 0.0f, blue, 0.5f));
    const auto all = drawn();
    ASSERT_EQ(all.size(), 3u);
    EXPECT_NEAR(leftOf(*all[0].shape), left + 30.0f, 0.02f);
    ASSERT_EQ(all[0].shape->layout, PhVertexLayout2d::PosUVMix);
    EXPECT_EQ(all[0].shape->vertices[4], 1.0f);
    EXPECT_NEAR(all[0].shape->vertices[5], 0.5f, 1e-6f);
    ASSERT_EQ(all[1].shape->layout, PhVertexLayout2d::PosPaint);
    EXPECT_NEAR(all[1].shape->vertices[4], blue, 1e-6f);
    EXPECT_NEAR(all[1].shape->vertices[5], 0.25f, 1e-6f);
    ASSERT_EQ(all[2].shape->layout, PhVertexLayout2d::PosPaint);
    EXPECT_NEAR(all[2].shape->vertices[3], 1.0f, 1e-6f);
  }
}

TEST_F(PhTextOutlineTest, IsDrawnOnWithTheLetters) {
  around(6.0f, kBlue);
  auto animator = animate();
  for (const float width : {0.0f, 4.0f}) {
    text->setOutlineWidth(width);
    animator->setDrawn(0.0f);
    EXPECT_TRUE(drawn().empty());
    animator->setDrawn(0.3f);
    const auto part = drawn();
    ASSERT_EQ(part.size(), 2u);
    EXPECT_FALSE(part[0].shape->empty());
    animator->setDrawn(1.0f);
    const auto all = drawn();
    ASSERT_EQ(all.size(), width > 0.0f ? 2u : 1u);
    EXPECT_NEAR(leftOf(*all[0].shape),
                leftOf(*text->shape()) - (width + 6.0f) * 0.5f, 0.02f);
  }
}

TEST_F(PhTextOutlineTest, IsMovedAside) {
  using Style = Outline::Style;
  text->setText("I"); // which is a rectangle
  auto one = around(0.0f, kRed);
  one->setOffset({20.0f, -10.0f});
  EXPECT_TRUE(drawn().empty());
  one->setStyle(Style::Shadow);
  auto all = drawn();
  ASSERT_EQ(all.size(), 1u);
  EXPECT_TRUE(all[0].under);
  const Covers letter = coveredBy(*text->shape());
  const float width = letter.right - letter.left,
              height = letter.top - letter.bottom;
  ASSERT_NEAR(letter.area, width * height, 0.1f);
  Covers is = coveredBy(*all[0].shape);
  EXPECT_NEAR(is.left, letter.left + 20.0f, 0.01f);
  EXPECT_NEAR(is.top, letter.top - 10.0f, 0.01f);
  EXPECT_NEAR(is.area, letter.area, 0.1f);
  EXPECT_NEAR(text->shownBeyond(), std::hypot(20.0f, 10.0f), 1e-3f);

  // All the way from the letter to there, and nothing of it twice.
  one->setStyle(Style::Extrusion);
  for (const PhVector2f &by :
       {PhVector2f(20.0f, -10.0f), PhVector2f(-30.0f, -5.0f),
        PhVector2f(0.0f, 12.0f), PhVector2f(0.0f, 0.0f)}) {
    SCOPED_TRACE(by.x());
    one->setOffset(by);
    is = coveredBy(*drawn()[0].shape);
    EXPECT_NEAR(is.left, letter.left + std::min(by.x(), 0.0f), 0.01f);
    EXPECT_NEAR(is.right, letter.right + std::max(by.x(), 0.0f), 0.01f);
    EXPECT_NEAR(is.bottom, letter.bottom + std::min(by.y(), 0.0f), 0.01f);
    EXPECT_NEAR(is.top, letter.top + std::max(by.y(), 0.0f), 0.01f);
    EXPECT_NEAR(is.area,
                letter.area + std::abs(by.x()) * height +
                    std::abs(by.y()) * width,
                0.2f);
  }

  // As a line it is as hollow as it is where it is not moved.
  one->setStyle(Style::Line);
  one->setLineWidth(4.0f);
  one->setLineJoin(Outline::Join::Miter);
  const float line = coveredBy(*drawn()[0].shape).area;
  EXPECT_NEAR(line, 8.0f * (width + height), 0.3f);
  one->setOffset({20.0f, 0.0f});
  is = coveredBy(*drawn()[0].shape);
  EXPECT_NEAR(is.area, line, 0.1f);
  EXPECT_NEAR(is.left, letter.left + 18.0f, 0.02f);
  one->setStyle(Style::Shadow);
  EXPECT_NEAR(coveredBy(*drawn()[0].shape).area,
              (width + 4.0f) * (height + 4.0f), 0.3f);
}

// A hole that is narrower than it goes is not there any more, and what is
// between two parts of a letter is filled only where one goes over it.
TEST_F(PhTextOutlineTest, AnExtrusionGoesOverAllOfALetter) {
  text->setText("O");
  auto one = around(0.0f, kRed);
  one->setStyle(Outline::Style::Extrusion);
  const Covers letter = [&] {
    drawn();
    return coveredBy(*text->shape());
  }();
  const float width = letter.right - letter.left;
  one->setOffset({width, 0.0f});
  const Covers is = coveredBy(*drawn()[0].shape);
  // ⚠️ It goes without points of a curve that are nearer than a sixteenth of a
  // pixel to the line without them: of some fonts that is the outermost.
  EXPECT_NEAR(is.right, letter.right + width, 0.07f);
  // The letter with no hole, moved over a way as long as it is wide.
  EXPECT_GT(is.area, width * (letter.top - letter.bottom) * 1.7f);
  EXPECT_LT(is.area, width * (letter.top - letter.bottom) * 1.85f);
}

// The light does not turn with a letter.
TEST_F(PhTextOutlineTest, StaysOnItsSideOfALetterThatTurns) {
  text->setText("I");
  auto one = around(0.0f, kRed);
  one->setOffset({40.0f, 0.0f});
  auto animator = animate();
  for (const auto style : {Outline::Style::Shadow, Outline::Style::Extrusion}) {
    one->setStyle(style);
    const bool isShadow = style == Outline::Style::Shadow;
    for (const float turn : {0.0f, 30.0f, 90.0f, 180.0f}) {
      SCOPED_TRACE(turn);
      animator->setRotation(turn);
      animator->setScale({1.0f, 1.0f});
      const auto all = drawn();
      ASSERT_EQ(all.size(), 1u);
      const Covers letter = coveredBy(*text->shape());
      Covers is = coveredBy(*all[0].shape);
      EXPECT_NEAR(is.right, letter.right + 40.0f, 0.05f);
      EXPECT_NEAR(is.left, letter.left + (isShadow ? 40.0f : 0.0f), 0.05f);
      EXPECT_NEAR(is.top, letter.top, 0.05f);
      // As far as goes with how large it is.
      animator->setScale({0.5f, 0.5f});
      is = coveredBy(*drawn()[0].shape);
      EXPECT_NEAR(is.right, coveredBy(*text->shape()).right + 20.0f, 0.05f);
      animator->setScale({0.0f, 0.0f});
      if (const auto none = drawn(); !none.empty())
        EXPECT_NEAR(coveredBy(*none[0].shape).area, 0.0f, 1e-3f);
    }
  }
}

// Only what is to be seen of a letter has a shadow, and an extrusion.
TEST_F(PhTextOutlineTest, IsOfWhatIsSeenOfALetter) {
  text->setText("I");
  auto one = around(0.0f, kRed);
  one->setOffset({10.0f, -10.0f});
  auto animator = animate();
  animator->setMasked(true);
  for (const auto style : {Outline::Style::Shadow, Outline::Style::Extrusion}) {
    one->setStyle(style);
    animator->setPosition({0.0f, 0.0f});
    const float whole = coveredBy(*drawn()[0].shape).area;
    animator->setPosition({0.0f, -60.0f});
    const auto all = drawn();
    const Covers letter = coveredBy(*text->shape());
    const Covers is = coveredBy(*all[0].shape);
    EXPECT_LT(is.area, whole * 0.9f);
    EXPECT_NEAR(is.bottom, letter.bottom - 10.0f, 0.05f);
    EXPECT_NEAR(is.right, letter.right + 10.0f, 0.05f);
    EXPECT_NEAR(is.top,
                letter.top - (style == Outline::Style::Shadow ? 10.0f : 0.0f),
                0.05f);
    animator->setPosition({0.0f, -500.0f});
    for (const auto &each : drawn())
      EXPECT_EQ(coveredBy(*each.shape).area, 0.0f);
    animator->setPosition({0.0f, 0.0f});
    EXPECT_NEAR(coveredBy(*drawn()[0].shape).area, whole, 0.05f);
  }
}

TEST_F(PhTextOutlineTest, ABodyComesWithWhatIsInside) {
  auto one = around(6.0f, kRed);
  one->setStyle(Outline::Style::Extrusion);
  one->setOffset({8.0f, -8.0f});
  auto animator = animate();
  animator->setDrawn(0.3f);
  EXPECT_EQ(drawn().size(), 1u); // the line of the letters
  animator->setDrawn(0.9f);
  const auto all = drawn();
  ASSERT_EQ(all.size(), 2u);
  ASSERT_EQ(all[0].shape->layout, PhVertexLayout2d::PosPaint);
  EXPECT_GT(all[0].shape->vertices[5], 0.0f);
  EXPECT_LT(all[0].shape->vertices[5], 1.0f);
  animator->setDrawn(1.0f);
  EXPECT_EQ(colorOf(drawn()[0]), kRed);
}

// What a gradient is over is where the text is, wherever a line is moved to.
TEST_F(PhTextOutlineTest, IsMovedOverItsGradient) {
  auto one = around(6.0f, kRed);
  one->setPaint(Fill::Linear);
  one->setOffset({12.0f, -7.0f});
  for (const auto style : {Outline::Style::Line, Outline::Style::Shadow,
                           Outline::Style::Extrusion}) {
    one->setStyle(style);
    const auto all = drawn();
    ASSERT_EQ(all[0].shape->layout, PhVertexLayout2d::PosUVMix);
    const auto &vertices = all[0].shape->vertices;
    for (size_t i = 0; i < vertices.size(); i += 10) {
      ASSERT_NEAR(vertices[i], vertices[i + 2], 1e-5f);
      ASSERT_NEAR(vertices[i + 1], vertices[i + 3], 1e-5f);
    }
  }
}

TEST_F(PhTextOutlineTest, IsInTheDrawing) {
  text->setOutlineWidth(4.0f);
  around(6.0f, kBlue);
  auto outer = around(10.0f, kRed);
  outer->setPaint(Fill::Linear);
  const PhVectorDocument drawing = text->drawing();
  ASSERT_EQ(drawing.root.children.size(), 6u);
  const float width[] = {0.2f, 0.1f, 0.04f}; // of a font size of 1
  for (size_t i = 0; i < 3; ++i) {
    const auto &lines = drawing.root.children[i].children;
    ASSERT_EQ(lines.size(), 3u);
    for (const auto &node : lines) {
      ASSERT_TRUE(node.stroke);
      EXPECT_NEAR(node.pen.width, width[i], 1e-5f);
      EXPECT_EQ(node.stroke->kind == PhVectorPaint::Kind::Linear, i == 0);
    }
  }
  // As see-through as one, not each letter alone.
  const auto &blue = drawing.root.children[1];
  EXPECT_EQ(blue.opacity, kBlue.a);
  EXPECT_EQ(blue.children[0].stroke->color, PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  EXPECT_EQ(drawing.root.children[0].opacity, 1.0f);
}

TEST_F(PhTextOutlineTest, ANewOneCanBeSeen) {
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f), black(0.0f, 0.0f, 0.0f, 1.0f);
  text->setColor(white);
  const auto add = [&] {
    auto made = std::make_shared<Outline>();
    layer.addComponent(made);
    made->onMadeNew();
    return made;
  };
  EXPECT_EQ(add()->lineColor(), black);
  const auto second = add();
  EXPECT_EQ(second->lineColor(), white);
  EXPECT_EQ(second->lineWidth(), 8.0f);
  EXPECT_EQ(second->style(), Outline::Style::Line);
  // Around all of an extrusion.
  second->setStyle(Outline::Style::Extrusion);
  second->setOffset({9.0f, -9.0f});
  const auto third = add();
  EXPECT_EQ(third->lineColor(), black);
  EXPECT_EQ(third->style(), Outline::Style::Extrusion);
  EXPECT_EQ(third->offset(), PhVector2f(9.0f, -9.0f));
}

TEST_F(PhTextOutlineTest, IsKeptInAFile) {
  auto one = around(7.0f, kBlue);
  one->setPaint(Fill::Radial);
  one->setLineJoin(Outline::Join::Miter);
  one->setLineGradient(PhGradient({{0.2f, kBlue}, {0.7f, kRed}}));
  one->setGradientEnd({0.3f, 0.4f});
  one->setGradientFocus({0.1f, 0.2f});
  one->setGradientOffset(NAN);
  one->setLineWidth(NAN);
  one->setStyle(Outline::Style::Extrusion);
  one->setOffset({3.0f, -4.0f});
  one->setOffset({NAN, 1.0f});
  auto *type = PhTypeRegistry::getType<Outline>();
  Outline read;
  PhReflectionArchive::load(&read, type,
                            PhReflectionArchive::save(one.get(), type));
  EXPECT_EQ(read.lineWidth(), 7.0f);
  EXPECT_EQ(read.style(), Outline::Style::Extrusion);
  EXPECT_EQ(read.offset(), PhVector2f(3.0f, -4.0f));
  EXPECT_EQ(read.lineColor(), kBlue);
  EXPECT_EQ(read.paint(), Fill::Radial);
  EXPECT_EQ(read.lineJoin(), Outline::Join::Miter);
  EXPECT_EQ(read.lineGradient(), one->lineGradient());
  EXPECT_EQ(read.gradientEnd(), PhVector2f(0.3f, 0.4f));
  EXPECT_EQ(read.gradientFocus(), PhVector2f(0.1f, 0.2f));
  EXPECT_EQ(read.gradientOffset(), 0.0f);
}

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
  EXPECT_EQ(drawing.root.children[1].children[0].stroke->color, kBlue);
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
  auto *type = PhTypeRegistry::getType<Outline>();
  Outline read;
  PhReflectionArchive::load(&read, type,
                            PhReflectionArchive::save(one.get(), type));
  EXPECT_EQ(read.lineWidth(), 7.0f);
  EXPECT_EQ(read.lineColor(), kBlue);
  EXPECT_EQ(read.paint(), Fill::Radial);
  EXPECT_EQ(read.lineJoin(), Outline::Join::Miter);
  EXPECT_EQ(read.lineGradient(), one->lineGradient());
  EXPECT_EQ(read.gradientEnd(), PhVector2f(0.3f, 0.4f));
  EXPECT_EQ(read.gradientFocus(), PhVector2f(0.1f, 0.2f));
  EXPECT_EQ(read.gradientOffset(), 0.0f);
}

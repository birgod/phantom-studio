#include "core/PhGradient.hpp"
#include "core/PhVectorDocument.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "render/PhMaterial2d.hpp"
#include "render/PhShape2d.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"
#include "scene/composite/components/PhTextCounterLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/composite/components/PhTextOutlineLayerComponent.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// What a Text is filled with.
namespace {

using Animator = PhTextAnimatorLayerComponent;
using Text = PhTextLayerComponent;
using Fill = Text::Fill;
using Over = Text::GradientOver;

const PhColor kRed{1.0f, 0.0f, 0.0f, 1.0f};
const PhColor kBlue{0.0f, 0.0f, 1.0f, 0.5f};

// Of a letter's corner (PhVertexLayout2d::PosUVMix).
struct Corner {
  PhVector2f at, written;
  float kept, keptOpacity;
  PhColor added;
};
std::vector<Corner> cornersOf(const PhShape2d &shape) {
  EXPECT_EQ(shape.layout, PhVertexLayout2d::PosUVMix);
  std::vector<Corner> all;
  if (shape.layout == PhVertexLayout2d::PosUVMix)
    for (size_t i = 0; i + 9 < shape.vertices.size(); i += 10) {
      const float *v = shape.vertices.data() + i;
      all.push_back({{v[0], v[1]},
                     {v[2], v[3]},
                     v[4],
                     v[5],
                     PhColor(v[6], v[7], v[8], v[9])});
    }
  return all;
}

class PhTextGradientTest : public ::testing::Test {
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
        text->setFillGradient(PhGradient({{0.0f, kRed}, {1.0f, kBlue}}));
        layer.addComponent(text);
        return;
      }
    GTEST_SKIP() << "no TrueType font available on host";
  }
  std::shared_ptr<Animator> animate() {
    auto made = std::make_shared<Animator>();
    made->setSelection(Animator::Selection::Range);
    layer.addComponent(made);
    return made;
  }

  PhLayer layer{"Text"};
  std::shared_ptr<Text> text;
};

} // namespace

TEST_F(PhTextGradientTest, IsOneColourUntilItIsAskedFor) {
  text->onUpdateContent();
  EXPECT_EQ(text->fill(), Fill::Solid);
  EXPECT_FALSE(text->hasGradient());
  EXPECT_EQ(text->shape()->layout, PhVertexLayout2d::Pos);
  EXPECT_STREQ(text->material()->shaderKey(), "text_poly");
}

TEST_F(PhTextGradientTest, GoesOverAllOfTheText) {
  text->setFill(Fill::Linear);
  text->onUpdateContent();
  const auto corners = cornersOf(*text->shape());
  ASSERT_FALSE(corners.empty());
  for (const Corner &corner : corners) {
    EXPECT_NEAR(corner.written.x(), corner.at.x(), 1e-5f);
    EXPECT_NEAR(corner.written.y(), corner.at.y(), 1e-5f);
    EXPECT_EQ(corner.kept, 1.0f);
    EXPECT_EQ(corner.keptOpacity, 1.0f);
    EXPECT_EQ(corner.added, PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  }
  EXPECT_STREQ(text->material()->shaderKey(), "shape2dMixedGradient");

  // Its colours and its place are no other letters.
  const uint64_t revision = text->shape()->revision;
  const auto uniform = [&] {
    const PhByteArray bytes = text->material()->fragmentUniform(
        1.0f, false, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    return std::vector<uint8_t>(bytes.data(), bytes.data() + bytes.size());
  };
  const auto before = uniform();
  text->setGradientEnd({0.5f, 1.0f});
  text->onUpdateContent();
  EXPECT_EQ(text->shape()->revision, revision);
  EXPECT_NE(uniform(), before);

  text->setFill(Fill::Solid);
  text->onUpdateContent();
  EXPECT_EQ(text->shape()->layout, PhVertexLayout2d::Pos);
}

// Over each line or letter anew, all as high as a line is.
TEST_F(PhTextGradientTest, GoesOverEachLineOrLetter) {
  text->setFill(Fill::Linear);
  text->onUpdateContent();
  const auto whole = cornersOf(*text->shape());
  EXPECT_FALSE(text->gradientPart(Over::Text));

  // One line is all of the text.
  text->setGradientOver(Over::Lines);
  text->onUpdateContent();
  auto corners = cornersOf(*text->shape());
  ASSERT_EQ(corners.size(), whole.size());
  for (size_t i = 0; i < corners.size(); ++i)
    EXPECT_LT((corners[i].written - whole[i].written).norm(), 1e-5f);
  const auto line = text->gradientPart(Over::Lines);
  ASSERT_TRUE(line);
  EXPECT_LT((line->size - text->contentSize()).norm(), 1e-2f);

  // The same letter has the same of it, wherever that is.
  text->setGradientOver(Over::Letters);
  text->onUpdateContent();
  corners = cornersOf(*text->shape());
  ASSERT_EQ(corners.size(), whole.size());
  for (size_t i = 0; i < corners.size(); ++i) {
    EXPECT_GE(corners[i].written.x(), 0.0f);
    EXPECT_LE(corners[i].written.x(), 1.0f);
    EXPECT_NEAR(corners[i].written.y(), whole[i].written.y(), 1e-5f);
    EXPECT_LT((corners[i].at - whole[i].at).norm(), 1e-6f);
  }
  const auto letter = text->gradientPart(Over::Letters);
  ASSERT_TRUE(letter);
  EXPECT_NEAR(letter->on.x(), 0.0f, 1e-5f);
  EXPECT_LT(letter->on.width(), 0.5f);
  EXPECT_NEAR(letter->on.height(), 1.0f, 1e-5f);
  std::vector<PhVector2f> first, last;
  for (const Corner &corner : corners) {
    if (corner.at.x() < letter->on.width())
      first.push_back(corner.written);
    if (corner.at.x() > 1.0f - letter->on.width())
      last.push_back(corner.written);
  }
  ASSERT_FALSE(first.empty());
  ASSERT_EQ(first.size(), last.size());
  for (size_t i = 0; i < first.size(); ++i)
    EXPECT_LT((first[i] - last[i]).norm(), 1e-4f);
  // On that, a place is where the part says.
  const PhVector2f at =
      letter->on.position +
      PhVector2f(corners[0].written.x() * letter->on.width(),
                 corners[0].written.y() * letter->on.height());
  EXPECT_LT((at - corners[0].at).norm(), 1e-5f);

  // Of two lines each begins where its first letter does.
  text->setText("HIHIH\nH");
  text->setAlign(PhTextAlign::Right);
  for (const Over over : {Over::Lines, Over::Letters}) {
    text->setGradientOver(over);
    text->onUpdateContent();
    PhVector2f least[2], most[2];
    for (PhVector2f &each : least)
      each = {9.0f, 9.0f};
    for (PhVector2f &each : most)
      each = {-9.0f, -9.0f};
    for (const Corner &corner : cornersOf(*text->shape())) {
      const size_t of = corner.at.y() < 0.45f ? 1 : 0;
      const PhVector2f &at = corner.written;
      least[of] = {std::min(least[of].x(), at.x()),
                   std::min(least[of].y(), at.y())};
      most[of] = {std::max(most[of].x(), at.x()),
                  std::max(most[of].y(), at.y())};
    }
    for (const size_t of : {0u, 1u}) {
      EXPECT_GE(least[of].x(), 0.0f);
      EXPECT_LT(least[of].x(), 0.2f);
      EXPECT_GT(most[of].x(), 0.8f);
      EXPECT_LE(most[of].x(), 1.0f);
    }
    EXPECT_NEAR(least[0].y(), least[1].y(), 1e-4f);
    EXPECT_NEAR(most[0].y(), most[1].y(), 1e-4f);
  }

  // Lines that go down are as wide, and their letters one below the other.
  text->setVertical(true);
  text->onUpdateContent();
  const auto down = text->gradientPart(Over::Letters);
  ASSERT_TRUE(down);
  EXPECT_GT(down->on.x(), 0.4f) << "the first line is on the right";
  EXPECT_NEAR(down->on.x() + down->on.width(), 1.0f, 1e-4f);
  for (const Corner &corner : cornersOf(*text->shape()))
    for (const float place : {corner.written.x(), corner.written.y()}) {
      EXPECT_GE(place, -1e-4f);
      EXPECT_LE(place, 1.0001f);
    }
}

// Each line around the letters goes its own way, and the last letter is over
// the one before it, whether they are faded or not.
TEST_F(PhTextGradientTest, TheLinesAroundGoOverEachLetterToo) {
  text->setLetterSpacing(-0.1f);
  text->setOutlineWidth(20.0f);
  text->setOutlineFill(Fill::Linear);
  auto around = std::make_shared<PhTextOutlineLayerComponent>();
  around->setPaint(Fill::Linear);
  around->setStyle(PhTextOutlineLayerComponent::Style::Extrusion);
  around->setOffset({10.0f, -10.0f});
  layer.addComponent(around);
  text->onUpdateContent();
  using Overlaps = PhShapeProvider2d::Overlay::Overlaps;
  ASSERT_EQ(text->overlays().size(), 2u);
  for (const auto &overlay : text->overlays())
    EXPECT_EQ(overlay.overlaps, Overlaps::FirstIfFaded);
  const auto before = cornersOf(*text->overlays()[1].shape);
  around->setGradientOver(Over::Letters);
  text->setOutlineGradientOver(Over::Letters);
  for (const bool moves : {false, true}) {
    if (moves)
      animate();
    text->onUpdateContent();
    ASSERT_EQ(text->overlays().size(), 2u);
    for (const auto &overlay : text->overlays()) {
      EXPECT_EQ(overlay.overlaps, Overlaps::First);
      const auto corners = cornersOf(*overlay.shape);
      ASSERT_FALSE(corners.empty());
      EXPECT_GT(corners.front().at.x(), corners.back().at.x());
      // The last letter has all of it, and not what is left of it there.
      const auto letter = text->gradientPart(Over::Letters);
      ASSERT_TRUE(letter);
      const float begins = 1.0f - 0.95f * letter->on.width();
      float least = 1.0f;
      for (const Corner &corner : corners)
        if (corner.at.x() > begins)
          least = std::min(least, corner.written.x());
      EXPECT_LT(least, 0.35f);
    }
    EXPECT_EQ(cornersOf(*text->overlays()[1].shape).size(), before.size());
  }
}

// A number that counts has no other gradient for it.
TEST_F(PhTextGradientTest, IsMadeForTheTextAsItIsWritten) {
  text->setText("1000");
  text->setFill(Fill::Radial);
  text->setGradientOver(Over::Letters);
  text->onUpdateContent();
  const auto written = text->gradientPart(Over::Letters);
  ASSERT_TRUE(written);
  auto counter = std::make_shared<PhTextCounterLayerComponent>();
  layer.addComponent(counter);
  counter->setProgress(0.5f);
  text->onUpdateContent();
  const auto counted = text->gradientPart(Over::Letters);
  ASSERT_TRUE(counted);
  EXPECT_LT((counted->size - written->size).norm(), 1e-4f);
  for (const Corner &corner : cornersOf(*text->shape())) {
    EXPECT_GE(corner.written.x(), -1e-4f);
    EXPECT_LE(corner.written.x(), 1.0001f);
  }
}

TEST_F(PhTextGradientTest, IsTakenAlongByWhatMoves) {
  text->setFill(Fill::Linear);
  text->onUpdateContent();
  const auto still = cornersOf(*text->shape());
  auto animator = animate();
  animator->setPosition({30.0f, 50.0f});
  animator->setRotation(25.0f);
  text->onUpdateContent();
  const auto moved = cornersOf(*text->shape());
  ASSERT_EQ(moved.size(), still.size());
  for (size_t i = 0; i < moved.size(); ++i) {
    EXPECT_NEAR(moved[i].written.x(), still[i].written.x(), 1e-5f);
    EXPECT_NEAR(moved[i].written.y(), still[i].written.y(), 1e-5f);
    EXPECT_GT((moved[i].at - still[i].at).norm(), 0.01f);
  }
}

TEST_F(PhTextGradientTest, IsRecolouredAndFadedWithItsLetter) {
  text->setFill(Fill::Linear);
  auto one = animate(), other = animate();
  one->setRecolors(true);
  one->setColor(PhColor(0.0f, 1.0f, 0.0f, 0.8f));
  one->setAmount(0.25f);
  one->setOpacity(0.0f);
  other->setRecolors(true);
  other->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  other->setAmount(0.5f);
  text->onUpdateContent();
  const auto corners = cornersOf(*text->shape());
  ASSERT_FALSE(corners.empty());
  // As one colour would be.
  for (const PhColor &of : {kRed, kBlue}) {
    text->setFill(Fill::Solid);
    text->setColor(of);
    text->onUpdateContent();
    const PhShape2d &solid = *text->shape();
    ASSERT_EQ(solid.layout, PhVertexLayout2d::PosPaint);
    ASSERT_EQ(solid.vertices.size() / 6, corners.size());
    for (size_t i = 0; i < corners.size(); ++i) {
      const float *v = solid.vertices.data() + i * 6 + 2;
      const Corner &corner = corners[i];
      EXPECT_NEAR(of.r * corner.kept + corner.added.r, v[0], 1e-5f);
      EXPECT_NEAR(of.g * corner.kept + corner.added.g, v[1], 1e-5f);
      EXPECT_NEAR(of.b * corner.kept + corner.added.b, v[2], 1e-5f);
      EXPECT_NEAR(of.a * corner.keptOpacity + corner.added.a, v[3], 1e-5f);
    }
  }
  // Nothing is drawn of what is not seen.
  text->setFill(Fill::Linear);
  one->setAmount(1.0f);
  other->setEnabled(false);
  text->onUpdateContent();
  EXPECT_TRUE(text->shape()->empty());
}

TEST_F(PhTextGradientTest, IsOfTheLineALetterBeginsWith) {
  text->setFill(Fill::Linear);
  auto animator = animate();
  animator->setDrawn(0.3f);
  text->onUpdateContent();
  EXPECT_TRUE(text->shape()->empty());
  ASSERT_EQ(text->overlays().size(), 1u);
  EXPECT_EQ(text->overlays()[0].material, text->material());
  for (const Corner &corner : cornersOf(*text->overlays()[0].shape))
    EXPECT_NEAR(corner.written.x(), corner.at.x(), 1e-5f);
  // One of its own keeps its colour.
  text->setOutlineWidth(4.0f);
  text->onUpdateContent();
  ASSERT_EQ(text->overlays().size(), 1u);
  EXPECT_NE(text->overlays()[0].shape->layout, PhVertexLayout2d::PosUVMix);
}

// The line around the letters has another one than what is inside, or alone.
TEST_F(PhTextGradientTest, TheOutlineHasItsOwn) {
  text->setOutlineWidth(4.0f);
  text->setOutlineGradient(PhGradient({{0.0f, kBlue}, {1.0f, kRed}}));
  text->onUpdateContent();
  ASSERT_EQ(text->overlays().size(), 1u);
  EXPECT_EQ(text->overlays()[0].shape->layout, PhVertexLayout2d::Pos);
  EXPECT_NEAR(text->shownBeyond(), 2.0f, 1e-6f);

  text->setOutlineFill(Fill::Linear);
  text->onUpdateContent();
  EXPECT_TRUE(text->hasOutlineGradient());
  EXPECT_FALSE(text->hasGradient());
  EXPECT_EQ(text->shape()->layout, PhVertexLayout2d::Pos);
  ASSERT_EQ(text->overlays().size(), 1u);
  const PhMaterial2d *line = text->overlays()[0].material;
  EXPECT_STREQ(line->shaderKey(), "shape2dMixedGradient");
  const auto corners = cornersOf(*text->overlays()[0].shape);
  ASSERT_FALSE(corners.empty());
  for (const Corner &corner : corners) {
    EXPECT_NEAR(corner.written.x(), corner.at.x(), 1e-5f);
    EXPECT_NEAR(corner.written.y(), corner.at.y(), 1e-5f);
    EXPECT_EQ(corner.kept, 1.0f);
    EXPECT_EQ(corner.keptOpacity, 1.0f);
  }

  // Each by its own colours and places, for which no line is made anew.
  text->setFill(Fill::Linear);
  text->onUpdateContent();
  ASSERT_EQ(text->overlays().size(), 1u);
  EXPECT_EQ(text->overlays()[0].material, line);
  EXPECT_NE(text->material(), line);
  const auto uniformOf = [](const PhMaterial2d *of) {
    const PhByteArray bytes =
        of->fragmentUniform(1.0f, false, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    return std::vector<uint8_t>(bytes.data(), bytes.data() + bytes.size());
  };
  const auto inside = uniformOf(text->material()), around = uniformOf(line);
  EXPECT_NE(inside, around);
  const uint64_t revision = text->overlays()[0].shape->revision;
  text->setOutlineGradientOffset(0.5f);
  text->setOutlineGradientEnd({0.5f, 1.0f});
  text->onUpdateContent();
  EXPECT_EQ(text->overlays()[0].shape->revision, revision);
  EXPECT_NE(uniformOf(line), around);
  EXPECT_EQ(uniformOf(text->material()), inside);

  text->setOutlineFill(Fill::None);
  text->onUpdateContent();
  EXPECT_FALSE(text->hasOutline());
  EXPECT_TRUE(text->overlays().empty());
  EXPECT_EQ(text->shownBeyond(), 0.0f);
  EXPECT_FALSE(text->shape()->empty());
}

TEST_F(PhTextGradientTest, TheOutlineIsRecolouredAndFadedWithItsLetter) {
  text->setOutlineWidth(4.0f);
  text->setOutlineGradient(PhGradient({{0.0f, kRed}, {1.0f, kBlue}}));
  text->setOutlineFill(Fill::Linear);
  auto one = animate(), other = animate();
  one->setRecolorsOutline(true);
  one->setOutlineColor(PhColor(0.0f, 1.0f, 0.0f, 0.8f));
  one->setAmount(0.25f);
  one->setOpacity(0.0f);
  one->setPosition({30.0f, 50.0f});
  other->setRecolors(true); // which is no matter of the line
  other->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  text->onUpdateContent();
  ASSERT_EQ(text->overlays().size(), 1u);
  const auto corners = cornersOf(*text->overlays()[0].shape);
  ASSERT_FALSE(corners.empty());
  for (const Corner &corner : corners)
    EXPECT_GT((corner.at - corner.written).norm(), 0.01f);
  for (const PhColor &of : {kRed, kBlue}) {
    text->setOutlineFill(Fill::Solid);
    text->setOutlineColor(of);
    text->onUpdateContent();
    ASSERT_EQ(text->overlays().size(), 1u);
    const PhShape2d &solid = *text->overlays()[0].shape;
    ASSERT_EQ(solid.layout, PhVertexLayout2d::PosPaint);
    ASSERT_EQ(solid.vertices.size() / 6, corners.size());
    for (size_t i = 0; i < corners.size(); ++i) {
      const float *v = solid.vertices.data() + i * 6 + 2;
      const Corner &corner = corners[i];
      EXPECT_NEAR(of.r * corner.kept + corner.added.r, v[0], 1e-5f);
      EXPECT_NEAR(of.g * corner.kept + corner.added.g, v[1], 1e-5f);
      EXPECT_NEAR(of.b * corner.kept + corner.added.b, v[2], 1e-5f);
      EXPECT_NEAR(of.a * corner.keptOpacity + corner.added.a, v[3], 1e-5f);
    }
  }
}

// A letter that is drawn on begins with the line it will have.
TEST_F(PhTextGradientTest, TheOutlineIsDrawnInIts) {
  text->setOutlineWidth(4.0f);
  text->setOutlineFill(Fill::Radial);
  text->onUpdateContent();
  ASSERT_EQ(text->overlays().size(), 1u);
  const PhMaterial2d *line = text->overlays()[0].material;
  animate()->setDrawn(0.3f);
  for (const Fill fill : {Fill::Solid, Fill::Linear}) {
    text->setFill(fill);
    text->onUpdateContent();
    ASSERT_EQ(text->overlays().size(), 1u);
    EXPECT_EQ(text->overlays()[0].material, line);
    EXPECT_FALSE(cornersOf(*text->overlays()[0].shape).empty());
  }
  // Without one it is that of what will be inside.
  text->setOutlineFill(Fill::None);
  text->onUpdateContent();
  ASSERT_EQ(text->overlays().size(), 1u);
  EXPECT_EQ(text->overlays()[0].material, text->material());
}

TEST_F(PhTextGradientTest, NoneLeavesTheOutlineAlone) {
  text->setFill(Fill::None);
  text->onUpdateContent();
  EXPECT_TRUE(text->shape()->empty());
  EXPECT_TRUE(text->overlays().empty());
  text->setOutlineWidth(4.0f);
  for (const bool moves : {false, true}) {
    if (moves)
      animate()->setPosition({0.0f, 10.0f});
    text->onUpdateContent();
    EXPECT_TRUE(text->shape()->empty());
    ASSERT_EQ(text->overlays().size(), 1u);
    const PhVectorDocument drawing = text->drawing();
    ASSERT_EQ(drawing.root.children.size(), 1u);
    for (const auto &node : drawing.root.children[0].children) {
      EXPECT_FALSE(node.fill);
      EXPECT_TRUE(node.stroke);
    }
  }
}

TEST_F(PhTextGradientTest, IsInItsDrawing) {
  text->setFill(Fill::Linear);
  const PhVectorDocument drawing = text->drawing();
  ASSERT_EQ(drawing.root.children.size(), 3u);
  float last = -1.0f;
  for (const auto &node : drawing.root.children) {
    ASSERT_TRUE(node.fill);
    ASSERT_EQ(node.fill->kind, PhVectorPaint::Kind::Linear);
    ASSERT_EQ(node.fill->stops.size(), 2u);
    EXPECT_EQ(node.fill->stops[0].color, kRed);
    // A letter begins as far along it as it is along the text.
    const auto box = node.path.bounds(PhVectorTransforms::kIdentity);
    ASSERT_TRUE(box);
    const float along = node.fill->gradientAt(box->least).x();
    const PhVector2f there =
        PhVectorTransforms::moved(node.transform, box->least);
    EXPECT_NEAR(along, there.x() / text->contentSize().x(), 1e-4f);
    EXPECT_GT(along, last);
    last = along;
  }
}

TEST_F(PhTextGradientTest, OfEachLetterIsInItsDrawing) {
  text->setFill(Fill::Linear);
  text->setGradientOver(Over::Letters);
  const PhVectorDocument drawing = text->drawing();
  ASSERT_EQ(drawing.root.children.size(), 3u);
  std::vector<PhVector2f> ends;
  for (const auto &node : drawing.root.children) {
    ASSERT_TRUE(node.fill);
    const auto box = node.path.bounds(PhVectorTransforms::kIdentity);
    ASSERT_TRUE(box);
    ends.push_back({node.fill->gradientAt(box->least).x(),
                    node.fill->gradientAt(box->most).x()});
    EXPECT_GE(ends.back().x(), 0.0f);
    EXPECT_LE(ends.back().y(), 1.0f);
  }
  EXPECT_LT((ends[0] - ends[2]).norm(), 1e-4f);
  EXPECT_GT(ends[0].y() - ends[0].x(), 0.6f);
}

TEST_F(PhTextGradientTest, TheOutlineIsInItsDrawing) {
  text->setOutlineWidth(4.0f);
  text->setOutlineGradient(PhGradient({{0.0f, kRed}, {1.0f, kBlue}}));
  text->setOutlineFill(Fill::Linear);
  for (const bool isBehind : {true, false}) {
    text->setOutlineBehind(isBehind);
    const PhVectorDocument drawing = text->drawing();
    ASSERT_EQ(drawing.root.children.size(), isBehind ? 4u : 3u);
    const auto &nodes =
        isBehind ? drawing.root.children[0].children : drawing.root.children;
    ASSERT_EQ(nodes.size(), 3u);
    for (const auto &node : nodes) {
      ASSERT_TRUE(node.stroke);
      ASSERT_EQ(node.stroke->kind, PhVectorPaint::Kind::Linear);
      EXPECT_EQ(node.stroke->stops[0].color, kRed);
      const auto box = node.path.bounds(PhVectorTransforms::kIdentity);
      ASSERT_TRUE(box);
      const PhVector2f there =
          PhVectorTransforms::moved(node.transform, box->least);
      EXPECT_NEAR(node.stroke->gradientAt(box->least).x(),
                  there.x() / text->contentSize().x(), 1e-4f);
      if (!isBehind) {
        ASSERT_TRUE(node.fill);
        EXPECT_EQ(node.fill->kind, PhVectorPaint::Kind::Solid);
      }
    }
  }
}

TEST_F(PhTextGradientTest, IsKeptInAFile) {
  text->setOutlineFill(Fill::Angular);
  text->setOutlineGradient(PhGradient({{0.2f, kBlue}, {0.7f, kRed}}));
  text->setOutlineGradientStart({0.1f, 0.2f});
  text->setOutlineGradientEnd({0.3f, 0.4f});
  text->setOutlineGradientFocus({0.5f, 0.6f});
  text->setOutlineGradientAspect(0.7f);
  text->setOutlineGradientSpread(Text::Spread::Repeat);
  text->setOutlineGradientOffset(0.8f);
  text->setFill(Fill::Radial);
  text->setGradientStart({0.25f, 0.75f});
  text->setGradientEnd({1.5f, 0.5f});
  text->setGradientFocus({0.1f, 0.2f});
  text->setGradientAspect(0.5f);
  text->setGradientSpread(Text::Spread::Reflect);
  text->setGradientOffset(-1.25f);
  text->setGradientOffset(NAN);
  text->setGradientOver(Over::Letters);
  text->setOutlineGradientOver(Over::Lines);
  auto *type = PhTypeRegistry::getType<Text>();
  Text read;
  PhReflectionArchive::load(&read, type,
                            PhReflectionArchive::save(text.get(), type));
  EXPECT_EQ(read.fill(), Fill::Radial);
  EXPECT_EQ(read.fillGradient(), text->fillGradient());
  EXPECT_EQ(read.gradientStart(), text->gradientStart());
  EXPECT_EQ(read.gradientEnd(), text->gradientEnd());
  EXPECT_EQ(read.gradientFocus(), text->gradientFocus());
  EXPECT_EQ(read.gradientAspect(), 0.5f);
  EXPECT_EQ(read.gradientSpread(), Text::Spread::Reflect);
  EXPECT_EQ(read.gradientOffset(), -1.25f);
  EXPECT_EQ(read.gradientOver(), Over::Letters);
  EXPECT_EQ(read.outlineGradientOver(), Over::Lines);
  EXPECT_EQ(read.outlineFill(), Fill::Angular);
  EXPECT_EQ(read.outlineGradient(), text->outlineGradient());
  EXPECT_EQ(read.outlineGradientStart(), PhVector2f(0.1f, 0.2f));
  EXPECT_EQ(read.outlineGradientEnd(), PhVector2f(0.3f, 0.4f));
  EXPECT_EQ(read.outlineGradientFocus(), PhVector2f(0.5f, 0.6f));
  EXPECT_EQ(read.outlineGradientAspect(), 0.7f);
  EXPECT_EQ(read.outlineGradientSpread(), Text::Spread::Repeat);
  EXPECT_EQ(read.outlineGradientOffset(), 0.8f);
}

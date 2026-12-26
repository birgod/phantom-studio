#include "reflection/PhTypeRegistry.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhVectorShape2d.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapeModifierLayerComponents.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/composite/components/PhTextPathLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A text that runs along the outline of a Shape.
namespace {

using Path = PhTextPathLayerComponent;
using Animator = PhTextAnimatorLayerComponent;
using Shape = PhShapeLayerComponent;

// A text layer in a layer, and a straight path from (-100, 0) to (100, 0)
// beside it, 200 wide and 100 high.
class PhTextPathTest : public ::testing::Test {
protected:
  void SetUp() override {
    text = around.createChild("Text");
    text->setPivot({0.0f, 0.0f});
    path = text->createChild("Path");
    path->setSize({200.0f, 100.0f});
    shape = add<Shape>(*path);
    shape->setKind(Shape::Kind::Path);
    draw({{0.0f, 0.5f}, {1.0f, 0.5f}}, false);
    lead = add<Path>(*text);
  }
  template <typename T> static T *add(PhLayer &layer) {
    auto made = std::make_shared<T>();
    layer.addComponent(made);
    return made.get();
  }
  void draw(const std::vector<PhVector2f> &points, bool closed) {
    PhVectorShape2d outline;
    outline.setInterpolation(PhSplineInterpolation::Linear);
    outline.setClosed(closed);
    std::vector<PhSplineKnot2f> knots;
    for (const PhVector2f &point : points)
      knots.emplace_back(point);
    outline.setKnots(std::move(knots));
    shape->setVectorShape(std::move(outline));
  }

  // Letters 10 wide, a line below another by 20, as they are put on it.
  std::vector<Animator::Letter>
  letters(const std::vector<int> &lines, PhTextAlign align = PhTextAlign::Left,
          std::vector<const Animator *> animators = {}) {
    PhTextLayout layout;
    const int most = std::ranges::max(lines);
    layout.width = static_cast<float>(most) * 0.5f;
    for (size_t line = 0; line < lines.size(); ++line) {
      const float left = static_cast<float>(most - lines[line]) * 0.5f *
                         (align == PhTextAlign::Left     ? 0.0f
                          : align == PhTextAlign::Center ? 0.5f
                                                         : 1.0f);
      for (int i = 0; i < lines[line]; ++i)
        layout.glyphs.push_back(
            {.codepoint = U'a',
             .cluster = static_cast<uint32_t>(layout.glyphs.size()),
             .x = left + static_cast<float>(i) * 0.5f,
             .y = -static_cast<float>(line),
             .baseline = -static_cast<float>(line),
             .advance = 0.5f,
             .line = static_cast<int>(line)});
    }
    const Animator::Text what{layout, align, 20.0f, 0.7f};
    auto all = Animator::arranged(what, animators);
    lead->lookAround();
    EXPECT_TRUE(lead->leads());
    lead->lead(all, what, {0.0f, 0.0f});
    return all;
  }
  // The middle of its foot.
  static PhVector2f foot(const Animator::Letter &letter) {
    return PhVectorTransforms::moved(letter.places, {0.25f, 0.0f});
  }
  static float turnOf(const Animator::Letter &letter) {
    return std::atan2(letter.places[1], letter.places[0]) * 57.29578f;
  }
  static void expectAt(const PhVector2f &is, float x, float y) {
    EXPECT_NEAR(is.x(), x, 1e-3f);
    EXPECT_NEAR(is.y(), y, 1e-3f);
  }

  PhLayer around{"Around"};
  PhLayer *text = nullptr, *path = nullptr;
  Shape *shape = nullptr;
  Path *lead = nullptr;
};

} // namespace

TEST_F(PhTextPathTest, BeginsAndEndsWhereItIsAligned) {
  auto all = letters({2, 1});
  expectAt(foot(all[0]), -95.0f, 0.0f);
  expectAt(foot(all[1]), -85.0f, 0.0f);
  expectAt(foot(all[2]), -95.0f, -20.0f);
  all = letters({2, 1}, PhTextAlign::Right);
  expectAt(foot(all[1]), 95.0f, 0.0f);
  expectAt(foot(all[2]), 95.0f, -20.0f);
  all = letters({2, 1}, PhTextAlign::Center);
  expectAt(foot(all[0]), -5.0f, 0.0f);
  expectAt(foot(all[2]), 0.0f, -20.0f);

  lead->setStartMargin(20.0f);
  lead->setEndMargin(-60.0f);
  expectAt(foot(letters({1})[0]), -75.0f, 0.0f);
  expectAt(foot(letters({1}, PhTextAlign::Right)[0]), 35.0f, 0.0f);
  expectAt(foot(letters({1}, PhTextAlign::Center)[0]), -20.0f, 0.0f);
  lead->setOffset(0.5f);
  lead->setDistance(7.0f);
  expectAt(foot(letters({1})[0]), 25.0f, 7.0f);
}

TEST_F(PhTextPathTest, StandsOnThePathWhichMayGoTheOtherWay) {
  draw({{0.5f, 0.0f}, {0.5f, 1.0f}}, false); // upwards
  auto all = letters({1, 1});
  expectAt(foot(all[0]), 0.0f, -45.0f);
  EXPECT_NEAR(turnOf(all[0]), 90.0f, 1e-3f);
  // The next line is on its right.
  expectAt(foot(all[1]), 20.0f, -45.0f);
  lead->setReversed(true);
  all = letters({1, 1});
  expectAt(foot(all[0]), 0.0f, 45.0f);
  EXPECT_NEAR(turnOf(all[0]), -90.0f, 1e-3f);
  expectAt(foot(all[1]), -20.0f, 45.0f);
  lead->setPerpendicular(false);
  all = letters({1, 1});
  EXPECT_NEAR(turnOf(all[0]), 0.0f, 1e-3f);
  expectAt(foot(all[1]), 0.0f, 25.0f);
}

TEST_F(PhTextPathTest, WhereALetterIsSeenGoesWithIt) {
  draw({{0.5f, 0.0f}, {0.5f, 1.0f}}, false);
  PhTextLayout layout;
  layout.width = 0.5f;
  layout.glyphs.push_back({.codepoint = U'a', .advance = 0.5f});
  const Animator::Text what{layout, PhTextAlign::Left, 20.0f, 0.7f};
  auto all = Animator::arranged(what, {});
  const PhVectorTransform before = all[0].places;
  all[0].windows = {before};
  lead->lookAround();
  lead->lead(all, what, {0.0f, 0.0f});
  EXPECT_NE(all[0].places, before);
  EXPECT_EQ(all[0].windows[0], all[0].places);
}

TEST_F(PhTextPathTest, GoesAroundAClosedOneAgain) {
  draw({{0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}}, true);
  lead->setOffset(1.0f);
  expectAt(foot(letters({1})[0]), -100.0f, -45.0f);
  lead->setOffset(0.0f);
  lead->setStartMargin(-20.0f);
  auto all = letters({1});
  expectAt(foot(all[0]), -85.0f, -50.0f);
  EXPECT_NEAR(std::abs(turnOf(all[0])), 180.0f, 1e-3f);

  // As far from the last to the first as between the others.
  lead->setStartMargin(0.0f);
  lead->setJustified(true);
  all = letters({6});
  expectAt(foot(all[0]), -100.0f, -45.0f);
  expectAt(foot(all[1]), -95.0f, 50.0f);
  expectAt(foot(all[3]), 100.0f, 45.0f);
}

TEST_F(PhTextPathTest, FillsWhatIsBetweenTheMargins) {
  lead->setJustified(true);
  lead->setStartMargin(20.0f);
  const auto all = letters({3, 2, 1}, PhTextAlign::Center);
  expectAt(foot(all[0]), -75.0f, 0.0f);
  expectAt(foot(all[1]), 10.0f, 0.0f);
  expectAt(foot(all[2]), 95.0f, 0.0f);
  expectAt(foot(all[3]), -75.0f, -20.0f);
  expectAt(foot(all[4]), 95.0f, -20.0f);
  expectAt(foot(all[5]), -75.0f, -40.0f);
}

TEST_F(PhTextPathTest, WhatMovesALetterDoesSoFromWhereItStands) {
  draw({{0.5f, 0.0f}, {0.5f, 1.0f}}, false);
  Animator animator;
  animator.setSelection(Animator::Selection::Range);
  animator.setPosition({3.0f, 8.0f});
  animator.setRotation(30.0f);
  animator.setAnchor({0.5f, 0.0f});
  const auto all = letters({1}, PhTextAlign::Left, {&animator});
  // Up from the path is to the left.
  expectAt(foot(all[0]), -8.0f, -42.0f);
  EXPECT_NEAR(turnOf(all[0]), 120.0f, 1e-3f);
}

TEST_F(PhTextPathTest, ThePathIsWhereItsLayerIs) {
  const auto first = [&] { return foot(letters({1})[0]); };
  path->setPosition({5.0f, 30.0f});
  expectAt(first(), -90.0f, 30.0f);
  path->setRotation(90.0f);
  expectAt(first(), 5.0f, -65.0f);
  path->setRotation(0.0f);

  // One that is not in it, but chosen.
  around.addChild(text->takeChild(path));
  lead->lookAround();
  EXPECT_FALSE(lead->leads());
  EXPECT_NE(lead->status().message.find("Choose a layer"), std::string::npos);
  lead->setPath(PhRef<PhLayer>(path));
  text->setPosition({50.0f, 0.0f});
  text->setScale({2.0f, 2.0f});
  // Its letters are twice as large there: 200 are 100 of its own.
  expectAt(first(), (5.0f - 100.0f - 50.0f) / 2.0f + 5.0f, 15.0f);
  // Hidden, it is still there.
  path->setActive(false);
  shape->setKind(Shape::Kind::Rectangle);
  expectAt(first(), (5.0f - 100.0f - 50.0f) / 2.0f + 5.0f, 40.0f);
  EXPECT_NE(lead->status().message.find("Path"), std::string::npos);

  // Nothing is made anew while all of it moves.
  const uint64_t revision = lead->revision();
  around.setPosition({12.3f, 4.56f});
  around.setRotation(33.0f);
  lead->lookAround();
  EXPECT_EQ(lead->revision(), revision);
  // One that has no size has no place for it.
  text->setScale({0.0f, 1.0f});
  lead->lookAround();
  EXPECT_FALSE(lead->leads());
}

TEST_F(PhTextPathTest, GoesByWhatTheModifiersMake) {
  auto *trim = add<PhShapeTrimLayerComponent>(*path);
  trim->setStart(0.25f);
  expectAt(foot(letters({1})[0]), -45.0f, 0.0f);
  trim->setEnd(0.25f);
  lead->lookAround();
  EXPECT_FALSE(lead->leads());
}

TEST_F(PhTextPathTest, TheTextIsDrawnThere) {
  std::string file;
  for (const char *candidate :
       {"/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/arial.ttf"})
    if (file.empty() && std::filesystem::exists(candidate))
      file = candidate;
  if (file.empty())
    GTEST_SKIP() << "no TrueType font available on host";
  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(file);
  auto *words = add<PhTextLayerComponent>(*text);
  words->setFont(
      PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
  words->setFontSize(20);
  words->setText("I");
  text->setPivot({0.5f, 0.2f});
  draw({{0.5f, 0.5f}, {0.5f, 1.0f}}, false);
  words->onUpdateContent();
  // From the pivot of the layer.
  const auto boxOf = [&] {
    const PhVector2f size = words->contentSize();
    PhVector2f least{1e9f, 1e9f}, most{-1e9f, -1e9f};
    const auto &all = words->shape()->vertices;
    for (size_t i = 0; i + 1 < all.size(); i += 2) {
      const PhVector2f at((all[i] - 0.5f) * size.x(),
                          (all[i + 1] - 0.2f) * size.y());
      least = {std::min(least.x(), at.x()), std::min(least.y(), at.y())};
      most = {std::max(most.x(), at.x()), std::max(most.y(), at.y())};
    }
    return std::pair{least, most};
  };
  // It lies on its side, with its foot on the path that goes up from there.
  auto [least, most] = boxOf();
  EXPECT_NEAR(most.x(), 0.0f, 0.05f);
  EXPECT_NEAR(least.x(), -14.5f, 1.0f);
  EXPECT_GT(least.y(), 0.0f);
  EXPECT_LT(most.y(), words->contentSize().x());
  // Made anew where the path is another, and only then.
  const uint64_t revision = words->shape()->revision;
  words->onUpdateContent();
  EXPECT_EQ(words->shape()->revision, revision);
  path->setPosition({10.0f, 0.0f});
  words->onUpdateContent();
  EXPECT_NEAR(boxOf().second.x(), 10.0f, 0.05f);
  // A click finds it there, and no more where it would be without the path.
  const PhVector2f straight(0.0f, words->contentSize().y() * 0.3f);
  EXPECT_TRUE(text->isShownAt({3.0f, 2.0f}));
  EXPECT_FALSE(text->isShownAt({3.0f, -4.0f}));
  EXPECT_FALSE(text->isShownAt({13.0f + words->contentSize().y(), 2.0f}));
  EXPECT_TRUE(text->containsPoint(straight));
  // The frame is around it there, and moves with a path that is in the layer.
  auto frame = text->shownFrame();
  ASSERT_TRUE(frame);
  EXPECT_TRUE(frame->carrierId.empty());
  EXPECT_TRUE(frame->rect.contains({3.0f, 2.0f}));
  EXPECT_FALSE(frame->rect.contains({3.0f, -4.0f}));
  EXPECT_NEAR(frame->rect.height(), words->contentSize().x(), 0.05f);
  EXPECT_EQ(text->frameRect(), frame->rect);
  around.addChild(text->takeChild(path));
  lead->setPath(PhRef<PhLayer>(path));
  words->onUpdateContent();
  frame = text->shownFrame();
  ASSERT_TRUE(frame);
  EXPECT_EQ(frame->carrierId, path->id());
  EXPECT_NE(lead->status().message.find("where that layer is"),
            std::string::npos);
  // Without it, straight again.
  lead->setEnabled(false);
  words->onUpdateContent();
  std::tie(least, most) = boxOf();
  EXPECT_GT(most.y() - least.y(), most.x() - least.x());
  EXPECT_TRUE(text->isShownAt(straight));
  EXPECT_FALSE(text->shownFrame());
  EXPECT_EQ(text->frameRect(), text->localBounds());
  // Moved by an animator, it is found at both places.
  auto *animator = add<Animator>(*text);
  animator->setSelection(Animator::Selection::Range);
  animator->setPosition({100.0f, 0.0f});
  words->onUpdateContent();
  EXPECT_TRUE(text->isShownAt(straight));
  EXPECT_TRUE(text->isShownAt({100.0f, straight.y()}));
  EXPECT_FALSE(text->isShownAt({50.0f, straight.y()}));
}

TEST_F(PhTextPathTest, IsKeptInAFileAndIsForAText) {
  auto *type = PhTypeRegistry::findType("TextPathLayerComponent");
  ASSERT_NE(type, nullptr);
  PhLayer empty("Text");
  EXPECT_EQ(phComponentMissingRequirement(type, phPresentComponentTypes(empty)),
            "TextLayerComponent");
  add<PhTextLayerComponent>(*text);
  around.addChild(text->takeChild(path));
  lead->setPath(PhRef<PhLayer>(path));
  lead->setReversed(true);
  lead->setOffset(0.25f);
  const auto node = PhSceneNodeArchive::instantiateNode(
      PhSceneNodeArchive::saveNode(around, PhSceneNodeArchive::resolver()),
      [] { return std::make_unique<PhLayer>(); });
  ASSERT_NE(node, nullptr);
  const auto &copy = static_cast<const PhLayer &>(*node);
  ASSERT_EQ(copy.childCount(), 2u);
  const auto *kept = copy.getChild(0)->getComponent<Path>();
  ASSERT_NE(kept, nullptr);
  EXPECT_TRUE(kept->reversed());
  EXPECT_FLOAT_EQ(kept->offset(), 0.25f);
  EXPECT_EQ(kept->path().get(), copy.getChild(1));
}

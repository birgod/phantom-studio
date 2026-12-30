#include "font/PhFontFace.hpp"
#include "font/PhTextPhrases.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "render/PhMaterial2d.hpp"
#include "render/PhShape2d.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

// What moves the letters of a Text.
namespace {

using Animator = PhTextAnimatorLayerComponent;
using Unit = Animator::Unit;
using Order = Animator::Order;
using Falloff = Animator::Falloff;
using Selection = Animator::Selection;

// Letters half as wide as they are high, a line below another by 1.
PhTextLayout laidOut(const std::u32string &text) {
  PhTextLayout layout;
  int line = 0;
  float x = 0.0f;
  for (size_t cluster = 0; cluster < text.size(); ++cluster) {
    const char32_t c = text[cluster];
    if (c == U'\n') {
      ++line;
      x = 0.0f;
      continue;
    }
    layout.glyphs.push_back({.codepoint = c,
                             .cluster = static_cast<uint32_t>(cluster),
                             .x = x,
                             .y = -static_cast<float>(line),
                             .baseline = -static_cast<float>(line),
                             .advance = 0.5f,
                             .line = line});
    x += 0.5f;
    layout.width = std::max(layout.width, x);
  }
  layout.lineCount = line + 1;
  layout.height = static_cast<float>(line + 1);
  return layout;
}

// In a size of 100: 50 pixels from one to the next, capitals 80 high.
std::vector<Animator::Letter> arranged(const std::u32string &text,
                                       std::vector<const Animator *> animators,
                                       PhTextAlign align = PhTextAlign::Left) {
  const PhTextLayout layout = laidOut(text);
  const std::vector<uint32_t> phrases = phPhraseStarts(text);
  return Animator::arranged({.layout = layout,
                             .align = align,
                             .fontSize = 100.0f,
                             .capHeight = 0.8f,
                             .color = PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                             .phrases = phrases},
                            animators);
}
float xOf(const Animator::Letter &letter) { return letter.places[4]; }
float yOf(const Animator::Letter &letter) { return letter.places[5]; }
std::vector<float> heights(const std::vector<Animator::Letter> &letters) {
  std::vector<float> all;
  for (const auto &letter : letters)
    all.push_back(std::round(yOf(letter) * 100.0f) / 100.0f);
  return all;
}

// A text on a layer, in whatever font this computer has.
std::string findFont() {
  for (const char *candidate :
       {"/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/arial.ttf"})
    if (std::filesystem::exists(candidate))
      return candidate;
  return {};
}
std::shared_ptr<PhTextLayerComponent> addText(PhLayer &layer,
                                              const std::string &text) {
  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(findFont());
  auto made = std::make_shared<PhTextLayerComponent>();
  made->setFont(
      PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
  made->setFontSize(100);
  made->setText(text);
  layer.addComponent(made);
  return made;
}
std::shared_ptr<Animator> addAnimator(PhLayer &layer) {
  auto made = std::make_shared<Animator>();
  layer.addComponent(made);
  return made;
}

} // namespace

TEST(PhTextAnimatorTest, SpacesTakeTheirTurnAmongCharacters) {
  Animator animator;
  animator.setSelection(Selection::Range);
  animator.setPosition({0.0f, 100.0f});
  animator.setEnd(0.5f);
  EXPECT_EQ(heights(arranged(U"a bc", {&animator})),
            (std::vector<float>{100, 0, 50, 0}));
  animator.setUnit(Unit::Characters);
  EXPECT_EQ(heights(arranged(U"a bc", {&animator})),
            (std::vector<float>{100, 100, 0, 0}));
  EXPECT_EQ(heights(arranged(U"a b\nc", {&animator})),
            (std::vector<float>{100, 100, 0, -100}))
      << "the end of a line is none";
}

TEST(PhTextAnimatorTest, LettersTakeTheirTurnAsTheyAreRead) {
  // Three that are read from right to left, the middle one with a mark on it.
  PhTextLayout layout;
  for (const auto &[cluster, x, y, advance] : {std::tuple{2u, 0.0f, 0.0f, 0.5f},
                                               {1u, 0.7f, 0.3f, 0.0f},
                                               {1u, 0.5f, 0.0f, 0.5f},
                                               {0u, 1.0f, 0.0f, 0.5f}})
    layout.glyphs.push_back({.codepoint = U'\u05D0',
                             .cluster = cluster,
                             .x = x,
                             .y = y,
                             .advance = advance,
                             .isRightToLeft = true});
  layout.width = 1.5f;
  layout.lineCount = 1;
  const auto with = [&](const Animator &animator) {
    const Animator *one = &animator;
    return Animator::arranged({layout, PhTextAlign::Left, 100.0f, 0.8f,
                               PhColor(1.0f, 1.0f, 1.0f, 1.0f)},
                              {&one, 1});
  };
  Animator animator;
  animator.setSelection(Selection::Range);
  animator.setPosition({0.0f, 100.0f});
  animator.setEnd(0.5f);
  EXPECT_EQ(heights(with(animator)), (std::vector<float>{0, 80, 50, 100}));

  // Set apart, the mark stays where it is on its letter.
  Animator spacing;
  spacing.setLetterSpacing(10.0f);
  std::vector<float> places, middles;
  for (const auto &letter : with(spacing)) {
    places.push_back(xOf(letter));
    middles.push_back(letter.middle.x());
  }
  EXPECT_EQ(places, (std::vector<float>{0, 80, 60, 120}));
  EXPECT_EQ(middles, (std::vector<float>{25, 85, 85, 145}));
}

TEST(PhTextAnimatorTest, ARangeTakesLettersAtOnce) {
  Animator animator;
  animator.setSelection(Selection::Range);
  animator.setPosition({0.0f, 100.0f});
  const auto at = [&](float end) {
    animator.setEnd(end);
    return heights(arranged(U"abcd", {&animator}));
  };
  EXPECT_EQ(at(0.35f), (std::vector<float>{100, 40, 0, 0}));
  animator.setSmoothness(0.5f);
  EXPECT_EQ(at(0.35f), (std::vector<float>{100, 30, 0, 0}));
  animator.setSmoothness(0.0f);
  EXPECT_EQ(at(0.35f), (std::vector<float>{100, 0, 0, 0}));
  EXPECT_EQ(at(0.4f), (std::vector<float>{100, 100, 0, 0}));
  animator.setSmoothness(7.0f);
  EXPECT_FLOAT_EQ(animator.smoothness(), 1.0f);
}

TEST(PhTextAnimatorTest, OneAfterTheOtherGetsToItsPlace) {
  Animator animator;
  animator.setPosition({0.0f, 100.0f});
  animator.setEasing(PhTweenEasing::Linear);
  animator.setOverlap(0.0f);
  const auto at = [&](float progress) {
    animator.setProgress(progress);
    return heights(arranged(U"abcd", {&animator}));
  };
  EXPECT_EQ(at(0.0f), (std::vector<float>{100, 100, 100, 100}));
  EXPECT_EQ(at(0.375f), (std::vector<float>{0, 50, 100, 100}));
  EXPECT_EQ(at(1.0f), (std::vector<float>{0, 0, 0, 0}));
  // Each begins when half of the one before is done.
  animator.setOverlap(0.5f);
  EXPECT_EQ(at(0.4f), (std::vector<float>{0, 50, 100, 100}));
  EXPECT_EQ(at(1.0f), (std::vector<float>{0, 0, 0, 0}));
  animator.setOverlap(1.0f);
  EXPECT_EQ(at(0.25f), (std::vector<float>{75, 75, 75, 75}));
  // Away from it, and past both ends of the progress.
  animator.setLeaving(true);
  EXPECT_EQ(at(0.25f), (std::vector<float>{25, 25, 25, 25}));
  EXPECT_EQ(at(-1.0f), (std::vector<float>{0, 0, 0, 0}));
  EXPECT_EQ(at(2.0f), (std::vector<float>{100, 100, 100, 100}));
  // One letter alone takes all of the time.
  animator.setProgress(0.25f);
  EXPECT_EQ(heights(arranged(U"a", {&animator})), std::vector<float>{25});
  EXPECT_TRUE(arranged(U"", {&animator}).empty());
}

TEST(PhTextAnimatorTest, AnEasingMayGoPastThePlace) {
  Animator animator;
  animator.setPosition({0.0f, 100.0f});
  animator.setOpacity(0.0f);
  animator.setOverlap(1.0f);
  animator.setEasing(PhTweenEasing::EaseOutBack);
  animator.setProgress(0.6f);
  const auto letters = arranged(U"a", {&animator});
  EXPECT_LT(yOf(letters[0]), -5.0f);
  EXPECT_FLOAT_EQ(letters[0].color.a, 1.0f) << "but not more than opaque";
}

TEST(PhTextAnimatorTest, TheyBeginInAnOrder) {
  Animator animator;
  animator.setPosition({0.0f, 100.0f});
  animator.setEasing(PhTweenEasing::Linear);
  animator.setOverlap(0.0f);
  const auto at = [&](Order order, float progress, const std::u32string &text) {
    animator.setOrder(order);
    animator.setProgress(progress);
    return heights(arranged(text, {&animator}));
  };
  EXPECT_EQ(at(Order::Backward, 0.25f, U"abcd"),
            (std::vector<float>{100, 100, 100, 0}));
  EXPECT_EQ(at(Order::FromMiddle, 0.5f, U"abcd"),
            (std::vector<float>{100, 0, 0, 100}));
  EXPECT_EQ(at(Order::ToMiddle, 0.5f, U"abcd"),
            (std::vector<float>{0, 100, 100, 0}));
  EXPECT_EQ(at(Order::FromMiddle, 1.0f / 3.0f, U"abcde"),
            (std::vector<float>{100, 100, 0, 100, 100}));
  // By chance, but the same each time: one more is there at each turn.
  std::set<std::vector<float>> seen;
  for (int seed = 0; seed < 8; ++seed) {
    animator.setSeed(seed);
    const auto half = at(Order::Random, 0.5f, U"abcdefgh");
    EXPECT_EQ(std::ranges::count(half, 0.0f), 4);
    EXPECT_EQ(half, at(Order::Random, 0.5f, U"abcdefgh"));
    seen.insert(half);
  }
  EXPECT_GT(seen.size(), 4u);
}

TEST(PhTextAnimatorTest, SpacesAreNotWaitedFor) {
  Animator animator;
  animator.setPosition({0.0f, 100.0f});
  animator.setEasing(PhTweenEasing::Linear);
  animator.setOverlap(0.0f);
  animator.setProgress(0.5f);
  EXPECT_EQ(heights(arranged(U"a  b", {&animator})),
            (std::vector<float>{0, 0, 0, 100}));
  // The wide one of Japanese too.
  EXPECT_EQ(heights(arranged(U"\u3042\u3000\u3044", {&animator})),
            (std::vector<float>{0, 0, 100}));
  animator.setUnit(Unit::Words);
  EXPECT_EQ(heights(arranged(U"ab cd", {&animator})),
            (std::vector<float>{0, 0, 0, 100, 100}));
  EXPECT_EQ(heights(arranged(U"ab\ncd", {&animator})),
            (std::vector<float>{0, 0, 0, 0}))
      << "another line is another word, 100 lower and 100 up";
  animator.setUnit(Unit::Lines);
  animator.setPosition({0.0f, 10.0f});
  EXPECT_EQ(heights(arranged(U"a b\nc", {&animator})),
            (std::vector<float>{0, 0, 0, -90}));
}

TEST(PhTextAnimatorTest, PhrasesTakeTheirTurnWithoutSpaces) {
  Animator animator;
  animator.setPosition({0.0f, 100.0f});
  animator.setEasing(PhTweenEasing::Linear);
  animator.setOverlap(0.0f);
  animator.setProgress(0.5f);
  // Two phrases, which are one word.
  const std::u32string text = U"\u60F3\u3044\u3092\u304B\u305F\u3061\u306B";
  ASSERT_EQ(phPhraseStarts(text), std::vector<uint32_t>{3});
  animator.setUnit(Unit::Phrases);
  EXPECT_EQ(heights(arranged(text, {&animator})),
            (std::vector<float>{0, 0, 0, 100, 100, 100, 100}));
  animator.setUnit(Unit::Words);
  EXPECT_EQ(heights(arranged(text, {&animator})),
            (std::vector<float>(7, 50.0f)));
  // Of a text with spaces they are the words, and a line ends one.
  animator.setUnit(Unit::Phrases);
  EXPECT_EQ(heights(arranged(U"ab cd", {&animator})),
            (std::vector<float>{0, 0, 0, 100, 100}));
  EXPECT_EQ(heights(arranged(U"ab\ncd", {&animator})),
            (std::vector<float>{0, 0, 0, 0}));
  // Kept together, that takes no turn; and parted.
  EXPECT_EQ(
      heights(arranged(U"\u60F3\u3044\u3092\u2060\u304B\u305F", {&animator})),
      (std::vector<float>(6, 50.0f)));
  EXPECT_EQ(heights(arranged(U"\u60F3\u200B\u3044", {&animator})),
            (std::vector<float>{0, 0, 100}));
  animator.setUnit(Unit::Letters);
  EXPECT_EQ(heights(arranged(U"a\u2060b", {&animator})),
            (std::vector<float>{0, 0, 100}));
}

TEST(PhTextAnimatorTest, ATextTellsWhetherItGoesByItsPhrases) {
  PhLayer layer("Text");
  auto text = addText(layer, "AB");
  EXPECT_FALSE(text->usesPhrases());
  auto animator = addAnimator(layer);
  EXPECT_FALSE(text->usesPhrases());
  animator->setUnit(Unit::Phrases);
  EXPECT_TRUE(text->usesPhrases());
  animator->setUnit(Unit::Letters);
  text->setWrapsAtPhrases(true);
  EXPECT_FALSE(text->usesPhrases()) << "it is not wrapped";
  text->setWrapLength(100.0f);
  EXPECT_TRUE(text->usesPhrases());
}

TEST(PhTextAnimatorTest, UnitsAreCountedWithoutAFont) {
  const std::string text = "Ab  c\nde\n\n\xE3\x81\x8C f"; // the kana for "ga"
  EXPECT_EQ(Animator::countOf(text, Unit::Letters), 7);
  EXPECT_EQ(Animator::countOf(text, Unit::Characters), 10);
  EXPECT_EQ(Animator::countOf(text, Unit::Words), 5);
  EXPECT_EQ(Animator::countOf(text, Unit::Phrases), 5);
  EXPECT_EQ(Animator::countOf(text, Unit::Lines), 3);
  // With its voice mark apart it is one letter still, and so is a family.
  EXPECT_EQ(Animator::countOf("\xE3\x81\x8B\xE3\x82\x99", Unit::Letters), 1);
  EXPECT_EQ(Animator::countOf("\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7",
                              Unit::Letters),
            1);
  for (const Unit unit : {Unit::Letters, Unit::Characters, Unit::Words,
                          Unit::Phrases, Unit::Lines})
    EXPECT_EQ(Animator::countOf("", unit), 0);
}

// A joiner is not to be seen, whatever the font has for it.
TEST(PhTextAnimatorTest, AJoinerTakesNoPlace) {
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "AB");
  auto animator = addAnimator(layer);
  animator->setUnit(Unit::Phrases);
  animator->setProgress(1.0f);
  text->onUpdateContent();
  const float width = text->contentSize().x();
  const size_t vertices = text->shape()->vertices.size();
  for (const char *joined : {"A\xE2\x81\xA0"
                             "B",
                             "A\xE2\x80\x8B"
                             "B"}) {
    text->setText(joined);
    text->onUpdateContent();
    EXPECT_NEAR(text->contentSize().x(), width, 8.0f) << "but for the kerning";
    EXPECT_EQ(text->shape()->vertices.size(), vertices);
  }
}

TEST(PhTextAnimatorTest, APieceTurnsAboutItsOwnAnchor) {
  Animator animator;
  animator.setScale({0.0f, 0.0f});
  // A letter is 50 wide and 80 high.
  auto letters = arranged(U"ab", {&animator});
  EXPECT_NEAR(xOf(letters[1]), 75.0f, 1e-3f);
  EXPECT_NEAR(yOf(letters[1]), 40.0f, 1e-3f);
  animator.setUnit(Unit::Words);
  letters = arranged(U"ab cd", {&animator});
  EXPECT_NEAR(xOf(letters[0]), 50.0f, 1e-3f);
  EXPECT_NEAR(xOf(letters[4]), 200.0f, 1e-3f);
  animator.setAnchor({0.0f, 0.0f});
  letters = arranged(U"ab cd", {&animator});
  EXPECT_NEAR(xOf(letters[4]), 150.0f, 1e-3f);
  EXPECT_NEAR(yOf(letters[4]), 0.0f, 1e-3f);
  // Against the clock, about where the word begins.
  animator.setScale({1.0f, 1.0f});
  animator.setRotation(90.0f);
  letters = arranged(U"ab", {&animator});
  EXPECT_NEAR(xOf(letters[1]), 0.0f, 1e-3f);
  EXPECT_NEAR(yOf(letters[1]), 50.0f, 1e-3f);
}

TEST(PhTextAnimatorTest, SeveralDoSoTogether) {
  Animator away, turn, word;
  away.setPosition({0.0f, 100.0f});
  turn.setRotation(180.0f);
  // Moved by one, a letter still turns about itself in another, and whichever
  // is first.
  for (const auto &both :
       {std::vector<const Animator *>{&away, &turn}, {&turn, &away}}) {
    const auto letters = arranged(U"ab", both);
    EXPECT_NEAR(xOf(letters[1]), 100.0f, 1e-3f);
    EXPECT_NEAR(yOf(letters[1]), 180.0f, 1e-3f);
  }
  // And with its word about that.
  word.setUnit(Unit::Words);
  word.setScale({2.0f, 2.0f});
  word.setAnchor({0.0f, 0.0f});
  const auto letters = arranged(U"ab", {&word, &away});
  EXPECT_NEAR(xOf(letters[1]), 100.0f, 1e-3f);
  EXPECT_NEAR(yOf(letters[1]), 200.0f, 1e-3f);
  EXPECT_FLOAT_EQ(letters[1].places[0], 200.0f);
}

TEST(PhTextAnimatorTest, SpacingKeepsTheLineWhereItIsAligned) {
  Animator animator;
  animator.setLetterSpacing(10.0f);
  const auto at = [&](PhTextAlign align) {
    std::vector<float> all;
    for (const auto &letter : arranged(U"a c\nb", {&animator}, align))
      all.push_back(xOf(letter));
    return all;
  };
  EXPECT_EQ(at(PhTextAlign::Left), (std::vector<float>{0, 60, 120, 0}));
  EXPECT_EQ(at(PhTextAlign::Center), (std::vector<float>{-10, 50, 110, 0}));
  EXPECT_EQ(at(PhTextAlign::Right), (std::vector<float>{-20, 40, 100, 0}));
}

TEST(PhTextAnimatorTest, ARangeIsAPartOfTheText) {
  Animator animator;
  animator.setSelection(Selection::Range);
  animator.setPosition({0.0f, 100.0f});
  const auto now = [&] { return heights(arranged(U"abcd", {&animator})); };
  EXPECT_EQ(now(), (std::vector<float>{100, 100, 100, 100}));
  animator.setEnd(0.375f);
  EXPECT_EQ(now(), (std::vector<float>{100, 50, 0, 0}));
  animator.setOffset(0.5f);
  EXPECT_EQ(now(), (std::vector<float>{0, 0, 100, 50}));
  // Either of them first.
  animator.setStart(0.375f);
  animator.setEnd(0.0f);
  EXPECT_EQ(now(), (std::vector<float>{0, 0, 100, 50}));
  animator.setOffset(0.0f);
  animator.setStart(0.0f);
  animator.setEnd(1.0f);
  animator.setAmount(-1.0f);
  animator.setFalloff(Falloff::RampUp);
  EXPECT_EQ(now(), (std::vector<float>{-12.5f, -37.5f, -62.5f, -87.5f}));
  animator.setAmount(1.0f);
  animator.setFalloff(Falloff::RampDown);
  EXPECT_EQ(now(), (std::vector<float>{87.5f, 62.5f, 37.5f, 12.5f}));
  animator.setFalloff(Falloff::Triangle);
  EXPECT_EQ(now(), (std::vector<float>{25, 75, 75, 25}));
  for (const Falloff falloff : {Falloff::Round, Falloff::Smooth}) {
    animator.setFalloff(falloff);
    const auto all = now();
    EXPECT_EQ(all[0], all[3]);
    EXPECT_GT(all[1], all[0]);
    EXPECT_LE(all[1], 100.0f);
    animator.setOffset(2.0f);
    EXPECT_EQ(now(), (std::vector<float>{0, 0, 0, 0})) << "nothing outside";
    animator.setOffset(0.0f);
  }
  // A range of nothing.
  animator.setEnd(0.0f);
  for (const Falloff falloff :
       {Falloff::Square, Falloff::RampUp, Falloff::Smooth}) {
    animator.setFalloff(falloff);
    for (const float y : now())
      EXPECT_TRUE(std::isfinite(y));
  }
}

TEST(PhTextAnimatorTest, ColoursAndOpacityAreOfEach) {
  Animator animator;
  animator.setSelection(Selection::Range);
  animator.setEnd(0.5f);
  animator.setColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  animator.setOpacity(0.25f);
  auto letters = arranged(U"ab", {&animator});
  EXPECT_EQ(letters[0].color, PhColor(1.0f, 1.0f, 1.0f, 0.25f));
  EXPECT_EQ(letters[1].color, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  animator.setRecolors(true);
  animator.setAmount(0.5f);
  letters = arranged(U"ab", {&animator});
  EXPECT_EQ(letters[0].color, PhColor(1.0f, 0.5f, 0.5f, 0.625f));
}

TEST(PhTextAnimatorTest, AWiggleIsOfEachByItself) {
  Animator animator;
  animator.setPosition({100.0f, 100.0f});
  animator.setWiggle(1.0f);
  std::set<float> seen;
  float most = 0.0f;
  for (int i = 0; i < 50; ++i) {
    animator.setWigglePhase(static_cast<float>(i) * 0.37f);
    const auto letters = arranged(U"ab", {&animator});
    const float a = xOf(letters[0]), b = xOf(letters[1]) - 50.0f;
    EXPECT_LE(std::abs(a), 100.0f);
    EXPECT_NE(a, b);
    EXPECT_NE(a, yOf(letters[0])) << "not along one line";
    seen.insert(a);
    most = std::max(most, std::abs(a));
  }
  EXPECT_GT(seen.size(), 40u);
  EXPECT_GT(most, 50.0f);
}

TEST(PhTextAnimatorTest, NumbersThatAreNoneAreNotTaken) {
  constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
  constexpr float kEndless = std::numeric_limits<float>::infinity();
  Animator animator;
  const uint64_t before = animator.revision();
  for (const float bad : {kNone, kEndless}) {
    animator.setProgress(bad);
    animator.setOverlap(kNone);
    animator.setDuration(bad);
    animator.setWiggle(kNone);
    animator.setOpacity(kNone);
    animator.setRotation(bad);
    animator.setPosition({bad, 0.0f});
    animator.setLetterSpacing(bad);
  }
  EXPECT_EQ(animator.revision(), before);
  // What is too large to be anywhere is not drawn, and breaks nothing.
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "ab");
  addAnimator(layer)->setPosition({3e38f, 3e38f});
  addAnimator(layer)->setPosition({3e38f, 3e38f});
  text->onUpdateContent();
  EXPECT_TRUE(text->shape()->empty());
}

TEST(PhTextAnimatorTest, TheTextIsMadeOfWhatTheySay) {
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "Hello");
  text->onUpdateContent();
  const std::vector<float> still = text->shape()->vertices;
  const PhVector2f size = layer.size();
  ASSERT_FALSE(still.empty());

  auto animator = addAnimator(layer);
  text->onUpdateContent();
  ASSERT_EQ(text->shape()->vertices.size(), still.size());
  for (size_t i = 0; i < still.size(); ++i)
    ASSERT_NEAR(text->shape()->vertices[i], still[i], 1e-5f)
        << "one that does nothing changes nothing";

  // In pixels of the layer, whose size stays.
  animator->setPosition({0.0f, 50.0f});
  text->onUpdateContent();
  EXPECT_EQ(layer.size(), size);
  EXPECT_NEAR(text->shape()->vertices[1], still[1] + 50.0f / size.y(), 1e-5f);
  EXPECT_EQ(text->shape()->layout, PhVertexLayout2d::Pos);
  const uint64_t revision = text->shape()->revision;
  text->onUpdateContent();
  EXPECT_EQ(text->shape()->revision, revision) << "only where it changed";

  // With colours of their own, and none at all where nothing is seen.
  animator->setRecolors(true);
  animator->setColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  text->onUpdateContent();
  ASSERT_EQ(text->shape()->layout, PhVertexLayout2d::PosPaint);
  EXPECT_STREQ(text->material()->shaderKey(), "drawing2d");
  EXPECT_FLOAT_EQ(text->shape()->vertices[3], 0.0f);
  animator->setOpacity(0.0f);
  text->onUpdateContent();
  EXPECT_TRUE(text->shape()->empty());
  // The text's own colour is in them.
  animator->setOpacity(0.5f);
  animator->setRecolors(false);
  text->onUpdateContent();
  text->setColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  text->onUpdateContent();
  EXPECT_FLOAT_EQ(text->shape()->vertices[2], 0.0f);
  EXPECT_FLOAT_EQ(text->shape()->vertices[3], 1.0f);
  EXPECT_FLOAT_EQ(text->shape()->vertices[5], 0.5f);

  // One that gives them the colour they have, until the text has another.
  animator->setOpacity(1.0f);
  animator->setRecolors(true);
  animator->setColor(text->color());
  text->onUpdateContent();
  EXPECT_EQ(text->shape()->layout, PhVertexLayout2d::Pos);
  text->setColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  text->onUpdateContent();
  ASSERT_EQ(text->shape()->layout, PhVertexLayout2d::PosPaint);
  EXPECT_FLOAT_EQ(text->shape()->vertices[3], 1.0f);

  animator->setEnabled(false);
  text->onUpdateContent();
  EXPECT_EQ(text->shape()->vertices, still);
  EXPECT_STREQ(text->material()->shaderKey(), "text_poly");
}

TEST(PhTextAnimatorTest, LinesThatGoDownAreMovedAlongThem) {
  PhTextLayout layout;
  layout.isVertical = true;
  for (uint32_t i = 0; i < 3; ++i)
    layout.glyphs.push_back({.codepoint = U'\u6625',
                             .cluster = i,
                             .x = 0.5f,
                             .y = -0.8f - static_cast<float>(i),
                             .baseline = 1.0f,
                             .advance = 1.0f,
                             .along = static_cast<float>(i)});
  // As one of them that lies.
  layout.glyphs[2].shape = {0.0f, -1.0f, 1.0f, 0.0f};
  const auto of = [&](const Animator &animator, PhTextAlign align) {
    const Animator *all[] = {&animator};
    return Animator::arranged(
        {layout, align, 100.0f, 0.8f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)}, all);
  };
  Animator still;
  auto letters = of(still, PhTextAlign::Left);
  EXPECT_FLOAT_EQ(xOf(letters[1]), 50.0f);
  EXPECT_FLOAT_EQ(yOf(letters[1]), -180.0f);
  EXPECT_EQ(letters[1].middle, PhVector2f(100.0f, -150.0f));
  EXPECT_FLOAT_EQ(letters[2].places[1], -100.0f);

  Animator apart;
  apart.setLetterSpacing(10.0f);
  letters = of(apart, PhTextAlign::Left);
  EXPECT_FLOAT_EQ(xOf(letters[2]), 50.0f);
  EXPECT_FLOAT_EQ(yOf(letters[1]), -190.0f);
  EXPECT_FLOAT_EQ(yOf(letters[2]), -300.0f);
  EXPECT_FLOAT_EQ(yOf(of(apart, PhTextAlign::Right)[0]), -60.0f);

  // Each about its middle, which stays.
  Animator larger;
  larger.setScale({2.0f, 2.0f});
  letters = of(larger, PhTextAlign::Left);
  EXPECT_FLOAT_EQ(xOf(letters[0]), 0.0f);
  EXPECT_FLOAT_EQ(yOf(letters[0]), -110.0f);
}

TEST(PhTextWrapTest, TheLayerIsAsWideAsItsLinesMayBe) {
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "one two three four");
  const PhVector2f whole = layer.size();
  text->setWrapLength(std::round(whole.x() * 0.6f));
  EXPECT_FLOAT_EQ(layer.size().x(), std::round(whole.x() * 0.6f));
  EXPECT_GT(layer.size().y(), whole.y() * 1.5f);
  const float two = layer.size().y();

  // Made wider, it has fewer lines and letters of the same size.
  layer.setSize({whole.x() + 10.0f, 5.0f});
  EXPECT_EQ(text->fontSize(), 100);
  EXPECT_FLOAT_EQ(text->wrapLength(), whole.x() + 10.0f);
  EXPECT_FLOAT_EQ(layer.size().x(), whole.x() + 10.0f);
  EXPECT_FLOAT_EQ(layer.size().y(), whole.y());
  layer.setSize({std::round(whole.x() * 0.6f), 5.0f});
  EXPECT_FLOAT_EQ(layer.size().y(), two);
  // Larger letters have less of the text in a line.
  text->setFontSize(200);
  EXPECT_FLOAT_EQ(layer.size().x(), std::round(whole.x() * 0.6f));
  EXPECT_GT(layer.size().y(), two * 2.5f);

  // Without, its size is that of the letters as ever.
  text->setWrapLength(0.0f);
  text->setFontSize(100);
  EXPECT_FLOAT_EQ(layer.size().x(), whole.x());
  layer.setSize({whole.x() * 0.5f, whole.y() * 0.5f});
  EXPECT_EQ(text->fontSize(), 50);
  text->setWrapLength(-1.0f);
  EXPECT_FLOAT_EQ(text->wrapLength(), 0.0f);
}

// Whatever its font has: a letter it does not is of another, or a box.
TEST(PhTextWrapTest, MayBeAtItsPhrases) {
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  // Two phrases, of three letters and four.
  auto text = addText(layer, "\u60F3\u3044\u3092\u304B\u305F\u3061\u306B");
  EXPECT_EQ(text->lineCount(), 1);
  text->setWrapLength(layer.size().x() * 0.8f);
  EXPECT_EQ(text->lineCount(), 2);
  auto animator = addAnimator(layer);
  animator->setUnit(Unit::Lines);
  animator->setEasing(PhTweenEasing::Linear);
  animator->setOverlap(0.0f);
  animator->setOpacity(0.0f);
  animator->setProgress(0.5f);
  const auto inFirstLine = [&] {
    text->onUpdateContent();
    size_t seen = 0;
    const auto &vertices = text->shape()->vertices;
    for (size_t i = 1; i < vertices.size();
         i += text->shape()->floatsPerVertex())
      seen += vertices[i] > 0.5f ? 1 : 0;
    return seen;
  };
  // As many as these letters have by themselves.
  const auto verticesOf = [](const std::string &letters) {
    PhLayer alone("Alone");
    const auto part = addText(alone, letters);
    part->onUpdateContent();
    return part->shape()->vertexCount();
  };
  EXPECT_EQ(inFirstLine(), verticesOf("\u60F3\u3044\u3092\u304B\u305F"));
  text->setWrapsAtPhrases(true);
  EXPECT_EQ(text->lineCount(), 2);
  EXPECT_EQ(inFirstLine(), verticesOf("\u60F3\u3044\u3092"));

  text->setText("a\n\nb");
  EXPECT_EQ(text->lineCount(), 2) << "an empty one is none";
  PhTextLayerComponent bare;
  bare.setText("a\nb");
  EXPECT_EQ(bare.lineCount(), 2) << "without a font too";
}

TEST(PhTextWrapTest, LinesThatGoDownAreWithinTheLayer) {
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "Hxgj \u00A9\u2122 12\nH");
  const PhVector2f across = layer.size();
  text->setVertical(true);
  text->onUpdateContent();
  EXPECT_GT(layer.size().y(), layer.size().x());
  EXPECT_NEAR(layer.size().x(), across.y(), 1e-3f);
  const auto isWithin = [&] {
    const auto &vertices = text->shape()->vertices;
    EXPECT_FALSE(vertices.empty());
    for (const float at : vertices)
      if (at < -1e-4f || at > 1.0001f)
        return false;
    return true;
  };
  EXPECT_TRUE(isWithin());
  const std::vector<float> still = text->shape()->vertices;
  addAnimator(layer);
  text->onUpdateContent();
  ASSERT_EQ(text->shape()->vertices.size(), still.size());
  for (size_t i = 0; i < still.size(); ++i)
    ASSERT_NEAR(text->shape()->vertices[i], still[i], 1e-5f);
  // Its letters are looked for one below the other.
  const auto parts = text->shownParts();
  ASSERT_GE(parts.size(), 3u);
  const PhVector2f first = PhVectorTransforms::moved(parts[1], {0.5f, 0.5f}),
                   second = PhVectorTransforms::moved(parts[2], {0.5f, 0.5f});
  EXPECT_NEAR(first.x(), second.x(), 1e-4f);
  EXPECT_GT(first.y(), second.y());

  // Made shorter, it has more lines.
  text->setWrapLength(layer.size().y());
  const float width = layer.size().x();
  layer.setSize({width, layer.size().y() * 0.5f});
  EXPECT_GT(layer.size().x(), width);
}

TEST(PhTextWrapTest, AJustifiedLineReachesBothSides) {
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "HH HH HH HH HH");
  text->setWrapLength(layer.size().x() * 0.72f);
  const auto reaches = [&] {
    text->onUpdateContent();
    const auto &vertices = text->shape()->vertices;
    float most = 0.0f;
    for (size_t i = 0; i < vertices.size();
         i += text->shape()->floatsPerVertex())
      most = std::max(most, vertices[i]);
    return most;
  };
  const float ragged = reaches();
  EXPECT_LT(ragged, 0.95f);
  text->setJustified(true);
  EXPECT_GT(reaches(), 0.97f);
  EXPECT_LE(reaches(), 1.0001f);
}

TEST(PhTextWrapTest, RubyIsPartOfTheTextAndGoesWithItsLetter) {
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "|HH\u300Axx\u300B H");
  EXPECT_EQ(text->plainText(), text->text());
  const float wide = layer.size().x(), high = layer.size().y();
  text->setReadsRuby(true);
  EXPECT_EQ(text->plainText(), "HH H");
  EXPECT_LT(layer.size().x(), wide);
  EXPECT_GT(layer.size().y(), high);
  text->onUpdateContent();
  const std::vector<float> still = text->shape()->vertices;
  ASSERT_FALSE(still.empty());
  for (const float at : still) {
    EXPECT_GE(at, -1e-4f);
    EXPECT_LE(at, 1.0001f);
  }
  // With the first letter goes what is over it: half of the ruby and one of
  // three letters. Without any of it there is one of three less.
  auto animator = addAnimator(layer);
  animator->setSelection(Selection::Range);
  animator->setPosition({0.0f, 1000.0f});
  animator->setEnd(1.0f / 3.0f);
  text->onUpdateContent();
  const std::vector<float> moved = text->shape()->vertices;
  ASSERT_EQ(moved.size(), still.size());
  size_t large = 0, small = 0;
  const float line = 1.0f - 0.45f * 100.0f / layer.size().y();
  for (size_t i = 1; i < still.size(); i += 2) {
    if (std::abs(moved[i] - still[i]) < 1e-3f)
      continue;
    EXPECT_NEAR((moved[i] - still[i]) * layer.size().y(), 1000.0f, 0.5f);
    ++(still[i] > line ? small : large);
  }
  EXPECT_GT(small, 0u) << "the ruby stayed behind";
  EXPECT_GT(large, 0u);
}

TEST(PhTextWrapTest, IsKeptInAFile) {
  PhTextLayerComponent text;
  text.setWrapLength(320.0f);
  text.setWrapsAtPhrases(true);
  text.setVertical(true);
  text.setUprightDigits(9);
  EXPECT_EQ(text.uprightDigits(), 4);
  text.setUprightDigits(3);
  text.setJustified(true);
  text.setClosesUpPunctuation(true);
  text.setHangsPunctuation(true);
  text.setReadsRuby(true);
  auto *type = PhTypeRegistry::getType<PhTextLayerComponent>();
  PhTextLayerComponent read;
  PhReflectionArchive::load(&read, type,
                            PhReflectionArchive::save(&text, type));
  EXPECT_FLOAT_EQ(read.wrapLength(), 320.0f);
  EXPECT_TRUE(read.wrapsAtPhrases());
  EXPECT_TRUE(read.isVertical());
  EXPECT_EQ(read.uprightDigits(), 3);
  EXPECT_TRUE(read.isJustified());
  EXPECT_TRUE(read.closesUpPunctuation());
  EXPECT_TRUE(read.hangsPunctuation());
  EXPECT_TRUE(read.readsRuby());
}

TEST(PhTextAnimatorTest, GoesOnByItselfAndStartsOver) {
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Text");
  auto text = addText(*layer, "ab");
  auto animator = addAnimator(*layer);
  animator->setPosition({0.0f, 50.0f});
  scene.load();
  double now = 0.0;
  const auto go = [&](int steps) {
    for (int i = 0; i < steps; ++i)
      scene.advanceContent(now += 0.1);
    return text->shape()->vertices[1];
  };
  EXPECT_FALSE(animator->hasLiveContent());
  const float before = go(2);
  EXPECT_EQ(go(5), before);
  animator->setDuration(1.0f);
  EXPECT_TRUE(animator->hasLiveContent());
  EXPECT_LT(go(4), before);
  const float after = go(12);
  EXPECT_NEAR(after, before - 50.0f / layer->size().y(), 1e-4f);
  EXPECT_FALSE(animator->hasLiveContent()) << "once it has arrived";
  const uint64_t revision = text->shape()->revision;
  go(3);
  EXPECT_EQ(text->shape()->revision, revision);
  animator->onRewind();
  EXPECT_TRUE(animator->hasLiveContent());
  EXPECT_NEAR(go(1), before, 1e-4f) << "however long it stood still";
  EXPECT_LT(go(4), before);
}

TEST(PhTextAnimatorTest, IsKeptInAFileAndIsForAText) {
  auto *type = PhTypeRegistry::findType("TextAnimatorLayerComponent");
  ASSERT_NE(type, nullptr);
  PhLayer layer("Text");
  EXPECT_EQ(phComponentMissingRequirement(type, phPresentComponentTypes(layer)),
            "TextLayerComponent");
  layer.addComponent(std::make_shared<PhTextLayerComponent>());
  auto animator = addAnimator(layer);
  animator->setUnit(Unit::Words);
  animator->setOrder(Order::Random);
  animator->setSelection(Selection::Range);
  animator->setFalloff(Falloff::Smooth);
  animator->setEasing(PhTweenEasing::EaseOutBack);
  animator->setPosition({3.0f, 4.0f});
  animator->setRecolors(true);
  addAnimator(layer)->setSeed(7);
  const auto node = PhSceneNodeArchive::instantiateNode(
      PhSceneNodeArchive::saveNode(layer, PhSceneNodeArchive::resolver()),
      [] { return std::make_unique<PhLayer>(); });
  ASSERT_NE(node, nullptr);
  const auto all =
      static_cast<const PhLayer &>(*node).getComponents<Animator>();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0]->unit(), Unit::Words);
  EXPECT_EQ(all[0]->order(), Order::Random);
  EXPECT_EQ(all[0]->selection(), Selection::Range);
  EXPECT_EQ(all[0]->falloff(), Falloff::Smooth);
  EXPECT_EQ(all[0]->easing(), PhTweenEasing::EaseOutBack);
  EXPECT_EQ(all[0]->position(), PhVector2f(3.0f, 4.0f));
  EXPECT_TRUE(all[0]->recolors());
  EXPECT_EQ(all[1]->seed(), 7);
}

// A line around each letter, in pixels, which leaves the text its size.
TEST(PhTextOutlineTest, LiesAroundTheLetters) {
  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "I");
  text->onUpdateContent();
  EXPECT_TRUE(text->overlays().empty());
  const PhVector2f size = text->contentSize();
  // The box of what is drawn, in pixels.
  struct Box {
    PhVector2f least{1e9f, 1e9f}, most{-1e9f, -1e9f};
  };
  const auto boxOf = [&](const PhShape2d &shape) {
    Box box;
    const size_t stride = shape.floatsPerVertex();
    for (size_t i = 0; i + 1 < shape.vertices.size(); i += stride) {
      const PhVector2f at(shape.vertices[i] * size.x(),
                          shape.vertices[i + 1] * size.y());
      box.least = {std::min(box.least.x(), at.x()),
                   std::min(box.least.y(), at.y())};
      box.most = {std::max(box.most.x(), at.x()),
                  std::max(box.most.y(), at.y())};
    }
    return box;
  };
  const auto areaOf = [&](const PhShape2d &shape) {
    const size_t stride = shape.floatsPerVertex();
    const auto at = [&](size_t i) {
      const float *v = &shape.vertices[shape.indices[i] * stride];
      return PhVector2f(v[0] * size.x(), v[1] * size.y());
    };
    float area = 0.0f;
    for (size_t i = 0; i + 2 < shape.indices.size(); i += 3) {
      const PhVector2f a(at(i + 1) - at(i)), b(at(i + 2) - at(i));
      area += std::abs(a.x() * b.y() - a.y() * b.x()) * 0.5f;
    }
    return area;
  };
  const Box letter = boxOf(*text->shape());

  text->setOutlineWidth(6.0f);
  text->setOutlineJoin(PhTextLayerComponent::Join::Miter);
  text->onUpdateContent();
  EXPECT_EQ(text->contentSize(), size);
  ASSERT_EQ(text->overlays().size(), 1u);
  EXPECT_TRUE(text->overlays()[0].under);
  const Box line = boxOf(*text->overlays()[0].shape);
  EXPECT_NEAR(line.least.x(), letter.least.x() - 3.0f, 0.05f);
  EXPECT_NEAR(line.least.y(), letter.least.y() - 3.0f, 0.05f);
  EXPECT_NEAR(line.most.x(), letter.most.x() + 3.0f, 0.05f);
  EXPECT_NEAR(line.most.y(), letter.most.y() + 3.0f, 0.05f);
  // An I is a bar, and what is further in than the line is left out of it.
  const PhVector2f bar(letter.most - letter.least);
  EXPECT_NEAR(areaOf(*text->overlays()[0].shape),
              (bar.x() + 6.0f) * (bar.y() + 6.0f) -
                  (bar.x() - 6.0f) * (bar.y() - 6.0f),
              2.0f);
  text->setOutlineBehind(false);
  EXPECT_FALSE(text->overlays()[0].under);

  // The same letters in another size have their line as wide.
  text->setFontSize(50);
  text->onUpdateContent();
  const PhVector2f half = text->contentSize();
  const auto &smaller = *text->overlays()[0].shape;
  float least = 1e9f;
  for (size_t i = 0; i + 1 < smaller.vertices.size();
       i += smaller.floatsPerVertex())
    least = std::min(least, smaller.vertices[i] * half.x());
  EXPECT_NEAR(least, letter.least.x() * 0.5f - 3.0f, 0.05f);

  text->setOutlineWidth(0.0f);
  text->onUpdateContent();
  EXPECT_TRUE(text->overlays().empty());
  for (const float bad : {-3.0f, std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN()})
    text->setOutlineWidth(bad);
  EXPECT_FLOAT_EQ(text->outlineWidth(), 0.0f);
}

TEST(PhTextOutlineTest, FadesAndIsColouredWithItsLetter) {
  Animator animator;
  animator.setSelection(Selection::Range);
  animator.setEnd(0.5f);
  animator.setOpacity(0.5f);
  auto letters = arranged(U"ab", {&animator});
  EXPECT_EQ(letters[0].outlineColor, PhColor(0.0f, 0.0f, 0.0f, 0.5f));
  EXPECT_EQ(letters[1].outlineColor, PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  animator.setRecolorsOutline(true);
  animator.setOutlineColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  letters = arranged(U"ab", {&animator});
  EXPECT_EQ(letters[0].outlineColor, PhColor(1.0f, 0.0f, 0.0f, 0.5f));
  EXPECT_EQ(letters[0].color, PhColor(1.0f, 1.0f, 1.0f, 0.5f));

  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "ab");
  text->setOutlineWidth(4.0f);
  auto mover = addAnimator(layer);
  mover->setSelection(Selection::Range);
  mover->setOpacity(0.0f);
  mover->setEnd(0.0f);
  text->onUpdateContent();
  ASSERT_EQ(text->overlays().size(), 1u);
  const size_t both = text->overlays()[0].shape->indices.size();
  EXPECT_EQ(text->overlays()[0].shape->layout, PhVertexLayout2d::Pos);
  // One that cannot be seen is not drawn.
  mover->setEnd(0.5f);
  text->onUpdateContent();
  ASSERT_EQ(text->overlays().size(), 1u);
  EXPECT_EQ(text->overlays()[0].shape->layout, PhVertexLayout2d::PosPaint);
  EXPECT_LT(text->overlays()[0].shape->indices.size(), both);
}

// First the line around it and then what is inside.
TEST(PhTextOutlineTest, IsDrawnAndThenFilled) {
  using From = Animator::DrawnFrom;
  Animator animator;
  animator.setOverlap(0.0f);
  animator.setEasing(PhTweenEasing::Linear);
  animator.setDrawn(0.0f);
  animator.setDrawnFrom(From::End);
  animator.setDrawnWidth(3.0f);
  animator.setProgress(0.75f);
  auto letters = arranged(U"ab", {&animator});
  EXPECT_FLOAT_EQ(letters[0].drawn, 1.0f);
  EXPECT_FLOAT_EQ(letters[1].drawn, 0.5f);
  EXPECT_EQ(letters[1].drawnFrom, From::End);
  EXPECT_FLOAT_EQ(letters[1].drawnWidth, 3.0f);
  EXPECT_EQ(letters[1].color, letters[0].color);
  Animator other;
  other.setOverlap(1.0f);
  other.setDrawn(0.5f);
  letters = arranged(U"ab", {&animator, &other});
  EXPECT_FLOAT_EQ(letters[1].drawn, 0.25f) << "each has its part";
  animator.setDrawn(std::numeric_limits<float>::quiet_NaN());
  animator.setDrawnWidth(std::numeric_limits<float>::infinity());
  EXPECT_FLOAT_EQ(animator.drawn(), 0.0f);
  EXPECT_FLOAT_EQ(animator.drawnWidth(), 3.0f);

  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "I");
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f);
  text->setColor(red);
  auto mover = addAnimator(layer);
  mover->setOverlap(1.0f);
  mover->setDrawnWidth(4.0f);
  const PhVector2f size = text->contentSize();
  struct Seen {
    float area = 0.0f, least = 1e9f, most = -1e9f, alpha = 0.0f;
  };
  // What there is of a shape in pixels, and how opaque it is.
  const auto seen = [&](const PhShape2d *shape) {
    Seen all;
    if (!shape || shape->empty())
      return all;
    const size_t stride = shape->floatsPerVertex();
    const auto at = [&](size_t i) {
      const float *v = &shape->vertices[shape->indices[i] * stride];
      return PhVector2f(v[0] * size.x(), v[1] * size.y());
    };
    for (size_t i = 0; i + 2 < shape->indices.size(); i += 3) {
      const PhVector2f a(at(i + 1) - at(i)), b(at(i + 2) - at(i));
      all.area += std::abs(a.x() * b.y() - a.y() * b.x()) * 0.5f;
      all.least =
          std::min({all.least, at(i).y(), at(i + 1).y(), at(i + 2).y()});
      all.most = std::max({all.most, at(i).y(), at(i + 1).y(), at(i + 2).y()});
    }
    all.alpha = shape->layout == PhVertexLayout2d::PosPaint
                    ? shape->vertices[stride - 1]
                    : 1.0f;
    return all;
  };
  const auto lineAt = [&](float drawn) {
    mover->setDrawn(drawn);
    text->onUpdateContent();
    return text->overlays().empty() ? Seen() : seen(text->overlays()[0].shape);
  };
  const auto inside = [&] { return seen(text->shape()); };

  EXPECT_FLOAT_EQ(lineAt(1.0f).area, 0.0f) << "it has no outline of its own";
  const Seen whole = inside();
  EXPECT_FLOAT_EQ(lineAt(0.0f).area, 0.0f);
  EXPECT_FLOAT_EQ(inside().area, 0.0f);
  const Seen all = lineAt(0.6f);
  EXPECT_FLOAT_EQ(inside().area, 0.0f) << "only its outline";
  EXPECT_FLOAT_EQ(all.alpha, 1.0f);
  EXPECT_NEAR(all.most - all.least, whole.most - whole.least + 4.0f, 0.1f);
  for (const From from : {From::Start, From::Middle, From::End}) {
    mover->setDrawnFrom(from);
    // With a round end on either side of it, and a corner here and there.
    EXPECT_NEAR(lineAt(0.3f).area, all.area * 0.5f + 12.6f, 8.0f);
    EXPECT_NEAR(lineAt(0.5999f).area, all.area, 8.0f) << "nothing jumps";
    EXPECT_FLOAT_EQ(inside().area, 0.0f);
  }
  EXPECT_LT(lineAt(0.8f).alpha, 1.0f);
  EXPECT_NEAR(inside().alpha, 0.5f, 1e-5f);
  EXPECT_NEAR(inside().area, whole.area, 0.1f);

  // The two parts of the line from either end are all of it.
  mover->setDrawnFrom(From::Start);
  const Seen first = lineAt(0.3f);
  mover->setDrawnFrom(From::End);
  const Seen last = lineAt(0.3f);
  EXPECT_NEAR(std::max(first.most, last.most), all.most, 0.1f);
  EXPECT_NEAR(std::min(first.least, last.least), all.least, 0.1f);

  // One with an outline has that drawn, in its colour, and keeps it.
  text->setOutlineWidth(8.0f);
  EXPECT_NEAR(lineAt(0.6f).area, all.area * 2.0f, 40.0f);
  EXPECT_EQ(text->overlays()[0].shape->layout, PhVertexLayout2d::Pos);
  EXPECT_FLOAT_EQ(lineAt(0.8f).alpha, 1.0f);
  EXPECT_GT(lineAt(1.0f).area, all.area);
  EXPECT_FLOAT_EQ(lineAt(0.0f).area, 0.0f);
}

// As if they came from behind the edges of their place.
TEST(PhTextMaskTest, IsSeenOnlyWithinItsPlace) {
  const PhTextLayout layout = laidOut(U"ab cd");
  // As wide as each is, but for a hair at either side, and a gap below.
  std::vector<PhRectf> covers(5, PhRectf(0.05f, 0.0f, 0.4f, 0.8f));
  covers[1] = PhRectf(0.05f, -0.2f, 0.4f, 0.8f);
  covers[2] = PhRectf();
  const auto windows = [&](const std::vector<const Animator *> &animators) {
    std::vector<std::vector<PhVectorTransform>> all;
    for (const auto &letter :
         Animator::arranged({.layout = layout,
                             .align = PhTextAlign::Left,
                             .fontSize = 100.0f,
                             .capHeight = 0.8f,
                             .color = PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                             .covers = covers,
                             .beyond = 2.0f},
                            animators))
      all.push_back(letter.windows);
    return all;
  };
  const auto expectBox = [](const PhVectorTransform &window, float x0, float y0,
                            float x1, float y1) {
    const PhVector2f a = PhVectorTransforms::moved(window, {0.0f, 0.0f});
    const PhVector2f b = PhVectorTransforms::moved(window, {1.0f, 1.0f});
    EXPECT_NEAR(a.x(), x0, 1e-3f);
    EXPECT_NEAR(a.y(), y0, 1e-3f);
    EXPECT_NEAR(b.x(), x1, 1e-3f);
    EXPECT_NEAR(b.y(), y1, 1e-3f);
  };
  Animator letters;
  letters.setSelection(Selection::Range);
  letters.setEnd(0.2f);
  letters.setPosition({0.0f, -30.0f});
  EXPECT_TRUE(windows({&letters})[0].empty());
  letters.setMasked(true);
  auto all = windows({&letters});
  ASSERT_EQ(all[0].size(), 1u);
  expectBox(all[0][0], -2.0f, -22.0f, 52.0f, 82.0f);
  for (size_t i = 1; i < 5; ++i)
    EXPECT_TRUE(all[i].empty()) << "one that does not move is all there: " << i;

  // A word that moves has the places of its letters with it, and its own not.
  Animator words;
  words.setUnit(Unit::Words);
  words.setSelection(Selection::Range);
  words.setEnd(0.5f);
  words.setPosition({10.0f, 5.0f});
  words.setMasked(true);
  all = windows({&words, &letters});
  ASSERT_EQ(all[0].size(), 2u);
  expectBox(all[0][0], 8.0f, -17.0f, 62.0f, 87.0f);
  expectBox(all[0][1], -2.0f, -22.0f, 102.0f, 82.0f);
  ASSERT_EQ(all[1].size(), 1u);
  EXPECT_TRUE(all[3].empty());

  if (findFont().empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhLayer layer("Text");
  auto text = addText(layer, "I");
  auto mover = addAnimator(layer);
  mover->setOverlap(1.0f);
  mover->setMasked(true);
  const PhVector2f size = text->contentSize();
  struct Seen {
    float least = 1e9f, most = -1e9f, area = 0.0f;
  };
  const auto seen = [&](const PhShape2d &shape) {
    Seen all;
    const size_t stride = shape.floatsPerVertex();
    const auto at = [&](size_t i) {
      const float *v = &shape.vertices[shape.indices[i] * stride];
      return PhVector2f(v[0] * size.x(), v[1] * size.y());
    };
    for (size_t i = 0; i + 2 < shape.indices.size(); i += 3) {
      const PhVector2f a(at(i + 1) - at(i)), b(at(i + 2) - at(i));
      all.area += std::abs(a.x() * b.y() - a.y() * b.x()) * 0.5f;
      for (size_t k = i; k < i + 3; ++k) {
        all.least = std::min(all.least, at(k).y());
        all.most = std::max(all.most, at(k).y());
      }
    }
    return all;
  };
  const auto movedBy = [&](float x, float y) {
    mover->setPosition({x, y});
    text->onUpdateContent();
    return seen(*text->shape());
  };
  const Seen rest = movedBy(0.0f, 0.0f);
  const float height = rest.most - rest.least;
  // An I is a bar: half of it is there halfway.
  const Seen half = movedBy(0.0f, -height * 0.5f);
  EXPECT_NEAR(half.area, rest.area * 0.5f, rest.area * 0.01f);
  EXPECT_NEAR(half.least, rest.least, 0.05f);
  EXPECT_NEAR(half.most, rest.most - height * 0.5f, 0.05f);
  const Seen above = movedBy(0.0f, height * 0.25f);
  EXPECT_NEAR(above.area, rest.area * 0.75f, rest.area * 0.01f);
  EXPECT_NEAR(above.most, rest.most, 0.05f);
  EXPECT_FLOAT_EQ(movedBy(0.0f, -height * 1.1f).area, 0.0f);
  EXPECT_FLOAT_EQ(movedBy(size.x() * 1.5f, 0.0f).area, 0.0f);
  mover->setMasked(false);
  EXPECT_NEAR(movedBy(0.0f, -height * 1.1f).area, rest.area, 0.1f);

  // The line around it as well, which is all there once the letter is.
  text->setOutlineWidth(6.0f);
  movedBy(0.0f, 0.0f);
  const Seen line = seen(*text->overlays()[0].shape);
  mover->setMasked(true);
  movedBy(0.0f, 1e-3f);
  EXPECT_NEAR(seen(*text->overlays()[0].shape).area, line.area, 0.5f);
  movedBy(0.0f, -height * 0.5f);
  EXPECT_NEAR(seen(*text->overlays()[0].shape).least, line.least, 0.05f);
  // It is cut off, not closed: about half of it is left.
  EXPECT_LT(seen(*text->overlays()[0].shape).area, line.area * 0.6f);
}

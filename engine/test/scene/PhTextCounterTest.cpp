#include "font/PhFontFace.hpp"
#include "font/PhTextLayout.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "render/PhShape2d.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"
#include "scene/composite/components/PhTextCounterLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// The numbers of a Text that count.
namespace {

using Counter = PhTextCounterLayerComponent;
using Animator = PhTextAnimatorLayerComponent;

std::string fontOf(std::initializer_list<const char *> candidates) {
  for (const char *candidate : candidates)
    if (std::filesystem::exists(candidate))
      return candidate;
  return {};
}

// A text on a layer, in a font this computer has whose digits are as wide as
// each other: a counter makes them so, and what it shows is compared with a
// text that has none.
class PhTextCounterTest : public ::testing::Test {
protected:
  void SetUp() override {
    const std::string path =
        fontOf({"/usr/share/fonts/TTF/DejaVuSans.ttf",
                "/usr/share/fonts/dejavu/DejaVuSans.ttf",
                "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
                "/System/Library/Fonts/Supplemental/Arial.ttf",
                "C:/Windows/Fonts/arial.ttf"});
    if (path.empty())
      GTEST_SKIP() << "no TrueType font available on host";
    font = std::make_shared<PhFileFontResource>();
    font->setSourcePath(path);
    text = add<PhTextLayerComponent>(layer);
    text->setFont(font);
    text->setFontSize(100);
  }
  template <typename T> static T *add(PhLayer &layer) {
    auto made = std::make_shared<T>();
    layer.addComponent(made);
    return made.get();
  }
  // Its letters, from the lower left corner of the layer, in pixels.
  static std::vector<float> seen(PhTextLayerComponent &text,
                                 const PhLayer &layer) {
    text.onUpdateContent();
    std::vector<float> all = text.shape()->vertices;
    for (size_t i = 0; i < all.size(); ++i)
      all[i] *= i % 2 ? layer.size().y() : layer.size().x();
    return all;
  }
  std::vector<float> seen() { return seen(*text, layer); }
  // Those of a text without one that says this.
  std::vector<float> plain(const std::string &words) {
    PhLayer other("Plain");
    auto *made = add<PhTextLayerComponent>(other);
    made->setFont(font);
    made->setFontSize(100);
    made->setText(words);
    made->setAlign(text->align());
    made->setVertical(text->isVertical());
    return seen(*made, other);
  }
  static void expectSame(const std::vector<float> &is,
                         const std::vector<float> &wanted, float right = 0.0f,
                         float up = 0.0f) {
    ASSERT_EQ(is.size(), wanted.size());
    ASSERT_FALSE(is.empty());
    for (size_t i = 0; i < is.size(); ++i)
      ASSERT_NEAR(is[i], wanted[i] + (i % 2 ? up : right), 0.01f) << i;
  }

  std::shared_ptr<PhFileFontResource> font;
  PhLayer layer{"Text"};
  PhTextLayerComponent *text = nullptr;
};

} // namespace

TEST_F(PhTextCounterTest, ShowsWhatIsBetween) {
  text->setText("Sum 1,000 USD");
  const PhVector2f size = layer.size();
  auto *counter = add<Counter>(layer);
  EXPECT_EQ(counter->progress(), 0.0f);
  expectSame(seen(), plain("Sum 0 USD"));
  counter->setProgress(0.25f);
  expectSame(seen(), plain("Sum 250 USD"));
  counter->setFrom(500.0);
  expectSame(seen(), plain("Sum 625 USD"));
  counter->setProgress(1.0f);
  expectSame(seen(), plain("Sum 1,000 USD"));
  EXPECT_EQ(text->text(), "Sum 1,000 USD") << "whatever is shown";

  // The layer has the size for it all along, and the text no other because of
  // that.
  for (const float progress : {0.0f, 0.5f, 1.2f}) {
    counter->setProgress(progress);
    text->onUpdateContent();
    EXPECT_NEAR(layer.size().x(), size.x(), 0.01f);
    EXPECT_NEAR(layer.size().y(), size.y(), 0.01f);
    EXPECT_EQ(text->fontSize(), 100);
  }
  // Only made again when it is another.
  const uint64_t revision = text->shape()->revision;
  text->onUpdateContent();
  EXPECT_EQ(text->shape()->revision, revision);

  counter->setEnabled(false);
  expectSame(seen(), plain("Sum 1,000 USD"));
  counter->setEnabled(true);
  counter->setProgress(0.0f);
  text->setText("Sum 80 USD");
  expectSame(seen(), plain("Sum 500 USD"));
}

// What says how its letters are read is over them wherever they are then, and
// has no number that counts.
TEST_F(PhTextCounterTest, HasRubyThatStays) {
  text->setText("|AB\u300A7\u300B 1,000 |CD\u300Ax\u300B");
  text->setReadsRuby(true);
  const PhVector2f size = layer.size();
  auto *counter = add<Counter>(layer);
  counter->setProgress(0.5f);
  PhLayer other("Plain");
  auto *made = add<PhTextLayerComponent>(other);
  made->setFont(font);
  made->setFontSize(100);
  made->setReadsRuby(true);
  made->setText("|AB\u300A7\u300B 500 |CD\u300Ax\u300B");
  expectSame(seen(), seen(*made, other));
  EXPECT_NEAR(layer.size().y(), size.y(), 0.01f);

  // One over the number itself is not there while that is another, and the
  // lines are where they were.
  counter->setProgress(1.0f);
  text->setText("|1,000\u300Ax\u300B\nA");
  counter->setProgress(0.5f);
  const float high = layer.size().y();
  const std::vector<float> half = seen();
  made->setText("|1,000\u300Ax\u300B\nA");
  EXPECT_NEAR(other.size().y(), high, 0.01f);
  const std::vector<float> whole = seen(*made, other);
  // The A is the last there is.
  ASSERT_GT(half.size(), 12u);
  for (size_t i = 1; i <= 12; ++i)
    EXPECT_NEAR(half[half.size() - i], whole[whole.size() - i], 0.01f);
}

TEST_F(PhTextCounterTest, StaysWhereItIsAligned) {
  text->setText("A 1,000\nB");
  const float whole = layer.size().x();
  auto *counter = add<Counter>(layer);
  counter->setProgress(0.5f);
  for (const auto &[align, part] : {std::pair{PhTextAlign::Left, 0.0f},
                                    std::pair{PhTextAlign::Center, 0.5f},
                                    std::pair{PhTextAlign::Right, 1.0f}}) {
    text->setAlign(align);
    PhLayer other("Plain");
    auto *made = add<PhTextLayerComponent>(other);
    made->setFont(font);
    made->setFontSize(100);
    made->setText("A 500\nB");
    made->setAlign(align);
    const auto wanted = seen(*made, other);
    expectSame(seen(), wanted, (whole - other.size().x()) * part);
  }

  // Lines that go down begin at the top, the first one at the right.
  text->setAlign(PhTextAlign::Left);
  text->setVertical(true);
  text->onUpdateContent();
  PhLayer other("Plain");
  auto *made = add<PhTextLayerComponent>(other);
  made->setFont(font);
  made->setFontSize(100);
  made->setText("A 500\nB");
  made->setVertical(true);
  const auto wanted = seen(*made, other);
  expectSame(seen(), wanted, layer.size().x() - other.size().x(),
             layer.size().y() - other.size().y());
}

TEST_F(PhTextCounterTest, OneOfThemMayCount) {
  text->setText("In 2026: 300 of 500");
  auto *counter = add<Counter>(layer);
  counter->setProgress(0.5f);
  expectSame(seen(), plain("In 1013: 150 of 250"));
  counter->setNumber(2);
  expectSame(seen(), plain("In 2026: 150 of 500"));
  EXPECT_EQ(counter->status().message, "To 300.");
  counter->setNumber(4);
  expectSame(seen(), plain("In 2026: 300 of 500"));
  EXPECT_EQ(counter->status().message, "The Text has only 3 numbers.");
  text->setText("None");
  expectSame(seen(), plain("None"));
  EXPECT_NE(counter->status().message.find("Write the number"),
            std::string::npos);
  counter->setNumber(-3);
  EXPECT_EQ(counter->number(), 0);
}

// It is another one than was laid out for the text, letter by letter.
TEST_F(PhTextCounterTest, CountsWhileItsLettersMove) {
  text->setText("1,000 USD");
  auto *counter = add<Counter>(layer);
  auto *animator = add<Animator>(layer);
  animator->setProgress(1.0f);
  counter->setProgress(0.5f);
  expectSame(seen(), plain("500 USD"));
  // The box, and each of its characters.
  EXPECT_EQ(text->shownParts().size(), 8u);
  animator->setPosition({0.0f, 30.0f});
  animator->setProgress(0.0f);
  expectSame(seen(), plain("500 USD"), 0.0f, 30.0f);
}

TEST_F(PhTextCounterTest, PhrasesGoWithTheTextAsWritten) {
  const std::u32string written = U"売上は1,250,000円に到達";
  Counter counter;
  counter.setProgress(0.0f);
  const Counter::Counted counted = counter.counted(written);
  EXPECT_EQ(counted.text, U"売上は0円に到達");
  const std::vector<uint32_t> starts{1, 3, 6, 12, 14};
  EXPECT_EQ(counted.moved(starts), (std::vector<uint32_t>{1, 3, 4, 6}));
  counter.setFrom(1e12);
  EXPECT_EQ(counter.counted(U"5と7円").moved(std::vector<uint32_t>{1, 2, 3}),
            (std::vector<uint32_t>{17, 18, 35}));
}

// With a font whose digits are not as wide as each other.
TEST_F(PhTextCounterTest, DigitsMayBeAsWideAsEachOther) {
  PhFontFace face;
  const auto narrowest = [&] {
    float least = 10.0f, most = 0.0f;
    for (char32_t c = U'0'; c <= U'9'; ++c) {
      least = std::min(least, face.glyphMetrics(c).advance);
      most = std::max(most, face.glyphMetrics(c).advance);
    }
    return std::pair{least, most};
  };
  std::string path;
  for (const char *each :
       {"C:/Windows/Fonts/segoeprb.ttf", "C:/Windows/Fonts/Inkfree.ttf",
        "C:/Windows/Fonts/Gabriola.ttf", "C:/Windows/Fonts/comic.ttf",
        "C:/Windows/Fonts/corbel.ttf", "C:/Windows/Fonts/candara.ttf",
        "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Comic Sans MS.ttf",
        "/System/Library/Fonts/Supplemental/Trebuchet MS.ttf"})
    if (path.empty() && std::filesystem::exists(each) && face.open(each) &&
        narrowest().second > narrowest().first * 1.02f)
      path = each;
  if (path.empty())
    GTEST_SKIP() << "no such font available on host";
  const auto width = [&](const char *words, bool even, bool down = false) {
    PhTextSettings settings;
    settings.evenDigits = even;
    settings.isVertical = down;
    const PhTextLayout layout = phLayoutText(face, words, settings);
    return down ? layout.height : layout.width;
  };
  const float most = narrowest().second;
  for (const bool down : {false, true})
    for (const char *words : {"1111", "1234", "9786", "0000"})
      EXPECT_NEAR(width(words, true, down), most * 4.0f, 1e-4f) << words;
  EXPECT_FLOAT_EQ(width("Word", true), width("Word", false));

  auto other = std::make_shared<PhFileFontResource>();
  other->setSourcePath(path);
  text->setFont(other);
  text->setText("1111");
  const float narrow = layer.size().x();
  auto *counter = add<Counter>(layer);
  counter->setProgress(1.0f);
  text->onUpdateContent();
  EXPECT_NEAR(layer.size().x(), most * 400.0f, 0.05f) << "then as well";
  counter->setEvenDigits(false);
  text->onUpdateContent();
  EXPECT_NEAR(layer.size().x(), narrow, 0.05f);
}

TEST_F(PhTextCounterTest, IsKeptInAFileAndIsForAText) {
  auto *type = PhTypeRegistry::findType("TextCounterLayerComponent");
  ASSERT_NE(type, nullptr);
  PhLayer bare("Bare");
  EXPECT_EQ(phComponentMissingRequirement(type, phPresentComponentTypes(bare)),
            "TextLayerComponent");
  auto *counter = add<Counter>(layer);
  counter->setFrom(-12.5);
  counter->setProgress(0.25f);
  counter->setNumber(2);
  counter->setEvenDigits(false);
  counter->setFrom(std::numeric_limits<double>::infinity());
  counter->setProgress(std::numeric_limits<float>::quiet_NaN());
  const auto node = PhSceneNodeArchive::instantiateNode(
      PhSceneNodeArchive::saveNode(layer, PhSceneNodeArchive::resolver()),
      [] { return std::make_unique<PhLayer>(); });
  ASSERT_NE(node, nullptr);
  const auto *read =
      static_cast<const PhLayer &>(*node).getComponent<Counter>();
  ASSERT_NE(read, nullptr);
  EXPECT_DOUBLE_EQ(read->from(), -12.5);
  EXPECT_FLOAT_EQ(read->progress(), 0.25f);
  EXPECT_EQ(read->number(), 2);
  EXPECT_FALSE(read->evenDigits());
}

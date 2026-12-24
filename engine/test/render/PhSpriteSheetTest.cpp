#include <render/PhSpriteFrames.hpp>
#include <render/PhSpriteSheet.hpp>

#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

PhSpriteSheet sheet(int columns, int rows, float frameRate = 10.0f) {
  PhSpriteSheet sheet;
  sheet.setColumns(columns);
  sheet.setRows(rows);
  sheet.setFrameRate(frameRate);
  return sheet;
}

// What is seen at the start and after each of so many steps of time.
std::vector<int> played(PhSpriteSheet &sheet, int steps, double step = 0.1) {
  std::vector<int> seen = {sheet.currentFrame()};
  for (int i = 0; i < steps; ++i) {
    sheet.pass(step);
    seen.push_back(sheet.currentFrame());
  }
  return seen;
}

} // namespace

TEST(PhSpriteSheet, APictureThatIsNoSheetIsShownWhole) {
  PhSpriteSheet sheet;
  EXPECT_EQ(sheet.source(), PhRectf(0.0f, 0.0f, 1.0f, 1.0f));
  sheet.setFrameRate(30.0f);
  sheet.setFrame(7);
  sheet.play();
  for (const PhSpritePlayMode mode :
       {PhSpritePlayMode::Loop, PhSpritePlayMode::Once,
        PhSpritePlayMode::BackAndForth}) {
    sheet.setPlayMode(mode);
    sheet.pass(0.7);
    EXPECT_EQ(sheet.source(), PhRectf(0.0f, 0.0f, 1.0f, 1.0f));
  }
}

TEST(PhSpriteSheet, PartsAreCountedAlongTheRowsFromTheTopLeft) {
  PhSpriteSheet four = sheet(4, 2);
  four.setFrame(3);
  EXPECT_EQ(four.source(), PhRectf(0.75f, 0.0f, 0.25f, 0.5f));
  four.setFrame(4);
  EXPECT_EQ(four.source(), PhRectf(0.0f, 0.5f, 0.25f, 0.5f));
  four.setFrame(8 + 5); // on and on, as a counter goes
  EXPECT_EQ(four.source(), PhRectf(0.25f, 0.5f, 0.25f, 0.5f));
}

TEST(PhSpriteSheet, LoopsBegunAgainAndAgain) {
  PhSpriteSheet three = sheet(3, 1);
  three.play();
  EXPECT_EQ(played(three, 7), (std::vector<int>{0, 1, 2, 0, 1, 2, 0, 1}));
}

TEST(PhSpriteSheet, OneOfSeveralAnimationsIsPlayed) {
  // The second row of three, of which only three places are used.
  PhSpriteSheet rows = sheet(4, 3);
  rows.setFrame(4);
  rows.setFrameCount(3);
  rows.play();
  EXPECT_EQ(played(rows, 4), (std::vector<int>{4, 5, 6, 4, 5}));
  // No further than the sheet goes.
  rows.stop();
  rows.setFrame(10);
  rows.setFrameCount(9);
  rows.play();
  EXPECT_EQ(played(rows, 3), (std::vector<int>{10, 11, 10, 11}));
}

TEST(PhSpriteSheet, OnceStaysOnTheLastAndCanBePlayedAgain) {
  PhSpriteSheet three = sheet(3, 1);
  three.setPlayMode(PhSpritePlayMode::Once);
  three.play();
  EXPECT_EQ(played(three, 5), (std::vector<int>{0, 1, 2, 2, 2, 2}));
  EXPECT_FALSE(three.isPlaying());
  three.play();
  EXPECT_EQ(played(three, 1), (std::vector<int>{0, 1}));
  // In the middle it goes on from there.
  three.pause();
  EXPECT_EQ(played(three, 2), (std::vector<int>{1, 1, 1}));
  three.play();
  EXPECT_EQ(played(three, 1), (std::vector<int>{1, 2}));
  three.stop();
  EXPECT_EQ(three.currentFrame(), 0);
}

TEST(PhSpriteSheet, BackAndForthShowsTheEndsOnce) {
  PhSpriteSheet four = sheet(4, 1);
  four.setPlayMode(PhSpritePlayMode::BackAndForth);
  four.play();
  EXPECT_EQ(played(four, 8), (std::vector<int>{0, 1, 2, 3, 2, 1, 0, 1, 2}));
}

TEST(PhSpriteSheet, ManySmallStepsAreAsOneLargeOne) {
  for (const PhSpritePlayMode mode :
       {PhSpritePlayMode::Loop, PhSpritePlayMode::BackAndForth}) {
    PhSpriteSheet steps = sheet(5, 1, 12.0f), leap = steps;
    steps.setPlayMode(mode);
    leap.setPlayMode(mode);
    steps.play();
    leap.play();
    for (int second = 1; second <= 20; ++second) {
      for (int i = 0; i < 60; ++i)
        steps.pass(1.0 / 60.0);
      leap.pass(1.0);
      EXPECT_EQ(steps.currentFrame(), leap.currentFrame()) << second;
    }
  }
}

TEST(PhSpriteSheet, WhatMakesNoSenseIsHeldToWhatDoes) {
  PhSpriteSheet sheet;
  EXPECT_FALSE(sheet.setColumns(0));
  EXPECT_FALSE(sheet.setRows(-3));
  EXPECT_FALSE(sheet.setFrame(-1));
  EXPECT_FALSE(sheet.setFrameRate(std::numeric_limits<float>::quiet_NaN()));
  EXPECT_TRUE(sheet.setColumns(std::numeric_limits<int>::max()));
  EXPECT_TRUE(sheet.setRows(std::numeric_limits<int>::max()));
  EXPECT_TRUE(sheet.setFrame(std::numeric_limits<int>::max()));
  EXPECT_TRUE(sheet.setFrameRate(1e9f));
  sheet.play();
  sheet.pass(1e6);
  sheet.pass(-1.0);
  sheet.pass(std::numeric_limits<double>::quiet_NaN());
  const PhRectf source = sheet.source();
  EXPECT_GE(source.x(), 0.0f);
  EXPECT_LE(source.x() + source.width(), 1.0001f);
  EXPECT_GE(source.y(), 0.0f);
  EXPECT_LE(source.y() + source.height(), 1.0001f);
  // Fewer parts than it was at.
  sheet.setColumns(2);
  sheet.setRows(1);
  EXPECT_LT(sheet.currentFrame(), 2);
}

TEST(PhSpriteSheet, WhatIsAroundThePartsIsLeftOut) {
  // Two and two of 16 pixels, 2 from the edges and 4 from one another.
  PhSpriteSheet four = sheet(2, 2);
  EXPECT_TRUE(four.setMargin(2));
  EXPECT_TRUE(four.setSpacing(4));
  const PhVector2i picture(40, 40);
  EXPECT_EQ(four.source(picture), PhRectf(0.05f, 0.05f, 0.4f, 0.4f));
  four.setFrame(3);
  EXPECT_EQ(four.source(picture), PhRectf(0.55f, 0.55f, 0.4f, 0.4f));
  EXPECT_EQ(four.whole(picture), four.source(picture));
  // Without its size, and where nothing would be left.
  EXPECT_EQ(four.source(), PhRectf(0.5f, 0.5f, 0.5f, 0.5f));
  EXPECT_EQ(four.source({8, 8}), PhRectf(0.5f, 0.5f, 0.5f, 0.5f));
  four.setMargin(-1);
  EXPECT_EQ(four.margin(), 0);
}

// ── What a file says of a sheet ──────────────────────────────────────────────

namespace {

// Three pictures of 32 pixels, the second with its empty edges trimmed off.
constexpr const char *kAseprite = R"({ "frames": [
   { "filename": "hero 0.aseprite",
     "frame": { "x": 0, "y": 0, "w": 32, "h": 32 },
     "rotated": false, "trimmed": false,
     "spriteSourceSize": { "x": 0, "y": 0, "w": 32, "h": 32 },
     "sourceSize": { "w": 32, "h": 32 }, "duration": 100 },
   { "filename": "hero 1.aseprite",
     "frame": { "x": 32, "y": 0, "w": 16, "h": 8 },
     "rotated": false, "trimmed": true,
     "spriteSourceSize": { "x": 8, "y": 4, "w": 16, "h": 8 },
     "sourceSize": { "w": 32, "h": 32 }, "duration": 300 },
   { "filename": "hero 2.aseprite",
     "frame": { "x": 48, "y": 0, "w": 32, "h": 32 },
     "rotated": false, "trimmed": false,
     "spriteSourceSize": { "x": 0, "y": 0, "w": 32, "h": 32 },
     "sourceSize": { "w": 32, "h": 32 }, "duration": 50 }],
 "meta": { "app": "https://www.aseprite.org/", "image": "hero.png",
  "format": "RGBA8888", "size": { "w": 80, "h": 40 }, "scale": "1",
  "frameTags": [
   { "name": "walk", "from": 0, "to": 2, "direction": "pingpong" },
   { "name": "back", "from": 1, "to": 2, "direction": "reverse" },
   { "name": "gone", "from": 7, "to": 9, "direction": "forward" }]}})";

std::shared_ptr<const PhSpriteFrames> framesOf(const std::string &json) {
  std::string error;
  auto read = PhSpriteFrames::read(json, error);
  EXPECT_TRUE(read) << error;
  return std::make_shared<const PhSpriteFrames>(
      read.value_or(PhSpriteFrames{}));
}

std::string errorOf(const std::string &json) {
  std::string error;
  EXPECT_FALSE(PhSpriteFrames::read(json, error));
  return error;
}

} // namespace

TEST(PhSpriteFrames, ReadsWhatAsepriteWrites) {
  const auto file = framesOf(kAseprite);
  ASSERT_EQ(file->frames.size(), 3u);
  EXPECT_EQ(file->frames[1].part, PhRectf(32.0f, 0.0f, 16.0f, 8.0f));
  EXPECT_EQ(file->frames[1].whole, PhRectf(24.0f, -4.0f, 32.0f, 32.0f));
  EXPECT_DOUBLE_EQ(file->frames[1].seconds, 0.3);
  EXPECT_FLOAT_EQ(file->size.x(), 80.0f);
  ASSERT_EQ(file->animations.size(), 2u) << "and none without a picture";
  EXPECT_EQ(file->findAnimation("walk")->frames,
            (std::vector<int>{0, 1, 2, 1}));
  EXPECT_EQ(file->findAnimation("back")->frames, (std::vector<int>{2, 1}));
  EXPECT_EQ(file->findAnimation("run"), nullptr);
}

TEST(PhSpriteFrames, ReadsWhatTexturePackerWrites) {
  const std::string frames = R"("frames": {
    "run_10.png": {"frame": {"x":20,"y":0,"w":10,"h":10}, "rotated": false},
    "run_9.png": {"frame": {"x":10,"y":0,"w":10,"h":10}, "rotated": false},
    "stand/1.png": {"frame": {"x":0,"y":0,"w":10,"h":10}, "rotated": false},
    "run_08.png": {"frame": {"x":0,"y":0,"w":10,"h":10}, "rotated": false},
    "logo.png": {"frame": {"x":0,"y":10,"w":10,"h":10}, "rotated": false}})";
  // By the numbers at the end of the names, whatever their order.
  const auto named = framesOf("{" + frames + "}");
  ASSERT_EQ(named->frames.size(), 5u);
  ASSERT_EQ(named->animations.size(), 1u);
  EXPECT_EQ(named->animations[0].name, "run");
  EXPECT_EQ(named->animations[0].frames, (std::vector<int>{3, 1, 0}));
  // As PixiJS is told.
  const auto listed =
      framesOf("{" + frames +
               R"(, "animations": {"go": ["run_9.png", "logo.png", "none"]}})");
  ASSERT_EQ(listed->animations.size(), 1u);
  EXPECT_EQ(listed->animations[0].frames, (std::vector<int>{1, 4}));
}

TEST(PhSpriteFrames, SaysWhyThereIsNone) {
  EXPECT_FALSE(errorOf("{\"frames\": [").empty());
  EXPECT_NE(errorOf("{\"layers\": []}").find("Aseprite"), std::string::npos);
  EXPECT_NE(errorOf(R"({"frames": {"a.png": {"frame":
              {"x":0,"y":0,"w":1,"h":1}, "rotated": true}}})")
                .find("rotation"),
            std::string::npos);
  EXPECT_TRUE(PhSpriteFrames::isOne(kAseprite));
  EXPECT_FALSE(PhSpriteFrames::isOne("{\"frames\": 12, \"frame\": {}}"));
  EXPECT_FALSE(PhSpriteFrames::isOne("{\"v\": \"5.5\", \"layers\": []}"));
}

TEST(PhSpriteSheet, AFileSaysWhereAndForHowLong) {
  PhSpriteSheet hero = sheet(4, 4, 0.0f);
  hero.setFrames(framesOf(kAseprite), "walk");
  EXPECT_EQ(hero.source(), PhRectf(0.0f, 0.0f, 0.4f, 0.8f));
  hero.play();
  // 100, 300, 50 and 300 milliseconds, and again.
  EXPECT_EQ(played(hero, 8), (std::vector<int>{0, 1, 1, 1, 2, 3, 3, 3, 0}));
  hero.stop();
  hero.play();
  hero.pass(0.75 * 1000 + 0.2);
  EXPECT_EQ(hero.currentFrame(), 1);
  EXPECT_EQ(hero.source(), PhRectf(0.4f, 0.0f, 0.2f, 0.2f));
  EXPECT_EQ(hero.whole(), PhRectf(0.3f, -0.1f, 0.4f, 0.8f));

  // A rate is every picture's.
  hero.stop();
  hero.setFrameRate(10.0f);
  hero.play();
  EXPECT_EQ(played(hero, 4), (std::vector<int>{0, 1, 2, 3, 0}));

  // Once, it stays on the last.
  hero.setFrameRate(0.0f);
  hero.setPlayMode(PhSpritePlayMode::Once);
  hero.setFrames(framesOf(kAseprite), "back");
  EXPECT_EQ(hero.currentFrame(), 0) << "another begins at its beginning";
  hero.pass(0.06);
  EXPECT_EQ(hero.currentFrame(), 1);
  EXPECT_TRUE(hero.isPlaying());
  hero.pass(100.0);
  EXPECT_EQ(hero.currentFrame(), 1);
  EXPECT_FALSE(hero.isPlaying());
}

TEST(PhSpriteSheet, AFileWithNothingInItShowsNothing) {
  PhSpriteSheet none = sheet(2, 1);
  none.setFrames(std::make_shared<const PhSpriteFrames>(), "walk");
  none.setFrame(5);
  none.play();
  none.pass(1.0);
  EXPECT_TRUE(none.source({64, 64}).isEmpty());
  EXPECT_TRUE(none.whole({64, 64}).isEmpty());
  none.setFrames(nullptr, "walk");
  EXPECT_EQ(none.source().width(), 0.5f);

  // One that does not have the animation plays all there are.
  none.setFrame(0);
  none.setFrames(framesOf(kAseprite), "fly");
  none.setFrame(2);
  EXPECT_EQ(none.source(), PhRectf(0.6f, 0.0f, 0.4f, 0.8f));
}

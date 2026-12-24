#include <render/PhSpriteSheet.hpp>

#include <cmath>
#include <limits>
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

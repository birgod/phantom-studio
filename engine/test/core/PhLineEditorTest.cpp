#include <core/PhLineEditor.hpp>

#include <string>

#include <gtest/gtest.h>

using Move = PhLineEditor::Move;

TEST(PhLineEditor, WhatIsTypedGoesWhereTheCaretIs) {
  PhLineEditor line;
  line.insert("ac");
  line.move(Move::Left);
  line.insert("b");
  EXPECT_EQ(line.text(), "abc");
  line.move(Move::End);
  line.insert("舞台");
  EXPECT_EQ(line.text(), "abc舞台");
  EXPECT_EQ(line.shownCaret(), 5u) << "counted in characters, not bytes";
  line.erase(Move::Left);
  EXPECT_EQ(line.text(), "abc舞");
  line.move(Move::Start);
  line.erase(Move::Right);
  EXPECT_EQ(line.text(), "bc舞");
  line.erase(Move::Left);
  EXPECT_EQ(line.text(), "bc舞") << "there is nothing before it";
}

TEST(PhLineEditor, WhatIsSelectedIsReplaced) {
  PhLineEditor line;
  line.setText("one two three");
  line.move(Move::WordLeft, true);
  EXPECT_EQ(line.selected(), "three");
  line.insert("four");
  EXPECT_EQ(line.text(), "one two four");
  line.move(Move::Start);
  line.move(Move::WordRight, true);
  EXPECT_EQ(line.selected(), "one ");
  line.erase(Move::Left);
  EXPECT_EQ(line.text(), "two four");
  line.selectAll();
  line.erase(Move::Right);
  EXPECT_EQ(line.text(), "");
}

// Without Shift, an arrow leaves the selection by the side it points to.
TEST(PhLineEditor, AnArrowLeavesASelectionByItsSide) {
  PhLineEditor line;
  line.setText("abcd");
  line.moveTo(1);
  line.moveTo(3, true);
  line.move(Move::Left);
  EXPECT_EQ(line.shownCaret(), 1u);
  EXPECT_TRUE(line.shownSelection().empty());
  line.moveTo(3, true);
  line.move(Move::Right);
  EXPECT_EQ(line.shownCaret(), 3u);
}

// What the input method shows is in its place, and in the text only once it is
// settled.
TEST(PhLineEditor, AnInputMethodComposesAtTheCaret) {
  PhLineEditor line;
  line.setText("本日演");
  line.move(Move::Left);
  line.compose("こう", 1);
  EXPECT_TRUE(line.isComposing());
  EXPECT_EQ(line.shown(), "本日こう演");
  EXPECT_EQ(line.text(), "本日演");
  EXPECT_EQ(line.shownCaret(), 3u);
  EXPECT_EQ(line.shownComposition().from, 2u);
  EXPECT_EQ(line.shownComposition().to, 4u);
  line.compose("公");
  EXPECT_EQ(line.shownCaret(), 3u) << "the end of it when none is told";
  line.insert("公");
  EXPECT_FALSE(line.isComposing());
  EXPECT_EQ(line.text(), "本日公演");

  // Given up: what was there stays.
  line.compose("か");
  line.compose("");
  EXPECT_FALSE(line.isComposing());
  EXPECT_EQ(line.shown(), "本日公演");

  // It begins in place of what is selected.
  line.selectAll();
  line.compose("よる");
  EXPECT_EQ(line.shown(), "よる");
}

TEST(PhLineEditor, TheCaretStaysOutOfWhatIsSeenAsOne) {
  PhLineEditor line;
  // か with its voicing apart, e with an accent, a family joined to one emoji.
  line.setText("\u304B\u3099e\u0301\U0001F468\u200D\U0001F469x");
  line.move(Move::Left);
  EXPECT_EQ(line.shownCaret(), 7u);
  line.move(Move::Left);
  EXPECT_EQ(line.shownCaret(), 4u);
  line.moveTo(3);
  EXPECT_EQ(line.shownCaret(), 2u);
  line.erase(Move::Left);
  EXPECT_EQ(line.text(), "e\u0301\U0001F468\u200D\U0001F469x");
  line.move(Move::Right);
  line.erase(Move::Right);
  EXPECT_EQ(line.text(), "e\u0301x");
}

TEST(PhLineEditor, APasteBecomesOneLine) {
  PhLineEditor line;
  line.insert("one\r\ntwo\tthree\x07");
  EXPECT_EQ(line.text(), "one two three");
}

// What the Cue Grid panel does to a layout, on a layout and nothing else.

#include "cuegrid/PhCueGridEdits.hpp"

#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

PhCueCell named(const std::string &name) {
  PhCueCell cell;
  cell.kind = PhCueCellKind::Play;
  cell.name = name;
  return cell;
}

// Two tracks and three rows, each cell called after its place.
PhCueLayout layout() {
  PhCueLayout made;
  made.tracks = {{"Movie", {}}, {"Sound", {}}};
  for (const char *name : {"Intro", "Verse", "End"}) {
    PhCueRow row;
    row.name = name;
    row.cells = {named(row.name + " movie"), named(row.name + " sound")};
    made.rows.push_back(row);
  }
  return made;
}

std::vector<std::string> cellNames(const PhCueLayout &layout, size_t row) {
  std::vector<std::string> names;
  for (const PhCueCell &cell : layout.rows[row].cells)
    names.push_back(cell.name);
  return names;
}
using Names = std::vector<std::string>;

} // namespace

TEST(PhCueGridEditsTest, ATrackIsAddedWithAnEmptyCellInEachRow) {
  PhCueLayout made = layout();
  EXPECT_EQ(PhCueGridEdits::addTrack(made, 1), 1);
  EXPECT_EQ(made.tracks[1].name, "Track 3");
  EXPECT_EQ(cellNames(made, 0), (Names{"Intro movie", "", "Intro sound"}));
  EXPECT_TRUE(made.rows[2].cells[1].isEmpty());
  EXPECT_EQ(PhCueGridEdits::addTrack(made), 3);
  EXPECT_EQ(made.tracks[3].name, "Track 4");
}

TEST(PhCueGridEditsTest, WhatIsAddedHasANameOfItsOwn) {
  PhCueLayout made;
  EXPECT_EQ(PhCueGridEdits::addRow(made), 0);
  EXPECT_EQ(PhCueGridEdits::addRow(made), 1);
  EXPECT_TRUE(PhCueGridEdits::removeRow(made, 0));
  EXPECT_EQ(PhCueGridEdits::addRow(made), 1);
  EXPECT_EQ(made.rows[0].name, "Row 2");
  EXPECT_EQ(made.rows[1].name, "Row 3");
}

TEST(PhCueGridEditsTest, ARowIsDuplicatedBelowItself) {
  PhCueLayout made = layout();
  EXPECT_EQ(PhCueGridEdits::duplicateRow(made, 0), 1);
  ASSERT_EQ(made.rows.size(), 4u);
  EXPECT_EQ(made.rows[1].name, "Intro 2");
  EXPECT_EQ(cellNames(made, 1), cellNames(made, 0));
  EXPECT_EQ(PhCueGridEdits::duplicateRow(made, 9), -1);
}

TEST(PhCueGridEditsTest, TheCellsGoWithTheirTrack) {
  PhCueLayout made = layout();
  EXPECT_TRUE(PhCueGridEdits::moveTrack(made, 0, 1));
  EXPECT_EQ(made.tracks[0].name, "Sound");
  EXPECT_EQ(cellNames(made, 1), (Names{"Verse sound", "Verse movie"}));
  EXPECT_FALSE(PhCueGridEdits::moveTrack(made, 0, 2));
  EXPECT_TRUE(PhCueGridEdits::removeTrack(made, 0));
  EXPECT_EQ(cellNames(made, 1), (Names{"Verse movie"}));
}

TEST(PhCueGridEditsTest, ARowIsMovedUpAndDown) {
  PhCueLayout made = layout();
  EXPECT_TRUE(PhCueGridEdits::moveRow(made, 0, 2));
  EXPECT_EQ(made.rows[0].name, "Verse");
  EXPECT_EQ(made.rows[2].name, "Intro");
  EXPECT_TRUE(PhCueGridEdits::moveRow(made, 2, 0));
  EXPECT_EQ(made, layout());
  EXPECT_FALSE(PhCueGridEdits::moveRow(made, 1, 1));
}

TEST(PhCueGridEditsTest, WhatFollowsARowByNameFollowsItUnderItsNewOne) {
  PhCueLayout made = layout();
  made.rows[0].next = {"4 bars", "Verse:3, any, Verse 2"};
  made.rows[2].cells[1].next = {"", "Verse"};
  EXPECT_TRUE(PhCueGridEdits::renameRow(made, 1, "Chorus"));
  EXPECT_EQ(made.rows[0].next.then, "Chorus:3, any, Verse 2");
  EXPECT_EQ(made.rows[2].cells[1].next.then, "Chorus");
  EXPECT_FALSE(PhCueGridEdits::renameRow(made, 1, "Chorus"));
}

TEST(PhCueGridEditsTest, ARowCalledAsAWordIsNotWhatTheWordMeans) {
  PhCueLayout made = layout();
  made.rows[1].name = "next";
  made.rows[0].next.then = "next";
  EXPECT_TRUE(PhCueGridEdits::renameRow(made, 1, "Verse"));
  EXPECT_EQ(made.rows[0].next.then, "next");
}

TEST(PhCueGridEditsTest, ACellChangesPlacesWithAnotherOrIsCopiedOverIt) {
  PhCueLayout made = layout();
  EXPECT_TRUE(PhCueGridEdits::moveCell(made, 0, 0, 1, 2, false));
  EXPECT_EQ(made.rows[0].cells[0].name, "End sound");
  EXPECT_EQ(made.rows[2].cells[1].name, "Intro movie");
  EXPECT_TRUE(PhCueGridEdits::moveCell(made, 1, 2, 0, 1, true));
  EXPECT_EQ(made.rows[1].cells[0].name, "Intro movie");
  EXPECT_EQ(made.rows[2].cells[1].name, "Intro movie");
  EXPECT_FALSE(PhCueGridEdits::moveCell(made, 0, 0, 5, 0, false));
}

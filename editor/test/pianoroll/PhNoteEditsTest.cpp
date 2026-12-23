#include "pianoroll/PhNoteEdits.hpp"

#include <audio/PhNoteClip.hpp>

#include <gtest/gtest.h>

using PhNoteEdits::Notes;

namespace {

// Three notes a quarter apart: C, E and G.
PhNoteClip chordClip() {
  PhNoteClip clip;
  clip.trackNames = {"Keys"};
  clip.notes = {{0.0, 1.0, 60, 0.5f, 3, 0},
                {1.0, 1.0, 64, 0.5f, 3, 0},
                {2.0, 1.0, 67, 0.5f, 3, 0}};
  clip.length = 4.0;
  return clip;
}

std::vector<int> numbers(const PhNoteClip &clip) {
  std::vector<int> found;
  for (const auto &note : clip.notes)
    found.push_back(note.number);
  return found;
}

} // namespace

TEST(PhNoteEditsTest, ANewNoteIsPutInOrderOnTheChannelOfItsTrack) {
  PhNoteClip clip = chordClip();
  EXPECT_EQ(PhNoteEdits::add(clip, 0, 0.5, 0.25, 62, 0.8), Notes{1});
  EXPECT_EQ(numbers(clip), (std::vector<int>{60, 62, 64, 67}));
  EXPECT_EQ(clip.notes[1].channel, 3);
  EXPECT_EQ(clip.length, 4.0);
  // Past the end it is longer; in a track there is not yet, there is one.
  EXPECT_EQ(PhNoteEdits::add(clip, 1, 5.0, 0.5, 200, 7.0), Notes{4});
  EXPECT_EQ(clip.wholeBars(), 8.0);
  EXPECT_EQ(clip.trackNames.size(), 2u);
  EXPECT_EQ(clip.notes[4].number, 127);
  EXPECT_EQ(clip.notes[4].velocity, 1.0f);
  EXPECT_EQ(clip.notes[4].channel, 1);

  PhNoteClip blank;
  PhNoteEdits::add(blank, 0, 0.0, 0.0, 60, 0.0);
  EXPECT_EQ(blank.wholeBars(), 4.0);
  EXPECT_GT(blank.notes[0].length, 0.0);
  EXPECT_GT(blank.notes[0].velocity, 0.0f);
}

TEST(PhNoteEditsTest, WhatIsMovedStaysTogetherAndIsStillMeant) {
  PhNoteClip clip = chordClip();
  Notes notes{0, 1};
  EXPECT_TRUE(PhNoteEdits::move(clip, notes, 1.5, 0));
  EXPECT_EQ(numbers(clip), (std::vector<int>{60, 67, 64}));
  EXPECT_EQ(notes, (Notes{0, 2}));
  // The first of them reaches the start, and there all stop.
  EXPECT_TRUE(PhNoteEdits::move(clip, notes, -9.0, 0));
  EXPECT_EQ(notes, (Notes{0, 1}));
  EXPECT_EQ(clip.notes[0].quarter, 0.0);
  EXPECT_EQ(clip.notes[1].quarter, 1.0);
  EXPECT_FALSE(PhNoteEdits::move(clip, notes, -1.0, 0));
  // Up to where the highest can go.
  EXPECT_TRUE(PhNoteEdits::move(clip, notes, 0.0, 100));
  EXPECT_EQ(clip.notes[0].number, 123);
  EXPECT_EQ(clip.notes[1].number, 127);
  Notes gone{-1, 99};
  EXPECT_FALSE(PhNoteEdits::move(clip, gone, 1.0, 1));
  EXPECT_TRUE(gone.empty());
}

TEST(PhNoteEditsTest, LengthsAndVelocitiesStayWithinWhatANoteCanHave) {
  PhNoteClip clip = chordClip();
  EXPECT_TRUE(PhNoteEdits::stretch(clip, {0, 1}, 0.5));
  EXPECT_EQ(clip.notes[1].length, 1.5);
  EXPECT_EQ(clip.notes[2].length, 1.0);
  EXPECT_TRUE(PhNoteEdits::stretch(clip, {0}, -5.0));
  EXPECT_EQ(clip.notes[0].length, PhNoteEdits::kShortest);
  EXPECT_FALSE(PhNoteEdits::stretch(clip, {0}, -5.0));
  EXPECT_TRUE(PhNoteEdits::changeVelocity(clip, {0, 1}, -3.0));
  EXPECT_GT(clip.notes[0].velocity, 0.0f);
  EXPECT_TRUE(PhNoteEdits::changeVelocity(clip, {0}, 3.0));
  EXPECT_EQ(clip.notes[0].velocity, 1.0f);
  EXPECT_FALSE(PhNoteEdits::changeVelocity(clip, {}, 0.1));
}

TEST(PhNoteEditsTest, CopiesComeRightAfter) {
  PhNoteClip clip = chordClip();
  clip.notes[1].length = 0.9;
  Notes notes{0, 1};
  EXPECT_TRUE(PhNoteEdits::duplicate(clip, notes, 0.25));
  ASSERT_EQ(clip.notes.size(), 5u);
  EXPECT_EQ(notes, (Notes{3, 4}));
  EXPECT_EQ(clip.notes[3].quarter, 2.0);
  EXPECT_EQ(clip.notes[4].quarter, 3.0);
  EXPECT_EQ(clip.notes[4].number, 64);
  // Of these again, which goes on past the end.
  EXPECT_TRUE(PhNoteEdits::duplicate(clip, notes, 0.25));
  EXPECT_EQ(clip.notes[static_cast<size_t>(notes[0])].quarter, 4.0);
  EXPECT_EQ(clip.wholeBars(), 8.0);
  EXPECT_TRUE(PhNoteEdits::remove(clip, notes));
  EXPECT_TRUE(notes.empty());
  EXPECT_EQ(clip.notes.size(), 5u);
  EXPECT_FALSE(PhNoteEdits::remove(clip, notes));
}

TEST(PhNoteEditsTest, QuantizedNotesBeginOnTheGrid) {
  PhNoteClip clip = chordClip();
  clip.notes[0].quarter = 0.1;
  clip.notes[1].quarter = 0.9;
  Notes notes{0, 1, 2};
  EXPECT_TRUE(PhNoteEdits::quantize(clip, notes, 0.25));
  EXPECT_EQ(clip.notes[0].quarter, 0.0);
  EXPECT_EQ(clip.notes[1].quarter, 1.0);
  EXPECT_FALSE(PhNoteEdits::quantize(clip, notes, 0.25));
  EXPECT_FALSE(PhNoteEdits::quantize(clip, notes, 0.0));
}

TEST(PhNoteEditsTest, WhatIsOfTheWholeClip) {
  PhNoteClip clip = chordClip();
  EXPECT_FALSE(PhNoteEdits::setTempo(clip, 120.0)); // as without one
  EXPECT_TRUE(PhNoteEdits::setTempo(clip, 90.0));
  EXPECT_EQ(clip.tempoAt(0.0), 90.0);
  EXPECT_TRUE(PhNoteEdits::setTempo(clip, 0.0));
  EXPECT_EQ(clip.tempoAt(0.0), 1.0);
  ASSERT_EQ(clip.tempos.size(), 1u);
  EXPECT_TRUE(PhNoteEdits::setTimeSignature(clip, 3, 4));
  EXPECT_EQ(clip.wholeBars(), 6.0);
  EXPECT_TRUE(PhNoteEdits::setLength(clip, 3.0));
  EXPECT_EQ(clip.wholeBars(), 3.0);
  EXPECT_EQ(PhNoteEdits::addTrack(clip), 1);
  PhNoteClip blank;
  EXPECT_EQ(PhNoteEdits::addTrack(blank), 1);
}

#include "PhVoicevoxStream.hpp"

#include <vector>

#include <gtest/gtest.h>

namespace {
struct Played {
  double startedAt = -1;  // wall time the sound began
  double startedWith = 0; // seconds of it held by then
  double worstLate = 0;   // how far the latest piece missed its moment
};

// Renders a sentence at `rate` seconds of work per second of sound (each
// piece varying by `wobble`, alternately up and down), playing from the
// moment the stream lets go.
Played play(double seconds, double rate, double wobble = 0) {
  PhVoicevoxStream stream(seconds, 0.5, 1.0);
  Played played;
  double clock = 0;
  double from = 0; // where the piece being made begins
  for (int piece = 0; !stream.done(); ++piece) {
    const double length = stream.nextEnd() - from;
    const double took = rate * length * (1 + (piece % 2 ? wobble : -wobble));
    clock += took;
    const bool flowing = stream.rendered(took);
    if (flowing && played.startedAt < 0) {
      played.startedAt = clock;
      played.startedWith = from + length;
    } else if (flowing) {
      // This piece plays from `from` seconds after the sound began.
      played.worstLate =
          std::max(played.worstLate, clock - (played.startedAt + from));
    }
    from += length;
  }
  return played;
}
} // namespace

// Fast rendering: the first piece is heard at once.
TEST(PhVoicevoxStream, AFastMachineStartsOnTheFirstPiece) {
  const Played played = play(6.0, 0.3);
  EXPECT_DOUBLE_EQ(played.startedWith, 0.5);
  EXPECT_LE(played.worstLate, 0.0);
}

// Rendering that only just keeps up (VOICEVOX CORE on a busy CPU), or falls
// behind: some is held first, and once playing it never runs dry.
TEST(PhVoicevoxStream, OnceItPlaysItNeverRunsDry) {
  for (const double rate : {0.6, 0.9, 1.2, 1.6}) {
    const Played played = play(6.0, rate, 0.15);
    EXPECT_GT(played.startedWith, 0.5) << rate;
    EXPECT_LE(played.worstLate, 0.0) << rate;
  }
}

// Slower than real time still starts before the end.
TEST(PhVoicevoxStream, SlowerThanRealTimeStillStartsBeforeTheEnd) {
  EXPECT_LT(play(6.0, 1.6).startedWith, 6.0);
}

// A sentence of one piece plays when it is made.
TEST(PhVoicevoxStream, AShortSentencePlaysWhenItIsMade) {
  PhVoicevoxStream stream(0.4, 0.5, 1.0);
  EXPECT_DOUBLE_EQ(stream.nextEnd(), 0.4);
  EXPECT_TRUE(stream.rendered(10.0));
  EXPECT_TRUE(stream.done());
}

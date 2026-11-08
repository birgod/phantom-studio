#include "PhTimecode.hpp"
#include <gtest/gtest.h>

// The drop-frame figures are SMPTE's own: 17982 frames in ten minutes at
// 29.97 DF, 107892 in an hour, and the labels skipped are :00 and :01 of
// every minute but the tenth.

TEST(PhTimecodeTest, DropFrameSkipsTwoLabelsAMinuteButEveryTenth) {
  const PhTimecode minute(0, 1, 0, 2, PhFrameRate::Fps_2997, true);
  EXPECT_TRUE(minute.isValid());
  EXPECT_EQ(minute.toFrameNumber(), 1800);
  EXPECT_FALSE(PhTimecode(0, 1, 0, 0, PhFrameRate::Fps_2997, true).isValid());
  EXPECT_FALSE(PhTimecode(0, 1, 0, 1, PhFrameRate::Fps_2997, true).isValid());
  EXPECT_TRUE(PhTimecode(0, 10, 0, 0, PhFrameRate::Fps_2997, true).isValid());
  EXPECT_EQ(PhTimecode(0, 10, 0, 0, PhFrameRate::Fps_2997, true)
                .toFrameNumber(),
            17982);
  EXPECT_EQ(PhTimecode(1, 0, 0, 0, PhFrameRate::Fps_2997, true)
                .toFrameNumber(),
            107892);
  EXPECT_EQ(PhTimecode::fromFrameNumber(1799, PhFrameRate::Fps_2997, true)
                .toString(),
            "00:00:59;29");
  EXPECT_EQ(PhTimecode::fromFrameNumber(1800, PhFrameRate::Fps_2997, true)
                .toString(),
            "00:01:00;02");
  // At 59.94 four are skipped.
  EXPECT_FALSE(PhTimecode(0, 1, 0, 3, PhFrameRate::Fps_5994, true).isValid());
  EXPECT_EQ(PhTimecode(0, 1, 0, 4, PhFrameRate::Fps_5994, true)
                .toFrameNumber(),
            3600);
}

TEST(PhTimecodeTest, EveryFrameOfADayCountsBackToItsLabel) {
  for (const auto &[rate, drop] :
       {std::pair{PhFrameRate::Fps_2997, true},
        std::pair{PhFrameRate::Fps_2997, false},
        std::pair{PhFrameRate::Fps_25, false},
        std::pair{PhFrameRate::Fps_5994, true}}) {
    const PhTimecode first(0, 0, 0, 0, rate, drop);
    const int64_t day = first.framesPerDay();
    int64_t previousSeconds = -1;
    for (int64_t frame = 0; frame < day; ++frame) {
      const PhTimecode tc = PhTimecode::fromFrameNumber(frame, rate, drop);
      ASSERT_TRUE(tc.isValid()) << frame;
      ASSERT_EQ(tc.toFrameNumber(), frame) << tc.toString();
      const int64_t labelSeconds =
          tc.hours() * 3600 + tc.minutes() * 60 + tc.seconds();
      ASSERT_GE(labelSeconds, previousSeconds);
      previousSeconds = labelSeconds;
    }
  }
  EXPECT_EQ(PhTimecode(0, 0, 0, 0, PhFrameRate::Fps_2997, true).framesPerDay(),
            2589408);
  EXPECT_EQ(PhTimecode(0, 0, 0, 0, PhFrameRate::Fps_30, false).framesPerDay(),
            2592000);
}

TEST(PhTimecodeTest, SecondsAreTheFrameCountAtTheExactRate) {
  // An hour of labels at 29.97 non-drop is 3.6 s longer than an hour.
  EXPECT_DOUBLE_EQ(
      PhTimecode(1, 0, 0, 0, PhFrameRate::Fps_2997, false).toSeconds(),
      108000.0 * 1001.0 / 30000.0);
  // Drop-frame keeps up, to within the 3.6 ms a day it cannot.
  EXPECT_NEAR(PhTimecode(1, 0, 0, 0, PhFrameRate::Fps_2997, true).toSeconds(),
              3600.0, 0.004);
  const PhTimecode back =
      PhTimecode::fromSeconds(3599.9964, PhFrameRate::Fps_2997, true);
  EXPECT_EQ(back.toString(), "01:00:00;00");
  EXPECT_EQ(PhTimecode::fromSeconds(1.0, PhFrameRate::Fps_25).toString(),
            "00:00:01:00");
  // The frame showing, not the nearest.
  EXPECT_EQ(PhTimecode::fromSeconds(0.999, PhFrameRate::Fps_25).toString(),
            "00:00:00:24");
}

TEST(PhTimecodeTest, ReadsAndWritesTheLabel) {
  const PhTimecode df = PhTimecode::fromString("01:02:03;04",
                                               PhFrameRate::Fps_2997);
  EXPECT_TRUE(df.isValid());
  EXPECT_TRUE(df.isDropFrame());
  EXPECT_EQ(df.toString(), "01:02:03;04");
  // A ';' says nothing at a rate without drop-frame.
  EXPECT_EQ(PhTimecode::fromString("01:02:03;04", PhFrameRate::Fps_25)
                .toString(),
            "01:02:03:04");
  EXPECT_EQ(PhTimecode::fromString("10:00").toString(), "00:00:10:00");
  EXPECT_EQ(PhTimecode::fromString(" 01:00:00:00 ").toString(), "01:00:00:00");
  EXPECT_EQ(PhTimecode::fromString("01000012").toString(), "01:00:00:12");
  EXPECT_FALSE(PhTimecode::fromString("one o'clock").isValid());
  EXPECT_FALSE(PhTimecode::fromString("01:00:00:30").isValid());
  EXPECT_FALSE(PhTimecode::fromString("").isValid());
  EXPECT_FALSE(PhTimecode::fromString("1:2:3:4:5").isValid());
}

TEST(PhTimecodeTest, TheDayWrapsAndDistancesGoTheShortWay) {
  const PhTimecode last(23, 59, 59, 29, PhFrameRate::Fps_30);
  EXPECT_EQ(last.plusFrames(1).toString(), "00:00:00:00");
  EXPECT_EQ(PhTimecode(0, 0, 0, 0).plusFrames(-1).toString(), "23:59:59:29");
  EXPECT_EQ(PhTimecode(0, 0, 0, 1).framesSince(last), 2);
  EXPECT_EQ(last.framesSince(PhTimecode(0, 0, 0, 1)), -2);
  PhTimecode bits(1, 0, 0, 0);
  bits.setUserBits(0x12345678);
  EXPECT_EQ(bits.plusFrames(5).userBits(), 0x12345678u);
}

TEST(PhTimecodeTest, GuessesTheRateFromWhatLtcSays) {
  EXPECT_EQ(phGuessTimecodeRate(30, true, false), PhFrameRate::Fps_2997);
  EXPECT_EQ(phGuessTimecodeRate(30, false, true), PhFrameRate::Fps_2997);
  EXPECT_EQ(phGuessTimecodeRate(30, false, false), PhFrameRate::Fps_30);
  EXPECT_EQ(phGuessTimecodeRate(24, false, true), PhFrameRate::Fps_2398);
  EXPECT_EQ(phGuessTimecodeRate(25, false, true), PhFrameRate::Fps_25);
}

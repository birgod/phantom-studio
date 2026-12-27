#include "timeline/PhTextMotions.hpp"

#include <animation/PhTimeline.hpp>
#include <resource/font/PhFileFontResource.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>

#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using PhTextMotions::Animator;
using PhTextMotions::Kind;
using PhTextMotions::Motion;
using PhTextMotions::Mover;
using Unit = Animator::Unit;

const Motion &motion(const char *id) {
  const Motion *found = PhTextMotions::find(id);
  EXPECT_NE(found, nullptr) << id;
  return *found;
}

// The progress of a text's animator, of one second from `time` on.
void bring(PhTimeline &timeline, int track, double time, bool isLeaving,
           PhTweenEasing easing = PhTweenEasing::Linear) {
  PhMotionPresets::Subject subject;
  subject.progress = {"progress", "float", {0.0}};
  const PhMotionPresets::Preset preset{
      "test",
      "Test",
      isLeaving ? Kind::Out : Kind::In,
      1.0,
      {{PhMotionPresets::Of::Progress, {{0.0, 0.0, easing}, {1.0, 1.0}}}}};
  EXPECT_EQ(PhMotionPresets::put(timeline, track, time, preset, subject).size(),
            2u);
}

float progressAt(const PhTimeline &timeline, int track, double time) {
  for (const auto &sample :
       timeline.sampleTrack(static_cast<size_t>(track), time))
    if (sample.path == "progress")
      return sample.value.toFloat();
  // Past its last key it is left as it was at that.
  for (const auto &ended :
       timeline.sampleEnded(static_cast<size_t>(track), -1.0, time))
    if (ended.path == "progress")
      return ended.value.toFloat();
  return -1.0f;
}

// Whether the text is there: all that come in are in, and none has gone.
bool isSeen(const PhTimeline &timeline, const std::vector<Mover> &movers,
            double time) {
  for (const Mover &mover : movers)
    if (progressAt(timeline, mover.track, time) !=
        (mover.isLeaving ? 0.0f : 1.0f))
      return false;
  return true;
}
// Or nothing of it.
bool isGone(const PhTimeline &timeline, const std::vector<Mover> &movers,
            double time) {
  for (const Mover &mover : movers)
    if (progressAt(timeline, mover.track, time) ==
        (mover.isLeaving ? 1.0f : 0.0f))
      return true;
  return false;
}

PhTimeline withTracks(int count) {
  PhTimeline timeline;
  for (int i = 0; i < count; ++i)
    timeline.addTrack(PhTimelineTrackKind::Animation, "Text");
  return timeline;
}

} // namespace

TEST(PhTextMotions, OnlyWhatGoesOneAfterTheOtherIsTaken) {
  PhTextLayerComponent text;
  text.setText("Title");
  EXPECT_TRUE(PhTextMotions::takes(text, motion("riseIn"), Unit::Letters));
  EXPECT_FALSE(PhTextMotions::takes(text, motion("riseIn"), Unit::Words));
  EXPECT_FALSE(PhTextMotions::takes(text, motion("riseIn"), Unit::Lines));
  text.setText("A Title");
  EXPECT_TRUE(PhTextMotions::takes(text, motion("riseIn"), Unit::Words));
  EXPECT_FALSE(PhTextMotions::takes(text, motion("typeIn"), Unit::Words));
  text.setText("");
  EXPECT_FALSE(PhTextMotions::takes(text, motion("riseIn"), Unit::Letters));
  EXPECT_FALSE(PhTextMotions::takes(text, motion("riseIn"), Unit::Words));
}

TEST(PhTextMotions, WordsOfAJapaneseTextAreItsPhrases) {
  PhTextLayerComponent text;
  const auto unit = [&](const char *words) {
    text.setText(words);
    return PhTextMotions::setupOf(motion("riseIn"), Unit::Words, text)
        .animator->unit();
  };
  EXPECT_EQ(unit("今日は天気がいいですね"), Unit::Phrases);
  EXPECT_TRUE(PhTextMotions::takes(text, motion("riseIn"), Unit::Words));
  // Each half a second, the next one a tenth after it begins.
  EXPECT_NEAR(
      PhTextMotions::setupOf(motion("riseIn"), Unit::Words, text).seconds, 0.7,
      1e-9);
  EXPECT_EQ(unit("Two Words"), Unit::Words);
  EXPECT_EQ(unit("次回予告"), Unit::Words);
  EXPECT_FALSE(PhTextMotions::takes(text, motion("riseIn"), Unit::Words));
}

TEST(PhTextMotions, LinesAreThoseItIsWrappedIn) {
  std::string path;
  for (const char *each : {"C:/Windows/Fonts/arial.ttf",
                           "/System/Library/Fonts/Supplemental/Arial.ttf",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                           "/usr/share/fonts/TTF/DejaVuSans.ttf",
                           "/usr/share/fonts/dejavu/DejaVuSans.ttf"})
    if (path.empty() && std::filesystem::exists(each))
      path = each;
  if (path.empty())
    GTEST_SKIP() << "no TrueType font available on host";
  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(path);
  PhTextLayerComponent text;
  text.setFont(PhRef<PhFontResource>(font));
  text.setFontSize(100);
  text.setText("aa aa aa");
  EXPECT_FALSE(PhTextMotions::takes(text, motion("riseIn"), Unit::Lines));
  text.setWrapLength(text.contentSize().x() * 0.5f);
  ASSERT_EQ(text.lineCount(), 3);
  EXPECT_TRUE(PhTextMotions::takes(text, motion("riseIn"), Unit::Lines));
  const auto setup =
      PhTextMotions::setupOf(motion("riseIn"), Unit::Lines, text);
  EXPECT_EQ(setup.animator->unit(), Unit::Lines);
  EXPECT_NEAR(setup.seconds, 0.5 + 2 * 0.16, 1e-9) << "of three";
}

TEST(PhTextMotions, NumbersAreListedAsTheyAreWritten) {
  PhTextLayerComponent text;
  EXPECT_TRUE(PhTextMotions::numbersOf(text).empty());
  text.setText("2026年の売上 1億2,500万円");
  EXPECT_EQ(PhTextMotions::numbersOf(text),
            (std::vector<std::string>{"2026", "1億2,500万"}));
}

// However long the text is, each letter has its time, and all of it no more
// than a few seconds.
TEST(PhTextMotions, EachIsSetUpForItsText) {
  std::set<std::string> ids;
  for (const Motion &each : PhTextMotions::all()) {
    SCOPED_TRACE(each.id);
    EXPECT_TRUE(ids.insert(each.id).second) << "twice";
    for (const int count : {1, 2, 12, 500}) {
      SCOPED_TRACE(count);
      PhTextLayerComponent text;
      text.setText(std::string(static_cast<size_t>(count), 'a'));
      const PhTextMotions::Setup setup =
          PhTextMotions::setupOf(each, Unit::Letters, text);
      const Animator &animator = *setup.animator;
      EXPECT_GE(setup.seconds, each.each - 1e-9);
      EXPECT_LE(setup.seconds, each.types ? 10.0 : 2.5);
      if (each.kind == Kind::Emphasis) {
        // The first is where it was, and so is the last at the end.
        EXPECT_EQ(setup.path, "offset");
        EXPECT_NEAR(setup.from + animator.end(), 0.0, 1e-6);
        EXPECT_DOUBLE_EQ(setup.to, 1.0);
        // How long the part of the text that moves takes to pass one.
        EXPECT_NEAR(animator.end() / (setup.to - setup.from) * setup.seconds,
                    each.each, 1e-3);
        continue;
      }
      EXPECT_EQ(setup.path, "progress");
      EXPECT_EQ(animator.leaving(), each.kind == Kind::Out);
      const double takes =
          setup.seconds / (1.0 + (count - 1) * (1.0 - animator.overlap()));
      EXPECT_NEAR(takes, each.each, 1e-3 * each.each + 1e-4);
      EXPECT_TRUE(animator.opacity() == 0.0f || animator.scale().x() == 0.0f ||
                  animator.drawn() == 0.0f || animator.masked())
          << "to be seen before it is there";
    }
  }
  EXPECT_EQ(PhTextMotions::find("none"), nullptr);
}

TEST(PhTextMotions, DrawsTheLineAroundALetterOnAndOff) {
  PhTextLayerComponent text;
  text.setText("Title");
  const auto from = [&](const char *id) {
    const auto setup = PhTextMotions::setupOf(motion(id), Unit::Letters, text);
    EXPECT_FLOAT_EQ(setup.animator->drawn(), 0.0f) << id;
    EXPECT_FLOAT_EQ(setup.animator->opacity(), 1.0f) << id;
    return setup.animator->drawnFrom();
  };
  using From = Animator::DrawnFrom;
  EXPECT_EQ(from("drawOn"), From::Start);
  EXPECT_EQ(from("drawOnMiddle"), From::Middle);
  // The way it came, and back again.
  EXPECT_EQ(from("drawOff"), From::End);
  EXPECT_EQ(from("drawBack"), From::Start);
  EXPECT_FLOAT_EQ(PhTextMotions::setupOf(motion("riseIn"), Unit::Letters, text)
                      .animator->drawn(),
                  1.0f);
}

// Further than its line is high, and in a column across that.
TEST(PhTextMotions, RevealsALetterFromBehindItsLine) {
  PhTextLayerComponent text;
  text.setFontSize(100);
  text.setText("Title");
  const auto way = [&](const char *id) {
    const auto setup = PhTextMotions::setupOf(motion(id), Unit::Letters, text);
    EXPECT_TRUE(setup.animator->masked()) << id;
    EXPECT_FLOAT_EQ(setup.animator->opacity(), 1.0f) << id;
    return setup.animator->position();
  };
  EXPECT_EQ(way("revealUp"), PhVector2f(0.0f, -125.0f));
  EXPECT_EQ(way("revealDown"), PhVector2f(0.0f, 125.0f));
  EXPECT_EQ(way("hideUp"), PhVector2f(0.0f, 125.0f));
  EXPECT_EQ(way("hideDown"), PhVector2f(0.0f, -125.0f));
  text.setVertical(true);
  EXPECT_EQ(way("revealUp"), PhVector2f(-125.0f, 0.0f));
  EXPECT_FALSE(PhTextMotions::setupOf(motion("riseIn"), Unit::Letters, text)
                   .animator->masked());
}

// What comes in is hidden before that, unless it was there already.
TEST(PhTextMotions, OneThatComesInAgainWasThereBefore) {
  const std::vector<Mover> movers{{0, false}, {1, true}, {2, false}};
  PhTimeline timeline = withTracks(3);
  bring(timeline, 0, 1.0, false);
  PhTextMotions::join(timeline, std::span(movers).first(1));
  EXPECT_FLOAT_EQ(progressAt(timeline, 0, 0.5), 0.0f) << "nothing was before";
  bring(timeline, 1, 3.0, true);
  bring(timeline, 2, 6.0, false);
  // Again it changes nothing.
  for (int i = 0; i < 2; ++i) {
    PhTextMotions::join(timeline, movers);
    EXPECT_TRUE(isGone(timeline, movers, 0.5));
    for (const double time : {2.0, 2.5, 3.0})
      EXPECT_TRUE(isSeen(timeline, movers, time)) << time;
    EXPECT_NEAR(progressAt(timeline, 1, 3.5), 0.5f, 1e-5f);
    for (const double time : {4.0, 4.5, 5.0, 5.01, 5.5, 6.0})
      EXPECT_TRUE(isGone(timeline, movers, time)) << time;
    EXPECT_NEAR(progressAt(timeline, 2, 6.5), 0.5f, 1e-5f);
    EXPECT_FLOAT_EQ(progressAt(timeline, 1, 6.5), 0.0f);
    for (const double time : {7.0, 9.0})
      EXPECT_TRUE(isSeen(timeline, movers, time)) << time;
  }
}

// In whatever order they were put there.
TEST(PhTextMotions, OnePutBetweenTwoGoesWithBoth) {
  const std::vector<Mover> movers{{0, true}, {1, false}, {2, false}};
  PhTimeline timeline = withTracks(3);
  bring(timeline, 0, 1.0, true);
  bring(timeline, 1, 8.0, false);
  const std::vector<Mover> two{movers[0], movers[1]};
  PhTextMotions::join(timeline, two);
  EXPECT_TRUE(isSeen(timeline, two, 0.5));
  for (const double time : {2.0, 4.0, 6.0, 8.0})
    EXPECT_TRUE(isGone(timeline, two, time)) << time;
  EXPECT_TRUE(isSeen(timeline, two, 9.0));

  bring(timeline, 2, 4.0, false);
  PhTextMotions::join(timeline, movers);
  EXPECT_TRUE(isSeen(timeline, movers, 0.5));
  for (const double time : {2.0, 3.0, 4.0})
    EXPECT_TRUE(isGone(timeline, movers, time)) << time;
  for (const double time : {5.0, 6.0, 7.9})
    EXPECT_TRUE(isSeen(timeline, movers, time)) << time;
  EXPECT_TRUE(isGone(timeline, movers, 8.0));
  EXPECT_TRUE(isSeen(timeline, movers, 9.0));
}

// Right after one another, and before the first is done.
TEST(PhTextMotions, OneThatIsCutShortWentAsItDid) {
  for (const auto easing :
       {PhTweenEasing::EaseInCubic, PhTweenEasing::EaseInOutCubic}) {
    PhTimeline timeline = withTracks(2);
    const std::vector<Mover> movers{{0, true}, {1, false}};
    bring(timeline, 0, 1.0, true, easing);
    const PhTimeline was = timeline;
    bring(timeline, 1, 1.7, false);
    PhTextMotions::join(timeline, movers);
    for (double time = 1.0; time < 1.7; time += 0.05)
      EXPECT_NEAR(progressAt(timeline, 0, time), progressAt(was, 0, time), 1e-4)
          << time;
    EXPECT_TRUE(isSeen(timeline, movers, 3.0));
  }
}

TEST(PhTextMotions, OneThatIsStillGoingOutIsCutShort) {
  const std::vector<Mover> movers{{0, true}, {1, false}};
  for (const double begins : {2.0, 1.5, 1.001}) {
    SCOPED_TRACE(begins);
    PhTimeline timeline = withTracks(2);
    bring(timeline, 0, 1.0, true);
    bring(timeline, 1, begins, false);
    PhTextMotions::join(timeline, movers);
    PhTextMotions::join(timeline, movers);
    EXPECT_TRUE(isSeen(timeline, movers, 0.5));
    EXPECT_NEAR(progressAt(timeline, 0, 1.0005), 0.0005f, 1e-4f);
    EXPECT_TRUE(isGone(timeline, movers, begins));
    EXPECT_NEAR(progressAt(timeline, 1, begins + 0.5), 0.5f, 1e-4f);
    EXPECT_FLOAT_EQ(progressAt(timeline, 0, begins + 0.5), 0.0f);
    EXPECT_TRUE(isSeen(timeline, movers, begins + 1.0));
  }
}

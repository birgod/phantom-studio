#include <core/PhFrameStamp.hpp>
#include <output/PhDisplayClock.hpp>
#include <output/PhDrmVBlank.hpp>

#include <cmath>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

// The display clock fed blanks by hand: a display that refreshes at its own
// rate, seen by a watcher that wakes a little late by a varying amount.
namespace {

// 59.94Hz: not the computer's 60, which is the point.
constexpr int64_t kPeriod = 16'683'350;
constexpr int64_t kStart = 1'000'000'000;

// The watcher's lateness for blank `k`: up to 0.8ms, never early.
int64_t wakeLate(int64_t k) { return (k * 7919 % 17) * 47'000; }

class Display {
public:
  explicit Display(PhDisplayClock &clock) : _clock(clock) {}
  int64_t blankTime(int64_t k) const { return kStart + k * kPeriod; }
  // Every blank up to `timeNs` reaches the clock.
  void runUntil(int64_t timeNs) {
    while (blankTime(_next) <= timeNs) {
      if (!_skip || _next != _skipBlank)
        _clock.blanked(blankTime(_next) + wakeLate(_next));
      ++_next;
    }
  }
  void blanks(int64_t count) { runUntil(blankTime(_next + count - 1)); }
  void missBlank(int64_t k) {
    _skip = true;
    _skipBlank = k;
  }
  int64_t next() const { return _next; }

private:
  PhDisplayClock &_clock;
  int64_t _next = 0;
  bool _skip = false;
  int64_t _skipBlank = 0;
};

} // namespace

TEST(PhDisplayClock, LocksOntoTheDisplaysOwnRate) {
  auto clock = PhDisplayClock::manual();
  Display display(*clock);
  display.blanks(10);
  EXPECT_FALSE(clock->locked()) << "believed after ten blanks";
  display.blanks(60);
  ASSERT_TRUE(clock->locked());
  EXPECT_NEAR(static_cast<double>(clock->periodNs()), kPeriod, 20'000.0);
  // The period is the run's average, so it only sharpens: ten seconds in, it
  // tells 59.94 from 60 with room to spare.
  display.blanks(600);
  EXPECT_NEAR(clock->refreshHz(), 59.94, 0.01);
  // The next blank, give or take the watcher's average lateness.
  const int64_t now = display.blankTime(display.next()) - 5'000'000;
  EXPECT_NEAR(static_cast<double>(clock->nextBlank(now)),
              static_cast<double>(display.blankTime(display.next())),
              800'000.0);
}

// A blank the watcher slept through is still the same rhythm.
TEST(PhDisplayClock, AMissedBlankKeepsTheRhythm) {
  auto clock = PhDisplayClock::manual();
  Display display(*clock);
  display.missBlank(45);
  display.blanks(80);
  EXPECT_TRUE(clock->locked());
  EXPECT_NEAR(static_cast<double>(clock->periodNs()), kPeriod, 20'000.0);
}

// A wait that returns between blanks now and then is passed over.
TEST(PhDisplayClock, AStrayReturnBetweenBlanksIsPassedOver) {
  auto clock = PhDisplayClock::manual();
  Display display(*clock);
  display.blanks(60);
  ASSERT_TRUE(clock->locked());
  clock->blanked(display.blankTime(display.next() - 1) + kPeriod / 2);
  display.blanks(5);
  EXPECT_TRUE(clock->locked());
  EXPECT_NEAR(static_cast<double>(clock->periodNs()), kPeriod, 20'000.0);
}

// ⚠️ And one that starts the count does not halve the period. Every later
// blank also fits a rhythm twice as fast -- each two of its periods after the
// last -- and the clock locked onto 120Hz on a 60Hz display.
TEST(PhDisplayClock, AStrayReturnFirstDoesNotDoubleTheRate) {
  auto clock = PhDisplayClock::manual();
  Display display(*clock);
  display.blanks(1);
  clock->blanked(display.blankTime(0) + kPeriod / 2);
  display.blanks(120);
  ASSERT_TRUE(clock->locked());
  EXPECT_NEAR(clock->refreshHz(), 59.94, 0.1);
}

// Off the rhythm for good is a new one: the display changed mode, or slept.
TEST(PhDisplayClock, BlanksOffTheRhythmStartOver) {
  auto clock = PhDisplayClock::manual();
  Display display(*clock);
  display.blanks(60);
  ASSERT_TRUE(clock->locked());
  const int64_t last = display.blankTime(display.next() - 1);
  for (int i = 1; i <= 3; ++i)
    clock->blanked(last + i * kPeriod + kPeriod / 2);
  EXPECT_FALSE(clock->locked());
}

// Steps come once a refresh -- or once every so many -- at the step phase.
TEST(PhDisplayClock, StepsComeOnceEveryRefreshOrEverySoMany) {
  auto clock = PhDisplayClock::manual();
  Display display(*clock);
  display.blanks(60);
  ASSERT_TRUE(clock->locked());
  const double period = static_cast<double>(clock->periodNs());
  const int64_t now = display.blankTime(display.next() - 1) + 1'000'000;
  for (int refreshes : {1, 2}) {
    int64_t previous = clock->nextStep(0, now, refreshes);
    for (int i = 0; i < 5; ++i) {
      // The step itself takes a few milliseconds.
      const int64_t next =
          clock->nextStep(previous, previous + 3'000'000, refreshes);
      EXPECT_NEAR(static_cast<double>(next - previous), refreshes * period,
                  1'000.0)
          << refreshes << " refresh(es) a step";
      previous = next;
    }
  }
}

// ⚠️ A step that ran late starts the next at once -- the refresh it was for
// can still be met -- rather than skip to the one after.
TEST(PhDisplayClock, ALateStepStartsTheNextAtOnce) {
  auto clock = PhDisplayClock::manual();
  Display display(*clock);
  display.blanks(60);
  const double period = static_cast<double>(clock->periodNs());
  const int64_t step = clock->nextStep(0, display.blankTime(display.next()));
  const int64_t late = step + static_cast<int64_t>(period) + 6'000'000;
  const int64_t next = clock->nextStep(step, late);
  EXPECT_LE(next, late) << "a refresh was skipped";
  EXPECT_NEAR(static_cast<double>(next - step), period, 1'000.0);
  // Late by more than half a refresh, that one is gone.
  const int64_t veryLate = step + static_cast<int64_t>(period * 1.6);
  EXPECT_NEAR(static_cast<double>(clock->nextStep(step, veryLate) - step),
              2.0 * period, 1'000.0);
}

// What the outputs report moves the steps until the frames arrive
// mid-refresh, however long they take to get there.
TEST(PhDisplayClock, PresentsAreSteeredToTheMiddleOfTheRefresh) {
  for (int64_t chain : {3'000'000, 13'000'000, 22'000'000}) {
    auto clock = PhDisplayClock::manual();
    Display display(*clock);
    display.blanks(60);
    ASSERT_TRUE(clock->locked());
    const double period = static_cast<double>(clock->periodNs());
    int64_t previous = 0;
    int64_t now = display.blankTime(display.next() - 1);
    double margin = 0.0;
    for (int frame = 0; frame < 200; ++frame) {
      const int64_t step = clock->nextStep(previous, now);
      previous = step;
      const int64_t presented = step + chain;
      display.runUntil(presented);
      clock->presented(presented);
      margin = static_cast<double>(clock->nextBlank(presented) - presented);
      now = step + 3'000'000;
    }
    EXPECT_NEAR(margin, period / 2.0, 1'500'000.0)
        << "a chain of " << chain / 1'000'000 << "ms";
  }
}

// Which of the kernel's outputs a display is (PhDrmVBlank::match). Known or
// not known, and never guessed: the clock of another display has the right
// rate at the wrong phase.
namespace {

PhDrmOutput drmOutput(const char *card, const char *connector, int x, int y,
                      int width = 1920, int height = 1080) {
  PhDrmOutput output;
  output.card = card;
  output.connector = connector;
  output.x = x;
  output.y = y;
  output.width = width;
  output.height = height;
  return output;
}

} // namespace

// Two projectors of one model, as a Wayland compositor drives them: alike in
// everything the kernel says of them but the name.
TEST(PhDrmVBlank, TwoDisplaysAlikeAreToldApartByName) {
  const std::vector<PhDrmOutput> outputs = {
      drmOutput("/dev/dri/card1", "HDMI-A-1", 0, 0),
      drmOutput("/dev/dri/card1", "HDMI-A-2", 0, 0)};
  PhDrmDisplayHint hint;
  hint.connector = "HDMI-A-2";
  EXPECT_EQ(PhDrmVBlank::match(outputs, hint), 1);

  hint.connector = "DP-1";
  EXPECT_EQ(PhDrmVBlank::match(outputs, hint), -1);
  // A name nothing has is not the only output there is, either.
  EXPECT_EQ(PhDrmVBlank::match(std::span(outputs).first(1), hint), -1);
}

TEST(PhDrmVBlank, ANameTwoCardsHaveIsNotAnAnswer) {
  const std::vector<PhDrmOutput> outputs = {
      drmOutput("/dev/dri/card0", "HDMI-A-1", 0, 0),
      drmOutput("/dev/dri/card1", "HDMI-A-1", 0, 0)};
  PhDrmDisplayHint hint;
  hint.connector = "HDMI-A-1";
  EXPECT_EQ(PhDrmVBlank::match(outputs, hint), -1);
}

// Under X11 the desktop is one framebuffer, and a display is where it is.
TEST(PhDrmVBlank, DisplaysOfOneDesktopAreToldApartByPlace) {
  const std::vector<PhDrmOutput> outputs = {
      drmOutput("/dev/dri/card0", "eDP-1", 0, 0, 2560, 1600),
      drmOutput("/dev/dri/card0", "HDMI-A-1", 2560, 0),
      drmOutput("/dev/dri/card0", "HDMI-A-2", 4480, 0)};
  PhDrmDisplayHint hint;
  hint.x = 4480;
  hint.width = 1920;
  hint.height = 1080;
  EXPECT_EQ(PhDrmVBlank::match(outputs, hint), 2);

  // Mirrored: two outputs at one place.
  const std::vector<PhDrmOutput> mirrored = {
      drmOutput("/dev/dri/card0", "HDMI-A-1", 0, 0),
      drmOutput("/dev/dri/card0", "HDMI-A-2", 0, 0)};
  hint.x = 0;
  EXPECT_EQ(PhDrmVBlank::match(mirrored, hint), -1);
}

TEST(PhDrmVBlank, ADisplayNothingIsSaidOfIsTheOnlyOneOrNotKnown) {
  const std::vector<PhDrmOutput> one = {
      drmOutput("/dev/dri/card0", "HDMI-A-1", 0, 0)};
  const std::vector<PhDrmOutput> two = {
      drmOutput("/dev/dri/card0", "HDMI-A-1", 0, 0),
      drmOutput("/dev/dri/card0", "HDMI-A-2", 0, 0)};
  EXPECT_EQ(PhDrmVBlank::match(one, {}), 0);
  EXPECT_EQ(PhDrmVBlank::match(two, {}), -1);
  EXPECT_EQ(PhDrmVBlank::match({}, {}), -1);

  // A place no output is at -- a rotated display, a nested server -- says as
  // little as none.
  PhDrmDisplayHint elsewhere;
  elsewhere.x = 100;
  elsewhere.width = 1080;
  elsewhere.height = 1920;
  EXPECT_EQ(PhDrmVBlank::match(one, elsewhere), 0);
  EXPECT_EQ(PhDrmVBlank::match(two, elsewhere), -1);
}

// The real thing, where there is one: a display this machine drives, its
// blanks as the kernel reports them, and the clock locking onto them.
TEST(PhDrmVBlank, ADisplaysBlanksLockTheClock) {
  const auto outputs = PhDrmVBlank::outputs();
  if (outputs.empty())
    GTEST_SKIP() << "no display driven through the kernel can be reached";
  auto blanks = PhDrmVBlank::open(outputs.front());
  ASSERT_NE(blanks, nullptr);

  auto clock = PhDisplayClock::manual();
  std::vector<int64_t> times;
  const int64_t begun = PhFrameStamp::now();
  while (times.size() < 60 && PhFrameStamp::now() - begun < 3'000'000'000) {
    if (const int64_t blankNs = blanks->wait(100)) {
      // In the time everything else is counted in, and a blank of just
      // now: not a number from another clock. Just ahead of now at times --
      // the kernel gives the moment the next picture starts being scanned
      // out, and may say so a little before it does.
      // Read late when the machine is busy; another clock would be off by
      // hours.
      const int64_t age = PhFrameStamp::now() - blankNs;
      ASSERT_GT(age, -5'000'000);
      ASSERT_LT(age, 1'000'000'000);
      if (!times.empty())
        ASSERT_GT(blankNs, times.back());
      times.push_back(blankNs);
      clock->blanked(blankNs);
    }
  }
  if (times.size() < 60)
    GTEST_SKIP() << "the display is asleep: " << times.size() << " blanks";

  EXPECT_TRUE(clock->locked());
  EXPECT_GT(clock->refreshHz(), 20.0);
  EXPECT_LT(clock->refreshHz(), 500.0);
  // The clock says when the blanks to come are, and the next one seen is one
  // of them. Not necessarily the first: a blank that passes while this
  // thread is kept from running is never asked for.
  const int64_t predicted = clock->nextBlank(times.back());
  int64_t next = 0;
  while (!next && PhFrameStamp::now() - begun < 4'000'000'000)
    next = blanks->wait(100);
  ASSERT_NE(next, 0);
  const double period = static_cast<double>(clock->periodNs());
  EXPECT_LT(
      std::abs(std::remainder(static_cast<double>(next - predicted), period)),
      period / 10.0);
}

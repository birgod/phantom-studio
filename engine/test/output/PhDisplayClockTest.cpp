#include <PhDisplayClock.hpp>
#include <cmath>
#include <cstdint>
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

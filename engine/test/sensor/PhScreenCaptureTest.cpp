#ifdef __linux__
#include "PhFakeDesktop.hpp"
#endif

#include <core/PhDiagnostic.hpp>
#include <core/PhImage.hpp>
#include <device/screen/PhScreenPacing.hpp>
#include <device/screen/PhScreenPicture.hpp>
#include <device/sensor/PhSensors.hpp>
#include <media/PhMediaPlayback.hpp>
#include <resource/device/PhScreenCaptureResource.hpp>
#include <video/PhVideoFramePool.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

// The colour of a pixel, as 0xRRGGBBAA.
uint32_t pixel(const PhImage &image, int x, int y) {
  const uint8_t *at = image.data() + (y * image.width() + x) * 4;
  return uint32_t{at[0]} << 24 | uint32_t{at[1]} << 16 | uint32_t{at[2]} << 8 |
         at[3];
}

} // namespace

TEST(PhScreenPicture, IsOpaqueWithRedFirstWhateverTheScreenHas) {
  // Two pixels a row and one of padding; the fourth byte means nothing.
  const uint8_t bytes[] = {1, 2, 3, 0, 4,  5,  6,  9, 0, 0, 0, 0,
                           7, 8, 9, 0, 10, 11, 12, 9, 0, 0, 0, 0};
  PhVideoFramePool pool;
  PhScreenPixels pixels{bytes, 2, 2, 12, true};
  auto image = phScreenPicture(pixels, {}, pool);
  ASSERT_TRUE(image);
  EXPECT_EQ(pixel(*image, 0, 0), 0x030201FFu);
  EXPECT_EQ(pixel(*image, 1, 1), 0x0C0B0AFFu);
  pixels.blueFirst = false;
  image = phScreenPicture(pixels, {}, pool);
  EXPECT_EQ(pixel(*image, 0, 0), 0x010203FFu);
  EXPECT_EQ(pixel(*image, 1, 1), 0x0A0B0CFFu);
}

TEST(PhScreenPicture, ACropLeavesOutItsEdgesAndNeverEverything) {
  std::vector<uint8_t> bytes(8 * 4 * 4);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 8; ++x) {
      bytes[(y * 8 + x) * 4] = static_cast<uint8_t>(x);
      bytes[(y * 8 + x) * 4 + 1] = static_cast<uint8_t>(y);
    }
  PhVideoFramePool pool;
  const PhScreenPixels pixels{bytes.data(), 8, 4, 32, false};
  auto image = phScreenPicture(pixels, {2, 1, 3, 1}, pool);
  ASSERT_TRUE(image);
  EXPECT_EQ(image->width(), 3);
  EXPECT_EQ(image->height(), 2);
  EXPECT_EQ(pixel(*image, 0, 0), 0x020100FFu);
  EXPECT_EQ(pixel(*image, 2, 1), 0x040200FFu);

  image = phScreenPicture(pixels, {100, 0, 100, 2147483647}, pool);
  ASSERT_TRUE(image);
  EXPECT_EQ(image->width(), 1);
  EXPECT_EQ(image->height(), 1);
  EXPECT_EQ(pixel(*image, 0, 0), 0x070000FFu);

  EXPECT_FALSE(phScreenPicture({}, {}, pool));
}

TEST(PhScreenPacing, GivesOutEachPictureAndEachCropOnce) {
  PhScreenPacing pacing;
  using std::chrono::milliseconds;
  EXPECT_FALSE(pacing.take());
  pacing.setCrop({1, 0, 0, 0}); // of nothing there is nothing to give out
  EXPECT_FALSE(pacing.take());
  EXPECT_EQ(pacing.wait(milliseconds(50)), milliseconds(50));
  pacing.holds();
  EXPECT_EQ(pacing.wait(milliseconds(50)), milliseconds(0));
  EXPECT_TRUE(pacing.take());
  EXPECT_FALSE(pacing.take());
  pacing.setCrop({1, 0, 0, 0});
  EXPECT_FALSE(pacing.take());
  pacing.setCrop({2, 0, 0, 0});
  EXPECT_TRUE(pacing.take());
  pacing.holds();
  pacing.holdsNone();
  EXPECT_FALSE(pacing.take());
}

TEST(PhScreenPacing, KeepsTheRateAndWaitsNoLongerThanItIsDue) {
  PhScreenPacing pacing;
  using std::chrono::milliseconds;
  pacing.setMaxRate(20.0);
  pacing.holds();
  EXPECT_TRUE(pacing.take()); // the first at once
  pacing.holds();
  EXPECT_FALSE(pacing.take());
  EXPECT_LE(pacing.wait(milliseconds(1000)), milliseconds(50));
  EXPECT_EQ(pacing.wait(milliseconds(0)), milliseconds(0));
  std::this_thread::sleep_for(milliseconds(51));
  EXPECT_TRUE(pacing.take());
  pacing.holds();
  pacing.setMaxRate(0.0);
  EXPECT_TRUE(pacing.take());
}

TEST(PhScreenCaptureResource, GoesWhereverACameraGoes) {
  EXPECT_TRUE(PhMediaPlayback::isSourceType("ScreenCaptureResource"));
}

// ── On a desktop ────────────────────────────────────────────────────────

#ifdef __linux__
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

bool until(const std::function<bool()> &done,
           std::chrono::milliseconds most = 5000ms) {
  const auto end = Clock::now() + most;
  while (!done()) {
    if (Clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

// An asset that captures the fake desktop, and what came of it.
class PhScreenCaptureResourceTest : public ::testing::Test {
protected:
  void SetUp() override {
    if (!desktop.missing().empty())
      GTEST_SKIP() << desktop.missing();
  }
  void TearDown() override {
    while (capture->isEnabled())
      capture->disable();
  }

  uint64_t count() const {
    return capture->find<PhCameraSensor>("Color")->frameCount();
  }
  std::shared_ptr<const PhImage> last() const {
    const auto frame = capture->find<PhCameraSensor>("Color")->latest();
    return frame ? frame->image : nullptr;
  }
  // Whether the last picture is one of this size, with this in its middle.
  bool shows(int width, int height, uint32_t color) const {
    const auto image = last();
    return image && image->width() == width && image->height() == height &&
           pixel(*image, width / 2, height / 2) == color;
  }
  // In use, chosen, and with the first picture there.
  void run() {
    capture->enable();
    capture->choose();
    ASSERT_TRUE(until([&] { return desktop.sessions() == 1; }));
    ASSERT_TRUE(desktop.show({200, 100, 50}));
    ASSERT_TRUE(until([&] { return shows(64, 48, 0xC86432FF); }))
        << capture->status().message;
  }

  PhFakeDesktop desktop;
  std::shared_ptr<PhScreenCaptureResource> capture =
      std::make_shared<PhScreenCaptureResource>();
};

} // namespace

TEST_F(PhScreenCaptureResourceTest, IsNeverAskedForByItself) {
  capture->enable();
  EXPECT_TRUE(until([&] {
    return capture->status().actions == std::vector<std::string>{"choose"};
  }));
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(desktop.timesAsked(), 0);
  EXPECT_EQ(capture->status().severity, PhSeverity::Info);
}

TEST_F(PhScreenCaptureResourceTest, WhatWasChosenArrivesAsPictures) {
  run();
  EXPECT_EQ(pixel(*last(), 0, 0), 0xFFFFFFFFu);
  EXPECT_EQ(capture->status().severity, PhSeverity::Ok);
  EXPECT_EQ(capture->status().message, "64 x 48");
  ASSERT_TRUE(desktop.show({1, 2, 3}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x010203FF); }));
}

TEST_F(PhScreenCaptureResourceTest, AWindowInALargerBufferIsTheWindowAlone) {
  run();
  ASSERT_TRUE(desktop.show({9, 8, 7, 10, 6, 20, 30}));
  ASSERT_TRUE(until([&] { return shows(20, 30, 0x090807FF); }));
  EXPECT_EQ(pixel(*last(), 0, 0), 0xFFFFFFFFu);
  EXPECT_EQ(pixel(*last(), 19, 29), 0x090807FFu);
}

TEST_F(PhScreenCaptureResourceTest, ACropShowsOnAScreenWhereNothingMoves) {
  run();
  capture->setCropLeft(4);
  capture->setCropBottom(8);
  ASSERT_TRUE(until([&] { return shows(60, 40, 0xC86432FF); }));
  capture->setCropLeft(0);
  capture->setCropBottom(0);
  ASSERT_TRUE(until([&] { return shows(64, 48, 0xC86432FF); }));
  EXPECT_EQ(pixel(*last(), 0, 0), 0xFFFFFFFFu);
}

TEST_F(PhScreenCaptureResourceTest, TheLastOfManyArrivesAtASlowRate) {
  run();
  capture->setMaxRate(4.0f);
  std::this_thread::sleep_for(100ms);
  const uint64_t before = count();
  for (int i = 1; i <= 20; ++i) {
    ASSERT_TRUE(desktop.show({static_cast<uint8_t>(i), 0, 0}));
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x140000FF); }));
  EXPECT_LE(count() - before, 4u);
}

TEST_F(PhScreenCaptureResourceTest, IsAskedForAgainWithoutThePerson) {
  run();
  capture->disable();
  EXPECT_TRUE(until([&] { return desktop.sessions() == 0; }));
  for (int again = 0; again < 2; ++again) {
    capture->enable();
    ASSERT_TRUE(until([&] { return desktop.sessions() == 1; }));
    ASSERT_TRUE(desktop.show({5, 5, 5}));
    ASSERT_TRUE(until([&] { return shows(64, 48, 0x050505FF); }));
    capture->disable();
  }
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, ThePointerIsAskedForOrNot) {
  run();
  EXPECT_EQ(desktop.cursorMode(), 2u);
  capture->setShowsCursor(false);
  EXPECT_TRUE(until([&] { return desktop.cursorMode() == 1; }));
  EXPECT_TRUE(until([&] { return desktop.sessions() == 1; }));
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, ACopyCapturesTheSameBesideIt) {
  run();
  const auto copy = std::make_shared<PhScreenCaptureResource>();
  copy->setChoice(capture->choice());
  copy->enable();
  EXPECT_TRUE(until([&] { return desktop.sessions() == 2; }));
  // What it was given is what the first is asked for with next.
  capture->disable();
  capture->enable();
  EXPECT_TRUE(until([&] { return desktop.sessions() == 2; }));
  EXPECT_EQ(desktop.timesAsked(), 1);
  copy->disable();
}

TEST_F(PhScreenCaptureResourceTest, CanBeChosenBeforeItIsUsed) {
  capture->choose();
  ASSERT_TRUE(until([&] { return !capture->isChoosing(); }));
  // And holds nothing until then.
  EXPECT_TRUE(until([&] { return desktop.sessions() == 0; }));
  capture->enable();
  ASSERT_TRUE(until([&] { return desktop.sessions() == 1; }));
  ASSERT_TRUE(desktop.show({200, 100, 50}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0xC86432FF); }));
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, WhereNothingIsRememberedItLastsAsItIs) {
  desktop.setRemembers(false);
  run();
  capture->disable();
  capture->enable();
  ASSERT_TRUE(desktop.show({5, 6, 7}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x050607FF); }))
      << capture->status().message;
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, ChoosingNothingLeavesWhatThereWas) {
  run();
  desktop.setPerson(PhFakeDesktop::Person::Cancels);
  capture->choose();
  ASSERT_TRUE(until([&] { return !capture->isChoosing(); }));
  EXPECT_EQ(desktop.timesAsked(), 2);
  ASSERT_TRUE(desktop.show({4, 4, 4}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x040404FF); }));
}

TEST_F(PhScreenCaptureResourceTest, EndedOnTheDesktopItStaysEnded) {
  run();
  desktop.endSessions();
  ASSERT_TRUE(until([&] {
    return capture->status().actions == std::vector<std::string>{"choose"};
  }));
  std::this_thread::sleep_for(1200ms); // past where a failure is tried again
  EXPECT_EQ(desktop.sessions(), 0);
  EXPECT_EQ(desktop.timesAsked(), 1);
  // Until it is chosen anew.
  capture->choose();
  ASSERT_TRUE(until([&] { return desktop.sessions() == 1; }));
  ASSERT_TRUE(desktop.show({4, 5, 6}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x040506FF); }));
}

TEST_F(PhScreenCaptureResourceTest, WhatIsForgottenIsNotCaptured) {
  run();
  capture->forget();
  EXPECT_TRUE(until([&] { return desktop.sessions() == 0; }));
  EXPECT_TRUE(until([&] {
    return capture->status().actions == std::vector<std::string>{"choose"};
  }));
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, GoesAwayAtOnceWhileThePersonThinks) {
  desktop.setPerson(PhFakeDesktop::Person::Thinks);
  capture->choose();
  ASSERT_TRUE(until([&] { return desktop.isAsking(); }));
  EXPECT_TRUE(capture->isChoosing());
  const auto before = Clock::now();
  capture = std::make_shared<PhScreenCaptureResource>();
  EXPECT_LT(Clock::now() - before, 500ms);
  // Its window goes with it.
  EXPECT_TRUE(until([&] { return !desktop.isAsking(); }));
}

#endif

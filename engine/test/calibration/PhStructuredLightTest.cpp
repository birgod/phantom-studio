#include <calibration/PhGrayCode.hpp>
#include <core/PhImage.hpp>
#include <device/sensor/PhSensor.hpp>
#include <device/sensor/PhSensors.hpp>
#include <math/PhVector.hpp>
#include <resource/calibration/PhStructuredLightResource.hpp>
#include <resource/calibration/PhTestPatternResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <iostream>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Stripes through a projector and a camera that are known to the test: where
// each camera pixel's light came from is written down before anything is
// decoded, and what is decoded has to come back to it.
namespace {

// Which projector pixel a point of the camera's picture sees. Negative: none.
using Sees = std::function<PhVector2f(float x, float y)>;

struct Room {
  int width = 640;
  int height = 360;
  float ambient = 12.0f;   // levels
  float strength = 190.0f; // of white, in levels
  float gamma = 1.0f;
  float noise = 0.0f;
  int inside = 4; // samples across a camera pixel, for what it averages over
};

// A homography with a gentle bulge, as a curved wall gives.
Sees curvedWall(float scale, float cx, float cy, float bulge = 0.0f) {
  return [=](float x, float y) {
    const float nx = x - 320.0f;
    const float ny = y - 180.0f;
    const float w = 1.0f + 0.00018f * nx - 0.00012f * ny;
    const float along = (nx + 0.08f * ny) / w;
    const float upDown = (ny - 0.05f * nx) / w;
    const float r = (nx * nx + ny * ny) / (320.0f * 320.0f);
    return PhVector2f(cx + scale * along * (1.0f + bulge * r),
                      cy + scale * upDown * (1.0f + bulge * r));
  };
}

// The picture through the camera, its pixels averaging what falls on them.
std::shared_ptr<PhImage> photograph(const PhImage &shown, const Sees &sees,
                                    const Room &room, std::mt19937 &random) {
  auto out =
      std::make_shared<PhImage>(room.width, room.height, PhPixelFormat::R8);
  std::normal_distribution<float> grain(0.0f, room.noise);
  const int kInside = room.inside;
  for (int y = 0; y < room.height; ++y)
    for (int x = 0; x < room.width; ++x) {
      float light = 0.0f;
      for (int sy = 0; sy < kInside; ++sy)
        for (int sx = 0; sx < kInside; ++sx) {
          const PhVector2f p = sees(x - 0.5f + (sx + 0.5f) / kInside,
                                    y - 0.5f + (sy + 0.5f) / kInside);
          const int px = static_cast<int>(std::lround(p.x()));
          const int py = static_cast<int>(std::lround(p.y()));
          if (px >= 0 && py >= 0 && px < shown.width() && py < shown.height())
            light +=
                shown.data()[(static_cast<size_t>(py) * shown.width() + px) *
                             4] /
                255.0f;
        }
      light /= static_cast<float>(kInside * kInside);
      float value = room.ambient + room.strength * std::pow(light, room.gamma);
      if (room.noise > 0.0f)
        value += grain(random);
      out->data()[static_cast<size_t>(y) * room.width + x] =
          static_cast<uint8_t>(std::clamp(value, 0.0f, 255.0f));
    }
  return out;
}

std::vector<std::shared_ptr<const PhImage>>
scanOf(const PhGrayCodeLayout &layout, const Sees &sees, const Room &room) {
  std::mt19937 random(7);
  std::vector<std::shared_ptr<const PhImage>> frames;
  for (int step = 0; step < layout.stepCount(); ++step)
    frames.push_back(
        photograph(*phDrawGrayCode(layout, step), sees, room, random));
  return frames;
}

struct Accuracy {
  double rms = 0.0;
  double worst = 0.0;
  size_t known = 0;
  size_t wanted = 0;
};

// Over the pixels whose light certainly came from the projector.
Accuracy accuracyOf(const PhGrayCodeMap &map, const PhGrayCodeLayout &layout,
                    const Sees &sees) {
  Accuracy result;
  double sum = 0.0;
  for (int y = 6; y < map.height - 6; ++y)
    for (int x = 6; x < map.width - 6; ++x) {
      const PhVector2f truth =
          sees(static_cast<float>(x), static_cast<float>(y));
      if (truth.x() < 8.0f || truth.y() < 8.0f ||
          truth.x() > layout.width - 9.0f || truth.y() > layout.height - 9.0f)
        continue;
      ++result.wanted;
      if (!map.isKnown(x, y))
        continue;
      ++result.known;
      const size_t i = static_cast<size_t>(y) * map.width + x;
      const double d = std::hypot(map.u[i] - truth.x(), map.v[i] - truth.y());
      sum += d * d;
      result.worst = std::max(result.worst, d);
    }
  if (result.known > 0)
    result.rms = std::sqrt(sum / static_cast<double>(result.known));
  return result;
}

PhGrayCodeLayout layoutOf(int width, int height) {
  PhGrayCodeLayout layout;
  layout.pictureWidth = layout.width = width;
  layout.pictureHeight = layout.height = height;
  return layout;
}

} // namespace

TEST(PhGrayCode, NeighboursDifferByOneBitAndItReadsBack) {
  for (int value = 0; value < 5000; ++value) {
    EXPECT_EQ(phGrayDecode(phGrayEncode(value)), value);
    const int changed = phGrayEncode(value) ^ phGrayEncode(value + 1);
    EXPECT_EQ(changed & (changed - 1), 0) << value;
  }
  EXPECT_EQ(phGrayCodeBits(1920), 11);
  EXPECT_EQ(phGrayCodeBits(1080), 11);
  EXPECT_EQ(phGrayCodeBits(1024), 10);
  EXPECT_EQ(phGrayCodeBits(1025), 11);
  EXPECT_EQ(phGrayCodeBits(1), 1);
}

TEST(PhGrayCode, TheSequenceGivesEveryPixelItsOwnCode) {
  PhGrayCodeLayout layout = layoutOf(70, 33);
  ASSERT_EQ(layout.stepCount(), 2 + 2 * (7 + 6));
  EXPECT_EQ(layout.step(0).kind, PhGrayCodeStepKind::Black);
  EXPECT_EQ(layout.step(1).kind, PhGrayCodeStepKind::White);
  EXPECT_EQ(layout.step(2).kind, PhGrayCodeStepKind::Column);
  EXPECT_EQ(layout.step(2).bit, 0);
  EXPECT_FALSE(layout.step(2).inverted);
  EXPECT_TRUE(layout.step(3).inverted);
  EXPECT_EQ(layout.step(16).kind, PhGrayCodeStepKind::Row);
  EXPECT_EQ(layout.step(16).bit, 0);
  EXPECT_EQ(layout.step(27).bit, 5);

  // Read straight off the pictures: each bit and its inverse are opposite, and
  // the bits spell out where the pixel is.
  std::vector<std::shared_ptr<PhImage>> pictures;
  for (int step = 0; step < layout.stepCount(); ++step)
    pictures.push_back(phDrawGrayCode(layout, step));
  const auto value = [&](int step, int x, int y) {
    return pictures[step]->data()[(y * 70 + x) * 4];
  };
  for (int y = 0; y < 33; ++y)
    for (int x = 0; x < 70; ++x) {
      EXPECT_EQ(value(0, x, y), 0);
      EXPECT_EQ(value(1, x, y), 255);
      int gray = 0;
      for (int bit = 0; bit < 7; ++bit) {
        EXPECT_NE(value(2 + 2 * bit, x, y), value(3 + 2 * bit, x, y));
        gray = (gray << 1) | (value(2 + 2 * bit, x, y) ? 1 : 0);
      }
      EXPECT_EQ(phGrayDecode(gray), x);
      gray = 0;
      for (int bit = 0; bit < 6; ++bit) {
        EXPECT_NE(value(16 + 2 * bit, x, y), value(17 + 2 * bit, x, y));
        gray = (gray << 1) | (value(16 + 2 * bit, x, y) ? 1 : 0);
      }
      EXPECT_EQ(phGrayDecode(gray), y);
    }
}

TEST(PhTestPattern, ShowsWhatItSaysPixelForPixel) {
  PhTestPatternResource pattern;
  EXPECT_EQ(pattern.getMinFilter(), PhTextureFilter::Nearest);
  EXPECT_EQ(pattern.getMagFilter(), PhTextureFilter::Nearest);
  pattern.setWidth(64);
  pattern.setHeight(32);

  const auto middle = [&] {
    return pattern.acquireImage()->data()[(16 * 64 + 32) * 4];
  };
  EXPECT_EQ(middle(), 0);
  pattern.setPattern(PhTestPatternKind::White);
  EXPECT_EQ(middle(), 255);

  pattern.setPattern(PhTestPatternKind::GrayCode);
  EXPECT_EQ(pattern.getStepCount(), 2 + 2 * (6 + 5));
  pattern.setStep(1000);
  EXPECT_EQ(pattern.getStep(), pattern.getStepCount() - 1);
  pattern.setStep(2);
  const auto first = pattern.acquireImage();
  EXPECT_EQ(first->width(), 64);
  EXPECT_EQ(first->data()[0], 0);          // left half dark on the coarsest bit
  EXPECT_EQ(first->data()[(32) * 4], 255); // right half light
  pattern.setStep(3);
  EXPECT_EQ(pattern.acquireImage()->data()[0], 255);

  // Asked again with nothing changed, the same picture.
  EXPECT_EQ(pattern.acquireImage(), pattern.acquireImage());
}

TEST(PhTestPattern, GoesThroughTheKindsAndTheSequence) {
  PhTestPatternResource pattern;
  pattern.setWidth(4);
  pattern.setHeight(4);
  const int steps = pattern.getStepCount();
  ASSERT_EQ(steps, 2 + 2 * (2 + 2));
  EXPECT_EQ(pattern.getPattern(), PhTestPatternKind::Black);
  pattern.next();
  EXPECT_EQ(pattern.getPattern(), PhTestPatternKind::White);
  pattern.next();
  EXPECT_EQ(pattern.getPattern(), PhTestPatternKind::GrayCode);
  EXPECT_EQ(pattern.getStep(), 0);
  for (int i = 0; i < steps - 1; ++i)
    pattern.next();
  EXPECT_EQ(pattern.getStep(), steps - 1);
  pattern.next();
  EXPECT_EQ(pattern.getPattern(), PhTestPatternKind::CircleGrid);
  pattern.previous();
  EXPECT_EQ(pattern.getPattern(), PhTestPatternKind::GrayCode);
  EXPECT_EQ(pattern.getStep(), steps - 1);
  pattern.setStep(0);
  pattern.previous();
  EXPECT_EQ(pattern.getPattern(), PhTestPatternKind::White);
  pattern.previous();
  pattern.previous();
  EXPECT_EQ(pattern.getPattern(), PhTestPatternKind::Color);
  pattern.previous();
  EXPECT_EQ(pattern.getPattern(), PhTestPatternKind::CircleGrid);
}

TEST(PhTestPattern, ColorFillsItsAreaWithTheColourSent) {
  PhTestPatternResource pattern;
  pattern.setWidth(8);
  pattern.setHeight(6);
  pattern.setArea(PhTestPatternArea::BottomRight);
  pattern.setPattern(PhTestPatternKind::Color);
  pattern.setColor(PhColor(1.0f, 0.5f, 0.0f));
  const auto image = pattern.acquireImage();
  ASSERT_NE(image, nullptr);
  const uint8_t *inside = image->data() + (4 * 8 + 6) * 4;
  EXPECT_EQ(inside[0], 255);
  EXPECT_EQ(inside[1], 128);
  EXPECT_EQ(inside[2], 0);
  const uint8_t *outside = image->data();
  EXPECT_EQ(outside[0], 0);
  EXPECT_EQ(outside[1], 0);
}

TEST(PhTestPattern, AnAreaIsAPartOfThePictureAndTheRestIsBlack) {
  PhTestPatternResource pattern;
  pattern.setWidth(100);
  pattern.setHeight(60);
  pattern.setPattern(PhTestPatternKind::White);
  pattern.setArea(PhTestPatternArea::BottomRight);
  const auto image = pattern.acquireImage();
  const auto at = [&](int x, int y) {
    return image->data()[(y * 100 + x) * 4];
  };
  EXPECT_EQ(at(49, 59), 0);
  EXPECT_EQ(at(50, 29), 0);
  EXPECT_EQ(at(50, 30), 255);
  EXPECT_EQ(at(99, 59), 255);
  const PhGrayCodeLayout layout = pattern.getLayout();
  EXPECT_EQ(layout.left, 50);
  EXPECT_EQ(layout.top, 30);
  EXPECT_EQ(layout.width, 50);
  EXPECT_EQ(layout.height, 30);
  EXPECT_EQ(layout.pictureWidth, 100);
}

TEST(PhTestPattern, CirclesReachTheEdgesOfTheirArea) {
  PhTestPatternResource pattern;
  pattern.setWidth(200);
  pattern.setHeight(100);
  pattern.setPattern(PhTestPatternKind::CircleGrid);
  pattern.setCircleColumns(5);
  pattern.setCircleRows(3);
  pattern.setCircleDiameter(20.0f);
  const auto at = [&](const std::shared_ptr<const PhImage> &image, int x,
                      int y) { return image->data()[(y * 200 + x) * 4]; };
  auto image = pattern.acquireImage();
  // The corner circles touch the sides, and between them it is dark.
  EXPECT_EQ(at(image, 10, 10), 255);
  EXPECT_EQ(at(image, 189, 89), 255);
  EXPECT_GT(at(image, 0, 10), 100);
  EXPECT_GT(at(image, 10, 0), 100);
  EXPECT_EQ(at(image, 0, 0), 0);
  EXPECT_EQ(at(image, 55, 30), 0);
  pattern.setDarkOnLight(true);
  image = pattern.acquireImage();
  EXPECT_EQ(at(image, 10, 10), 0);
  EXPECT_EQ(at(image, 0, 0), 255);
}

TEST(PhTestPattern, ItsSettingsSurviveAnAsset) {
  PhTestPatternResource pattern;
  pattern.setPattern(PhTestPatternKind::CircleGrid);
  pattern.setArea(PhTestPatternArea::TopRight);
  pattern.setWidth(1280);
  pattern.setHeight(800);
  pattern.setCircleColumns(9);
  pattern.setCircleRows(7);
  pattern.setCircleDiameter(31.0f);
  pattern.setDarkOnLight(true);
  PhTestPatternResource back;
  PhReflectionArchive::load(
      &back, back.getTypeInfo(),
      PhReflectionArchive::save(&pattern, pattern.getTypeInfo()));
  EXPECT_EQ(back.getPattern(), PhTestPatternKind::CircleGrid);
  EXPECT_EQ(back.getArea(), PhTestPatternArea::TopRight);
  EXPECT_EQ(back.getWidth(), 1280);
  EXPECT_EQ(back.getCircleColumns(), 9);
  EXPECT_FLOAT_EQ(back.getCircleDiameter(), 31.0f);
  EXPECT_TRUE(back.getDarkOnLight());
}

// The plain case: as many camera pixels as projector pixels, or about.
TEST(PhGrayCodeDecode, ComesBackToWhereTheLightCameFrom) {
  const PhGrayCodeLayout layout = layoutOf(800, 600);
  const Sees sees = curvedWall(1.1f, 400.0f, 300.0f);
  const Room room;
  const PhGrayCodeMap map =
      phDecodeGrayCode(layout, scanOf(layout, sees, room));
  ASSERT_TRUE(map.error.empty()) << map.error;
  EXPECT_EQ(map.projectorWidth, 800);
  EXPECT_EQ(map.columnStripe, 1);
  EXPECT_EQ(map.rowStripe, 1);
  const Accuracy a = accuracyOf(map, layout, sees);
  std::cout << "rms " << a.rms << " worst " << a.worst << " known " << a.known
            << " of " << a.wanted << "\n";
  EXPECT_GT(a.known, a.wanted * 95 / 100);
  EXPECT_LT(a.rms, 0.1);
  EXPECT_LT(a.worst, 0.5);
}

// What a real camera adds: grain, a curve, a lit room, a dim projector.
TEST(PhGrayCodeDecode, HoldsThroughGrainAndACurveAndARoom) {
  const PhGrayCodeLayout layout = layoutOf(800, 600);
  const Sees sees = curvedWall(1.1f, 400.0f, 300.0f, 0.04f);
  Room room;
  room.ambient = 40.0f;
  room.strength = 110.0f;
  room.gamma = 2.2f;
  room.noise = 3.0f;
  const PhGrayCodeMap map =
      phDecodeGrayCode(layout, scanOf(layout, sees, room));
  ASSERT_TRUE(map.error.empty()) << map.error;
  const Accuracy a = accuracyOf(map, layout, sees);
  std::cout << "rms " << a.rms << " worst " << a.worst << " known " << a.known
            << " of " << a.wanted << "\n";
  EXPECT_GT(a.known, a.wanted * 80 / 100);
  EXPECT_LT(a.rms, 0.5);
}

// A camera with far fewer pixels than the projector cannot see its finest
// stripes. It has to say so, stop short of them, and still get it right.
TEST(PhGrayCodeDecode, StopsAtTheStripesTheCameraCanSee) {
  const PhGrayCodeLayout layout = layoutOf(1920, 1200);
  const Sees sees = curvedWall(3.6f, 960.0f, 600.0f);
  Room room;
  room.inside = 8; // as a lens does; fewer and the fine stripes alias instead
  const PhGrayCodeMap map =
      phDecodeGrayCode(layout, scanOf(layout, sees, room));
  ASSERT_TRUE(map.error.empty()) << map.error;
  std::cout << "stripes " << map.columnStripe << " x " << map.rowStripe << "\n";
  EXPECT_GT(map.columnStripe, 1);
  EXPECT_GT(map.rowStripe, 1);
  const Accuracy a = accuracyOf(map, layout, sees);
  std::cout << "rms " << a.rms << " worst " << a.worst << " known " << a.known
            << " of " << a.wanted << "\n";
  EXPECT_GT(a.known, a.wanted * 90 / 100);
  EXPECT_LT(a.rms, 0.5);
}

// The other way: each projector pixel covers several camera pixels. A pixel
// could only say which stripe it is on; the edges say where in it.
TEST(PhGrayCodeDecode, IsFinerThanAStripe) {
  const PhGrayCodeLayout layout = layoutOf(256, 160);
  const Sees sees = curvedWall(0.33f, 128.0f, 80.0f);
  const PhGrayCodeMap map =
      phDecodeGrayCode(layout, scanOf(layout, sees, Room{}));
  ASSERT_TRUE(map.error.empty()) << map.error;
  EXPECT_EQ(map.columnStripe, 1);
  const Accuracy a = accuracyOf(map, layout, sees);
  std::cout << "rms " << a.rms << " worst " << a.worst << " known " << a.known
            << " of " << a.wanted << "\n";
  EXPECT_GT(a.known, a.wanted * 95 / 100);
  // Reading whole pixels would be off by 0.41 on average: 1 / sqrt(6).
  EXPECT_LT(a.rms, 0.05);
}

// The edge of a thing: light from far apart on the projector side by side in
// the camera. Nothing is said there rather than something wrong.
TEST(PhGrayCodeDecode, SaysNothingAcrossTheEdgeOfAThing) {
  const PhGrayCodeLayout layout = layoutOf(800, 600);
  const Sees wall = curvedWall(1.1f, 400.0f, 300.0f);
  const Sees sees = [wall](float x, float y) {
    PhVector2f p = wall(x, y);
    if (x > 320.0f)
      p.x() += 60.0f; // a step in depth, seen from the side
    return p;
  };
  const PhGrayCodeMap map =
      phDecodeGrayCode(layout, scanOf(layout, sees, Room{}));
  ASSERT_TRUE(map.error.empty()) << map.error;
  const Accuracy a = accuracyOf(map, layout, sees);
  std::cout << "rms " << a.rms << " worst " << a.worst << " known " << a.known
            << " of " << a.wanted << "\n";
  EXPECT_LT(a.worst, 1.5);
  EXPECT_LT(a.rms, 0.15);
  EXPECT_GT(a.known, a.wanted * 85 / 100);
  // Right beside the edge it says nothing.
  EXPECT_FALSE(map.isKnown(320, 180));
}

// Only part of the camera's picture has the projection in it.
TEST(PhGrayCodeDecode, OutsideTheProjectionNothingIsKnown) {
  const PhGrayCodeLayout layout = layoutOf(400, 300);
  const Sees sees = curvedWall(1.0f, 200.0f, 150.0f);
  const PhGrayCodeMap map =
      phDecodeGrayCode(layout, scanOf(layout, sees, Room{}));
  ASSERT_TRUE(map.error.empty()) << map.error;
  size_t outside = 0;
  size_t wrong = 0;
  for (int y = 0; y < map.height; ++y)
    for (int x = 0; x < map.width; ++x) {
      const PhVector2f t = sees(static_cast<float>(x), static_cast<float>(y));
      if (t.x() < -3.0f || t.y() < -3.0f || t.x() > 403.0f || t.y() > 303.0f) {
        ++outside;
        wrong += map.isKnown(x, y) ? 1 : 0;
      }
    }
  EXPECT_GT(outside, 10000u);
  EXPECT_EQ(wrong, 0u);
}

// Coded in one part of the picture, read in that part's own pixels.
TEST(PhGrayCodeDecode, AnAreaReadsInItsOwnPixels) {
  PhGrayCodeLayout layout;
  layout.pictureWidth = 1600;
  layout.pictureHeight = 1200;
  layout.left = 800;
  layout.top = 600;
  layout.width = 800;
  layout.height = 600;
  const Sees inArea = curvedWall(1.1f, 400.0f, 300.0f);
  // The camera sees the picture's whole, so the test's truth is by the area.
  const Sees sees = [inArea](float x, float y) {
    const PhVector2f p = inArea(x, y);
    return PhVector2f(p.x() + 800.0f, p.y() + 600.0f);
  };
  const PhGrayCodeMap map =
      phDecodeGrayCode(layout, scanOf(layout, sees, Room{}));
  ASSERT_TRUE(map.error.empty()) << map.error;
  EXPECT_EQ(map.projectorWidth, 800);
  const Accuracy a = accuracyOf(map, layout, inArea);
  EXPECT_LT(a.rms, 0.1);
  EXPECT_GT(a.known, a.wanted * 95 / 100);
}

TEST(PhGrayCodeDecode, SaysWhenThereIsNothingToRead) {
  const PhGrayCodeLayout layout = layoutOf(200, 100);
  // The camera is pointed elsewhere: every frame the same.
  auto still = std::make_shared<PhImage>(64, 48, PhPixelFormat::R8);
  still->fill(40, 40, 40, 255);
  std::vector<std::shared_ptr<const PhImage>> frames(
      static_cast<size_t>(layout.stepCount()), still);
  EXPECT_FALSE(phDecodeGrayCode(layout, frames).error.empty());
  frames.pop_back();
  EXPECT_FALSE(phDecodeGrayCode(layout, frames).error.empty());
}

// The whole loop on its own clock: a projector that shows each picture some
// time after being told, and a camera that reads at its own rate.
namespace {

class RoomCamera final : public PhSensorSourceResource {
public:
  RoomCamera(std::shared_ptr<PhTestPatternResource> pattern, Sees sees,
             double delay, Room room = {})
      : _pattern(std::move(pattern)), _sees(std::move(sees)), _delay(delay),
        _room(room) {
    setSensors({sensor});
  }
  ~RoomCamera() override { stop(); }

  void onEnable() override {
    ++started;
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void onDisable() override { stop(); }
  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      _thread.join();
    }
  }

  std::shared_ptr<PhCameraSensor> sensor =
      std::make_shared<PhCameraSensor>("Color");
  std::atomic<int> started{0};
  std::atomic<bool> lookingAway{false};

private:
  void run(std::stop_token stop) {
    using Clock = std::chrono::steady_clock;
    std::deque<std::pair<Clock::time_point, std::shared_ptr<const PhImage>>>
        sent;
    std::mt19937 random(11);
    while (!stop.stop_requested()) {
      const auto now = Clock::now();
      auto current = _pattern->acquireImage();
      if (sent.empty() || sent.back().second != current)
        sent.emplace_back(now, current);
      while (sent.size() > 1 &&
             std::chrono::duration<double>(now - sent[1].first).count() >=
                 _delay)
        sent.pop_front();
      std::shared_ptr<PhImage> gray;
      if (lookingAway) {
        gray = std::make_shared<PhImage>(_room.width, _room.height,
                                         PhPixelFormat::R8);
        gray->fill(40, 40, 40, 255);
      } else {
        gray = photograph(*sent.front().second, _sees, _room, random);
      }
      PhCameraFrame frame;
      frame.image = gray;
      sensor->publish(std::move(frame));
      std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
  }

  std::shared_ptr<PhTestPatternResource> _pattern;
  Sees _sees;
  double _delay;
  Room _room;
  std::jthread _thread;
};

struct Rig {
  std::shared_ptr<PhTestPatternResource> pattern =
      std::make_shared<PhTestPatternResource>();
  std::shared_ptr<RoomCamera> camera;
  PhStructuredLightResource scanner;
  Sees sees;

  explicit Rig(double delay, Room room = {}) {
    pattern->setWidth(256);
    pattern->setHeight(160);
    sees = curvedWall(0.33f, 128.0f, 80.0f);
    camera = std::make_shared<RoomCamera>(pattern, sees, delay, room);
    scanner.setCamera(PhRef<PhSensorSourceResource>(camera));
    scanner.setPattern(PhRef<PhTestPatternResource>(pattern));
  }
};

} // namespace

TEST(PhStructuredLight, FindsOutHowLongItTakesAndReadsTheRoom) {
  constexpr double kDelay = 0.1;
  Rig rig(kDelay);
  rig.pattern->setPattern(PhTestPatternKind::White);
  ASSERT_TRUE(rig.scanner.scanAndWait()) << rig.scanner.getStatus().message;
  EXPECT_FALSE(rig.scanner.isScanning());
  EXPECT_FLOAT_EQ(rig.scanner.getProgress(), 1.0f);
  std::cout << "measured " << rig.scanner.getMeasuredSettle() << " s; "
            << rig.scanner.getStatus().message << "\n";
  EXPECT_GE(rig.scanner.getMeasuredSettle(), kDelay);
  EXPECT_LT(rig.scanner.getMeasuredSettle(), kDelay + 1.5);

  const auto map = rig.scanner.getMap();
  ASSERT_NE(map, nullptr);
  const Accuracy a = accuracyOf(*map, rig.pattern->getLayout(), rig.sees);
  std::cout << "rms " << a.rms << " worst " << a.worst << " known " << a.known
            << " of " << a.wanted << "\n";
  EXPECT_GT(a.known, a.wanted * 95 / 100);
  EXPECT_LT(a.rms, 0.05);

  // It leaves the pattern as it found it, and lets go of the camera.
  EXPECT_EQ(rig.pattern->getPattern(), PhTestPatternKind::White);
  EXPECT_EQ(rig.camera->getEnableCount(), 0);
  // White, seen by the camera, is kept for finding things in.
  ASSERT_NE(rig.scanner.getWhiteFrame(), nullptr);
  EXPECT_GT(rig.scanner.getWhiteFrame()->data()[180 * 640 + 320], 150);
}

// Told to wait less than it takes, each picture is read as the one before. It
// must not pass for a good scan: this is what the measuring is for.
TEST(PhStructuredLight, ReadingTooSoonIsNotAGoodAnswer) {
  // The lag is wall-clock time: on a loaded machine one photograph can take
  // longer than a short lag and the scan catches up, so keep it long.
  Rig rig(1.0);
  rig.scanner.setSettle(0.001f);
  const bool worked = rig.scanner.scanAndWait();
  if (worked) {
    const auto map = rig.scanner.getMap();
    ASSERT_NE(map, nullptr);
    const Accuracy a = accuracyOf(*map, rig.pattern->getLayout(), rig.sees);
    std::cout << "too soon: rms " << a.rms << " known " << a.known << " of "
              << a.wanted << "\n";
    EXPECT_TRUE(a.rms > 1.0 || a.known < a.wanted / 2);
  } else {
    std::cout << "too soon: " << rig.scanner.getStatus().message << "\n";
  }
}

TEST(PhStructuredLight, SaysWhatIsMissing) {
  PhStructuredLightResource scanner;
  EXPECT_FALSE(scanner.scanAndWait());
  EXPECT_NE(scanner.getStatus().message.find("camera"), std::string::npos);

  Rig rig(0.0);
  rig.scanner.setPattern(PhRef<PhTestPatternResource>());
  EXPECT_FALSE(rig.scanner.scanAndWait());
  EXPECT_NE(rig.scanner.getStatus().message.find("Test Pattern"),
            std::string::npos);
}

TEST(PhStructuredLight, SaysWhenTheCameraSeesNoChange) {
  Rig rig(0.0);
  rig.camera->lookingAway = true;
  EXPECT_FALSE(rig.scanner.scanAndWait());
  EXPECT_NE(rig.scanner.getStatus().message.find("changed nothing"),
            std::string::npos)
      << rig.scanner.getStatus().message;
  EXPECT_EQ(rig.scanner.getMap(), nullptr);
  EXPECT_EQ(rig.camera->getEnableCount(), 0);
}

TEST(PhStructuredLight, CanBeStoppedAndPutsThePatternBack) {
  Rig rig(0.0);
  rig.pattern->setPattern(PhTestPatternKind::CircleGrid);
  rig.scanner.setSettle(0.05f);
  std::atomic<int> finished{0};
  std::atomic<bool> result{true};
  ASSERT_TRUE(rig.scanner.scan([&](bool worked) {
    result = worked;
    ++finished;
  }));
  EXPECT_FALSE(rig.scanner.scan()); // one at a time
  while (rig.scanner.getProgress() < 0.1f)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_EQ(rig.pattern->getPattern(), PhTestPatternKind::GrayCode);
  rig.scanner.cancelScan();
  while (!finished)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_FALSE(result);
  EXPECT_EQ(rig.pattern->getPattern(), PhTestPatternKind::CircleGrid);
  EXPECT_EQ(rig.scanner.getMap(), nullptr);
  EXPECT_EQ(rig.camera->getEnableCount(), 0);
}

// What is kept with the project is enough to answer from, opened again.
TEST(PhStructuredLight, WhatItFoundSurvivesAnAsset) {
  Rig rig(0.0);
  rig.scanner.setSettle(0.04f);
  ASSERT_TRUE(rig.scanner.scanAndWait()) << rig.scanner.getStatus().message;
  const PhProjectionSamples samples = rig.scanner.getSamples();
  ASSERT_TRUE(samples.isValid());
  EXPECT_EQ(samples.projectorWidth, 256);

  PhStructuredLightResource back;
  PhReflectionArchive::load(
      &back, back.getTypeInfo(),
      PhReflectionArchive::save(&rig.scanner, rig.scanner.getTypeInfo()));
  EXPECT_EQ(back.getSamples(), samples);
  EXPECT_EQ(back.getMap(), nullptr);

  // Between nodes, close to the truth.
  double sum = 0.0;
  int counted = 0;
  for (int y = 40; y < 320; y += 13)
    for (int x = 90; x < 550; x += 17) {
      PhVector2f found;
      if (!back.getSamples().at(static_cast<float>(x), static_cast<float>(y),
                                found))
        continue;
      const PhVector2f truth =
          rig.sees(static_cast<float>(x), static_cast<float>(y));
      sum += std::hypot(found.x() - truth.x(), found.y() - truth.y());
      ++counted;
    }
  ASSERT_GT(counted, 300);
  EXPECT_LT(sum / counted, 0.05);
  PhVector2f unused;
  EXPECT_FALSE(back.getSamples().at(-1.0f, 3.0f, unused));
}

// Looked at while it runs: the camera, then what it found.
TEST(PhStructuredLight, ShowsTheCameraAndThenWhatItFound) {
  Rig rig(0.0);
  rig.scanner.setSettle(0.04f);
  rig.scanner.enable();
  const auto picture = rig.scanner.find<PhCameraSensor>("Picture");
  ASSERT_NE(picture, nullptr);
  const auto waitFor = [&](auto condition) {
    for (int i = 0; i < 2000 && !condition(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return condition();
  };
  ASSERT_TRUE(waitFor([&] { return picture->frameCount() > 0; }));
  ASSERT_TRUE(rig.scanner.scanAndWait()) << rig.scanner.getStatus().message;
  const uint64_t after = picture->frameCount();
  ASSERT_TRUE(waitFor([&] { return picture->frameCount() > after + 1; }));
  const auto shown = picture->latest();
  ASSERT_NE(shown, nullptr);
  // Colours of the position, with the third channel steady where known.
  const uint8_t *p = shown->image->data() + (180 * 640 + 320) * 4;
  EXPECT_EQ(p[2], 64);
  EXPECT_NEAR(p[0], 128 * 255 / 255, 12);

  rig.scanner.setShowMap(false);
  const uint64_t now = picture->frameCount();
  ASSERT_TRUE(waitFor([&] { return picture->frameCount() > now + 1; }));
  EXPECT_EQ(picture->latest()->image->format(), PhPixelFormat::RGBA8);
  rig.scanner.disable();
  EXPECT_EQ(rig.camera->getEnableCount(), 0);
}

// A grid out of a scan, without a screen: where the corners of the picture go.
TEST(PhFitGrid, PutsEachNodeWhereTheCameraWillSeeItInPlace) {
  PhGrayCodeLayout layout;
  layout.pictureWidth = 200;
  layout.pictureHeight = 100;
  layout.left = 100;
  layout.top = 50;
  layout.width = 100;
  layout.height = 50;
  // A camera seeing the area at twice its size, not moved: pixel = 2 x area.
  PhGrayCodeMap map;
  map.width = 200;
  map.height = 100;
  map.projectorWidth = 100;
  map.projectorHeight = 50;
  map.u.resize(200 * 100);
  map.v.resize(200 * 100);
  for (int y = 0; y < 100; ++y)
    for (int x = 0; x < 200; ++x) {
      map.u[y * 200 + x] = 0.5f * x;
      map.v[y * 200 + x] = 0.5f * y;
    }
  const PhProjectionSamples samples = phSampleProjection(map, layout, 4);
  const auto grid = phFitGridToProjection(
      samples, PhVector4f(40.0f, 20.0f, 80.0f, 40.0f), 3, 2);
  ASSERT_EQ(grid.size(), 6u);
  const auto expect = [](const PhVector2f &got, float u, float v) {
    // Half a pixel in: a pixel's middle is a pixel index and a half from its
    // edge. y counts up from the bottom of the picture.
    EXPECT_NEAR(got.x(), (u + 100.0f + 0.5f) / 200.0f, 1e-4f);
    EXPECT_NEAR(got.y(), 1.0f - (v + 50.0f + 0.5f) / 100.0f, 1e-4f);
  };
  expect(grid[0], 20.0f, 30.0f); // bottom left, the camera's lower
  expect(grid[2], 60.0f, 30.0f);
  expect(grid[3], 20.0f, 10.0f); // top left
  expect(grid[5], 60.0f, 10.0f);
}

TEST(PhFitGrid, CarriesOnPastWhatItKnowsAndSaysWhenItKnowsNothing) {
  PhProjectionSamples samples;
  samples.width = 101;
  samples.height = 101;
  samples.projectorWidth = samples.pictureWidth = 100;
  samples.projectorHeight = samples.pictureHeight = 100;
  samples.spacing = 10;
  samples.values.assign(11 * 11 * 2, -1.0f);
  EXPECT_TRUE(phFitGridToProjection(samples, PhVector4f::Zero(), 3, 3).empty());

  // The left half known: u = 0.8x, v = 0.8y.
  for (int row = 0; row < 11; ++row)
    for (int column = 0; column < 6; ++column) {
      samples.values[(row * 11 + column) * 2] = 8.0f * column;
      samples.values[(row * 11 + column) * 2 + 1] = 8.0f * row;
    }
  // Asked for the whole of the camera's picture: the right half carried on.
  const auto grid = phFitGridToProjection(
      samples, PhVector4f(0.0f, 0.0f, 100.0f, 100.0f), 5, 5);
  ASSERT_EQ(grid.size(), 25u);
  // Where it is known...
  EXPECT_NEAR(grid[12].x(), (40.0f + 0.5f) / 100.0f, 1e-4f);
  // ...and where it is not, along the same slope.
  EXPECT_NEAR(grid[14].x(), (80.0f + 0.5f) / 100.0f, 1e-3f);
  EXPECT_NEAR(grid[13].x(), (60.0f + 0.5f) / 100.0f, 1e-3f);
}

// Two cameras watch one scan: each reads what it sees, and the slower one sets
// how long every step waits.
TEST(PhStructuredLight, OtherCamerasReadTheSameScanAtOnce) {
  Rig rig(0.05);
  const Sees otherSees = curvedWall(0.30f, 120.0f, 84.0f, 0.05f);
  auto other = std::make_shared<RoomCamera>(rig.pattern, otherSees, 0.25);
  rig.scanner.setOtherCameras({other});
  ASSERT_TRUE(rig.scanner.scanAndWait()) << rig.scanner.getStatus().message;
  std::cout << rig.scanner.getStatus().message << "\n";
  EXPECT_GE(rig.scanner.getMeasuredSettle(), 0.25f);
  EXPECT_NE(rig.scanner.getStatus().message.find("Other camera 1 read"),
            std::string::npos);

  const auto others = rig.scanner.getOtherSamples();
  ASSERT_EQ(others.size(), 1u);
  ASSERT_TRUE(others[0].isValid());
  EXPECT_EQ(rig.scanner.getSamplesOf(1), others[0]);
  EXPECT_EQ(rig.scanner.getSamplesOf(0), rig.scanner.getSamples());
  EXPECT_FALSE(rig.scanner.getSamplesOf(2).isValid());
  double sum = 0.0;
  int counted = 0;
  for (int y = 40; y < 320; y += 13)
    for (int x = 90; x < 550; x += 17) {
      PhVector2f found;
      if (!others[0].at(static_cast<float>(x), static_cast<float>(y), found))
        continue;
      const PhVector2f truth =
          otherSees(static_cast<float>(x), static_cast<float>(y));
      sum += std::hypot(found.x() - truth.x(), found.y() - truth.y());
      ++counted;
    }
  ASSERT_GT(counted, 300);
  EXPECT_LT(sum / counted, 0.05);
  // Both are let go of.
  EXPECT_EQ(other->getEnableCount(), 0);
  EXPECT_EQ(rig.camera->getEnableCount(), 0);

  // What they read is kept with the project.
  PhStructuredLightResource back;
  PhReflectionArchive::load(
      &back, back.getTypeInfo(),
      PhReflectionArchive::save(&rig.scanner, rig.scanner.getTypeInfo()));
  ASSERT_EQ(back.getOtherSamples().size(), 1u);
  EXPECT_EQ(back.getOtherSamples()[0], others[0]);
}

TEST(PhStructuredLight, SaysWhichOtherCameraSeesNothing) {
  Rig rig(0.02);
  auto other = std::make_shared<RoomCamera>(rig.pattern, rig.sees, 0.02);
  other->lookingAway = true;
  rig.scanner.setOtherCameras({other});
  EXPECT_FALSE(rig.scanner.scanAndWait());
  EXPECT_NE(rig.scanner.getStatus().message.find("other camera 1"),
            std::string::npos)
      << rig.scanner.getStatus().message;
  EXPECT_EQ(other->getEnableCount(), 0);
}

// What a picture comes to as numbers: how much of it is how bright, how fine
// what is in it is and which way it runs, and the nodes that say so.

#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <cv/PhPictureMeasure.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/image/PhImageMeasureNodes.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <numeric>

#include <gtest/gtest.h>

namespace {

std::shared_ptr<PhImage> drawn(int width, int height,
                               const std::function<PhColor(int, int)> &color) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      image->setPixel(x, y, color(x, y));
  return image;
}

PhColor grey(double level) {
  const auto value = static_cast<float>(level);
  return PhColor(value, value, value, 1.0f);
}

std::shared_ptr<PhImage> numbers(int width, int height,
                                 const std::function<float(int, int)> &level) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::R32F);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const float value = level(x, y);
      std::memcpy(image->data() + (y * width + x) * sizeof(float), &value,
                  sizeof(float));
    }
  return image;
}

// `count` waves along the longer side, going `degrees` counterclockwise.
std::shared_ptr<PhImage> waves(int width, int height, double count,
                               double degrees, double height0 = 0.4) {
  const double angle = degrees * std::numbers::pi / 180.0;
  const double longer = std::max(width, height);
  return numbers(width, height, [=](int x, int y) {
    const double along =
        (x * std::cos(angle) - y * std::sin(angle)) / longer * count;
    return static_cast<float>(
        0.5 + height0 * std::sin(2.0 * std::numbers::pi * along));
  });
}

double sumOf(const std::vector<double> &numbers) {
  return std::accumulate(numbers.begin(), numbers.end(), 0.0);
}

} // namespace

TEST(PhPictureHistogramTest, SaysHowMuchIsHowBright) {
  // A quarter black, a quarter red, half at 0.6.
  const auto image = drawn(8, 8, [](int x, int y) {
    return x >= 4   ? grey(0.6)
           : y >= 4 ? grey(0.0)
                    : PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  });
  const auto histogram = phPictureHistogram(*image, {.steps = 10});
  ASSERT_TRUE(histogram.isValid);
  const auto &[brightness, red, green, blue] = histogram.shares;
  for (const auto &shares : histogram.shares) {
    ASSERT_EQ(shares.size(), 10u);
    EXPECT_NEAR(sumOf(shares), 1.0, 1e-9);
  }
  EXPECT_NEAR(brightness[0], 0.25, 1e-9);
  EXPECT_NEAR(brightness[2], 0.25, 1e-9) << "red is 0.21 bright";
  EXPECT_NEAR(brightness[6], 0.5, 1e-9);
  EXPECT_NEAR(red[9], 0.25, 1e-9) << "1 is in the last";
  EXPECT_NEAR(green[0], 0.5, 1e-9);
  EXPECT_NEAR(blue[6], 0.5, 1e-9);
  EXPECT_NEAR(histogram.color.r, 0.55f, 1e-5f);
  EXPECT_NEAR(histogram.color.g, 0.3f, 1e-5f);
  EXPECT_NEAR(histogram.mean, 0.2126 * 0.25 + 0.3, 1e-5);
  EXPECT_NEAR(histogram.darkest, 0.0, 1e-3);
  EXPECT_NEAR(histogram.brightest, 0.6, 1e-3);
}

TEST(PhPictureHistogramTest, GivesTheLevelsOfARamp) {
  const auto ramp =
      numbers(1000, 4, [](int x, int) { return (x + 0.5f) / 1000.0f; });
  const auto histogram =
      phPictureHistogram(*ramp, {.steps = 4, .ignored = 0.1});
  for (const double share : histogram.shares[0])
    EXPECT_NEAR(share, 0.25, 0.002);
  EXPECT_NEAR(histogram.mean, 0.5, 0.002);
  EXPECT_NEAR(histogram.median, 0.5, 0.002);
  EXPECT_NEAR(histogram.darkest, 0.1, 0.002);
  EXPECT_NEAR(histogram.brightest, 0.9, 0.002);
  EXPECT_NEAR(histogram.contrast, 1.0 / std::sqrt(12.0), 0.002);
  const auto all = phPictureHistogram(*ramp, {.ignored = 0.0});
  EXPECT_NEAR(all.darkest, 0.0, 0.002);
  EXPECT_NEAR(all.brightest, 1.0, 0.002);
}

TEST(PhPictureHistogramTest, ReadsNumbersInARangeOfTheirOwn) {
  const float none = std::numeric_limits<float>::quiet_NaN();
  const auto depth = numbers(100, 1, [&](int x, int) {
    return x < 20 ? none : x < 60 ? 2.5f : x < 80 ? 9.0f : -1.0f;
  });
  const auto histogram = phPictureHistogram(
      *depth, {.steps = 4, .lowest = 0.0, .highest = 4.0, .ignored = 0.0});
  EXPECT_NEAR(histogram.shares[0][2], 0.5, 1e-9);
  EXPECT_NEAR(histogram.shares[0][3], 0.25, 1e-9) << "what is beyond";
  EXPECT_NEAR(histogram.shares[0][0], 0.25, 1e-9);
  EXPECT_NEAR(histogram.median, 2.5, 0.01);
  EXPECT_EQ(histogram.darkest, -1.0);
  EXPECT_EQ(histogram.brightest, 9.0);
}

TEST(PhPictureHistogramTest, WhatIsSeeThroughDoesNotCount) {
  const auto image = drawn(10, 1, [](int x, int) {
    return x < 5 ? grey(0.8) : PhColor(0.0f, 0.0f, 0.0f, 0.0f);
  });
  EXPECT_NEAR(phPictureHistogram(*image, {}).mean, 0.8, 1e-5);
  const auto empty =
      drawn(4, 4, [](int, int) { return PhColor(1.0f, 1.0f, 1.0f, 0.0f); });
  const auto nothing = phPictureHistogram(*empty, {});
  EXPECT_FALSE(nothing.isValid);
  EXPECT_EQ(sumOf(nothing.shares[0]), 0.0);
  EXPECT_FALSE(phPictureHistogram(PhImage(), {}).isValid);
}

TEST(PhPictureHistogramTest, ChannelsAreInTheirPlacesInEveryFormat) {
  const auto color = [](int, int) { return PhColor(0.8f, 0.4f, 0.2f, 1.0f); };
  for (const PhPixelFormat format :
       {PhPixelFormat::RGB8, PhPixelFormat::RGBA8, PhPixelFormat::BGR8,
        PhPixelFormat::BGRA8}) {
    const auto image = PhImageOps::convert(*drawn(4, 4, color), format);
    ASSERT_TRUE(image) << static_cast<int>(format);
    const auto histogram = phPictureHistogram(*image, {});
    EXPECT_NEAR(histogram.color.r, 0.8f, 0.003f) << static_cast<int>(format);
    EXPECT_NEAR(histogram.color.b, 0.2f, 0.003f) << static_cast<int>(format);
  }
  // What a decoder hands out for the GPU: white in full range.
  PhImage video(16, 16, PhPixelFormat::NV12);
  video.setYuvEncoding({.fullRange = true});
  std::memset(video.data(), 255, 256);
  std::memset(video.data() + 256, 128, 128);
  EXPECT_NEAR(phPictureHistogram(video, {}).mean, 1.0, 0.01);
}

// A wave is in its band, as high as it is, whatever the picture's shape. Across
// a side with few of them, a little is in the bands beside it.
TEST(PhPictureSpectrumTest, AWaveIsInItsBand) {
  PhPictureSpectrumMeter meter;
  for (const auto &[width, height] :
       {std::pair(256, 256), std::pair(1280, 720), std::pair(400, 900)})
    for (const auto &[count, band] :
         {std::pair(6.0, 2), std::pair(24.0, 4), std::pair(48.0, 5)}) {
      const auto spectrum =
          meter.measure(*waves(width, height, count, 30.0), 256, false);
      ASSERT_TRUE(spectrum.isValid);
      ASSERT_EQ(spectrum.bands.size(), 7u);
      for (int i = 0; i < 7; ++i)
        EXPECT_NEAR(spectrum.bands[static_cast<size_t>(i)],
                    i == band ? 0.4 / std::sqrt(2.0) : 0.0, 0.07)
            << width << "x" << height << ", " << count << " waves, band " << i;
      EXPECT_NEAR(spectrum.fineness, band / 6.0, 0.02);
      EXPECT_EQ(spectrum.image, nullptr);
    }
}

TEST(PhPictureSpectrumTest, KnowsWhichWayLinesRun) {
  PhPictureSpectrumMeter meter;
  for (const auto &[width, height] :
       {std::pair(300, 300), std::pair(1280, 720)})
    for (const double way : {0.0, 30.0, 90.0, 135.0}) {
      const auto spectrum =
          meter.measure(*waves(width, height, 20.0, way), 256, false);
      // Lines go across the way the wave does; 0 and 180 are one way.
      const double off = std::remainder(spectrum.angle - (way + 90.0), 180.0);
      EXPECT_NEAR(off, 0.0, 1.0) << way << " of " << width << "x" << height;
      EXPECT_GE(spectrum.angle, 0.0);
      EXPECT_LT(spectrum.angle, 180.0);
      EXPECT_GT(spectrum.directed, 0.95);
    }
  // Rings run every way.
  const auto rings = numbers(256, 256, [](int x, int y) {
    return 0.5f + 0.4f * std::sin(std::hypot(x - 128.0f, y - 128.0f) * 0.5f);
  });
  EXPECT_LT(meter.measure(*rings, 256, false).directed, 0.05);
}

// A pattern finer than there is room for is grey, and no coarse pattern.
TEST(PhPictureSpectrumTest, WhatIsTooFineIsNotTakenForCoarse) {
  PhPictureSpectrumMeter meter;
  const auto board = numbers(
      1024, 1024, [](int x, int y) { return (x + y) % 2 ? 1.0f : 0.0f; });
  const auto spectrum = meter.measure(*board, 256, false);
  EXPECT_LT(sumOf(spectrum.bands), 0.01);
}

TEST(PhPictureSpectrumTest, AFlatOrTinyPictureHasNothing) {
  PhPictureSpectrumMeter meter;
  for (const auto &image :
       {numbers(200, 100, [](int, int) { return 0.7f; }),
        numbers(3, 3, [](int x, int) { return static_cast<float>(x); })}) {
    const auto spectrum = meter.measure(*image, 64, true);
    ASSERT_EQ(spectrum.bands.size(), 5u);
    EXPECT_NEAR(sumOf(spectrum.bands), 0.0, 1e-4);
    EXPECT_EQ(spectrum.fineness, 0.0);
    EXPECT_EQ(spectrum.directed, 0.0);
  }
  EXPECT_FALSE(meter.measure(PhImage(), 64, true).isValid);
}

// Each wave is a pair of dots, as far out as it is fine, the way it goes.
TEST(PhPictureSpectrumTest, IsDrawnWithTheCoarsestInTheMiddle) {
  PhPictureSpectrumMeter meter;
  const auto spectrum =
      meter.measure(*waves(128, 128, 16.0, 0.0, 0.5), 128, true);
  ASSERT_TRUE(spectrum.image);
  ASSERT_EQ(spectrum.image->width(), 128);
  EXPECT_NEAR(spectrum.image->getPixel(64 + 16, 64).r, 1.0f, 0.01f);
  EXPECT_NEAR(spectrum.image->getPixel(64 - 16, 64).r, 1.0f, 0.01f);
  EXPECT_LT(spectrum.image->getPixel(64, 64 + 16).r, 0.2f);
  EXPECT_LT(spectrum.image->getPixel(100, 90).r, 0.2f);
}

TEST(PhImageMeasureNodesTest, TheHistogramIsNamedAfterItsLevels) {
  PhImageHistogramNode node;
  node.setSteps(4);
  node.findInput("image")->setValue(
      PhVariant(drawn(16, 16, [](int, int) { return grey(0.4); })));
  node.process();
  const auto shares =
      node.findOutput("brightness")->value().getAs<PhChannels>();
  ASSERT_TRUE(shares);
  EXPECT_EQ(*shares->names(),
            (PhChannels::Names{"0.125", "0.375", "0.625", "0.875"}));
  EXPECT_NEAR(*shares->value("0.375"), 1.0, 1e-9);
  EXPECT_NEAR(node.findOutput("mean")->value().toDouble(), 0.4, 0.001);
  const auto color = node.findOutput("color")->value().getAs<PhColor>();
  ASSERT_TRUE(color);
  EXPECT_NEAR(color->g, 0.4f, 0.001f);
  const auto bars = node.findOutput("image")->value().getAs<PhImage>();
  ASSERT_TRUE(bars);
  EXPECT_GT(bars->getPixel(90, 5).r, 0.8f);
  EXPECT_LT(bars->getPixel(30, 120).r, 0.2f);
  node.findInput("image")->setValue(PhVariant());
  node.process();
  EXPECT_FALSE(node.findOutput("brightness")->value().getAs<PhChannels>());
  EXPECT_FALSE(node.findOutput("image")->value().getAs<PhImage>());
}

TEST(PhImageMeasureNodesTest, TheSpectrumIsNamedAfterItsWaves) {
  PhImageSpectrumNode node;
  node.setResolution(100);
  EXPECT_EQ(node.resolution(), 64);
  node.findInput("image")->setValue(PhVariant(waves(300, 200, 12.0, 90.0)));
  node.process();
  const auto bands = node.findOutput("bands")->value().getAs<PhChannels>();
  ASSERT_TRUE(bands);
  EXPECT_EQ(*bands->names(), (PhChannels::Names{"1", "2", "4", "8", "16"}));
  EXPECT_NEAR(*bands->value("8"), 0.28, 0.03);
  EXPECT_NEAR(std::remainder(node.findOutput("angle")->value().toDouble(), 180),
              0.0, 1.0);
  EXPECT_TRUE(node.findOutput("image")->value().getAs<PhImage>());
}

// Asked for every frame of a video. How long that takes is printed; the limit
// is only for what is wrong by far.
TEST(PhPictureMeasureTest, KeepsUpWithAVideo) {
  const auto frame = drawn(1920, 1080, [](int x, int y) {
    return grey(((x * 7 + y * 13) % 256) / 255.0);
  });
  PhPictureSpectrumMeter meter;
  const auto timed = [](const char *what, const std::function<void()> &run) {
    run();
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 10; ++i)
      run();
    const double each = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - start)
                            .count() /
                        10.0;
    printf("%s: %.2f ms\n", what, each);
    EXPECT_LT(each, 500.0) << what;
  };
  timed("histogram", [&] { phPictureHistogram(*frame, {}); });
  timed("spectrum 256", [&] { meter.measure(*frame, 256, true); });
  timed("spectrum 512", [&] { meter.measure(*frame, 512, true); });
}

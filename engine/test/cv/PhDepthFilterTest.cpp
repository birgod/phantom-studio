#include <core/PhFrameStamp.hpp>
#include <cv/PhDepthFilter.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <resource/cv/PhDepthFilterResource.hpp>

#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

#include <gtest/gtest.h>

namespace {

constexpr int kWidth = 40;
constexpr int kHeight = 30;

PhImage depthOf(const std::function<float(int, int)> &at) {
  PhImage image(kWidth, kHeight, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(image.data());
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x)
      values[y * kWidth + x] = at(x, y);
  return image;
}

float valueAt(const PhImage &image, int x, int y) {
  return reinterpret_cast<const float *>(image.data())[y * kWidth + x];
}

bool waitFor(const std::function<bool()> &done) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < until) {
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

class FakeDepthCamera final : public PhSensorSourceResource {
public:
  FakeDepthCamera() { setSensors({depth}); }
  std::shared_ptr<PhDepthSensor> depth =
      std::make_shared<PhDepthSensor>("Depth");
};

} // namespace

// A box at 1 m in front of a wall at 2 m, with the column on its edge read
// halfway between: those readings go, both surfaces stay to their edges.
TEST(PhDepthFilter, DropsReadingsHangingBetweenSurfaces) {
  const PhImage depth = depthOf([](int x, int) {
    return x < 20 ? 1.0f : x == 20 ? 1.5f : 2.0f;
  });
  const auto out = phRemoveFlyingPixels(depth, 3, 0.03f);
  ASSERT_TRUE(out);
  for (int y = 0; y < kHeight; ++y) {
    EXPECT_EQ(valueAt(*out, 20, y), 0.0f) << y;
    EXPECT_EQ(valueAt(*out, 19, y), 1.0f) << y;
    EXPECT_EQ(valueAt(*out, 21, y), 2.0f) << y;
  }
  EXPECT_EQ(valueAt(*out, 0, 0), 1.0f) << "a corner has 3 neighbours";
}

TEST(PhDepthFilter, SteadiesNoiseButFollowsWhatMoves) {
  PhDepthFilter filter;
  PhDepthFilterOptions options;
  options.minSupport = 0;
  options.smoothing = 0.2f;
  std::mt19937 random(7);
  std::normal_distribution<float> noise(0.0f, 0.005f);
  double rawSpread = 0, filteredSpread = 0;
  for (int frame = 0; frame < 60; ++frame) {
    const float raw = 1.0f + noise(random);
    const auto out =
        filter.filter(depthOf([&](int, int) { return raw; }), options);
    if (frame >= 20) {
      rawSpread += std::abs(raw - 1.0f);
      filteredSpread += std::abs(valueAt(*out, 5, 5) - 1.0f);
    }
  }
  EXPECT_LT(filteredSpread, rawSpread * 0.6);

  // Something steps 30 cm nearer: taken at once, not eased in.
  const auto moved =
      filter.filter(depthOf([](int, int) { return 0.7f; }), options);
  EXPECT_FLOAT_EQ(valueAt(*moved, 5, 5), 0.7f);
}

TEST(PhDepthFilter, HoldsADropoutForAFewFrames) {
  PhDepthFilter filter;
  PhDepthFilterOptions options;
  options.minSupport = 0;
  options.holdFrames = 2;
  filter.filter(depthOf([](int, int) { return 1.0f; }), options);
  const auto hole = [](int x, int y) {
    return x == 10 && y == 10 ? 0.0f : 1.0f;
  };
  EXPECT_FLOAT_EQ(valueAt(*filter.filter(depthOf(hole), options), 10, 10),
                  1.0f);
  EXPECT_FLOAT_EQ(valueAt(*filter.filter(depthOf(hole), options), 10, 10),
                  1.0f);
  EXPECT_EQ(valueAt(*filter.filter(depthOf(hole), options), 10, 10), 0.0f);
}

TEST(PhDepthFilterResource, PublishesTheCamerasDepthCleaned) {
  auto camera = std::make_shared<FakeDepthCamera>();
  PhMatrix4f pose = PhMatrix4f::Identity();
  pose(0, 3) = 0.25f;
  camera->depth->setToDevice(pose);

  PhDepthFilterResource filter;
  filter.setSource(camera);
  filter.enable();
  auto out = filter.find<PhDepthSensor>();
  ASSERT_TRUE(out);

  PhDepthFrame frame;
  frame.intrinsics.fx = 300.0f;
  frame.depth = std::make_shared<PhImage>(depthOf([](int x, int) {
    return x == 20 ? 1.5f : x < 20 ? 1.0f : 2.0f;
  }));
  ASSERT_TRUE(waitFor([&] {
    camera->depth->publish(frame);
    return out->latest() != nullptr;
  }));
  const auto filtered = out->latest();
  EXPECT_FLOAT_EQ(filtered->intrinsics.fx, 300.0f);
  EXPECT_EQ(valueAt(*filtered->depth, 20, 5), 0.0f);
  EXPECT_EQ(valueAt(*filtered->depth, 19, 5), 1.0f);
  EXPECT_TRUE(out->toDevice().isApprox(pose));
  EXPECT_TRUE(filter.isStreaming());
  filter.disable();
}

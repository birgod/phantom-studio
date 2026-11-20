#include "PhRtabmapSlam.hpp"

#include <core/PhImage.hpp>
#include <cv/PhSlamMap.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <numbers>

// RTAB-Map driven the way the SLAM asset drives it, on a camera moving round a
// box room whose walls are a chequer of grey levels: what it says of where
// the camera went is checked against where it went, in the engine's axes.
namespace {

constexpr float kHalf = 2.0f;
constexpr float kCeiling = 2.5f;
constexpr int kWidth = 320;
constexpr int kHeight = 240;

PhMatrix4f poseAt(float x, float y, float z, float yawDegrees) {
  const float yaw = yawDegrees * std::numbers::pi_v<float> / 180.0f;
  PhMatrix4f pose = PhMatrix4f::Identity();
  pose(0, 0) = std::cos(yaw);
  pose(0, 2) = std::sin(yaw);
  pose(2, 0) = -std::sin(yaw);
  pose(2, 2) = std::cos(yaw);
  pose(0, 3) = x;
  pose(1, 3) = y;
  pose(2, 3) = z;
  return pose;
}

PhCameraIntrinsics intrinsics() {
  return PhCameraIntrinsics::fromFovY(kWidth, kHeight, 1.0f);
}

// A grey level per 10 cm square of a surface, the same wherever it is seen
// from.
uint8_t chequer(int axis, float u, float v) {
  const auto i = static_cast<int64_t>(std::floor(u * 10.0f));
  const auto j = static_cast<int64_t>(std::floor(v * 10.0f));
  uint64_t h = static_cast<uint64_t>(i * 73856093 ^ j * 19349663 ^
                                     (axis + 1) * 83492791);
  h ^= h >> 13;
  h *= 0x5bd1e995;
  h ^= h >> 15;
  return static_cast<uint8_t>(40 + h % 200);
}

PhSlamFrame frameAt(const PhMatrix4f &pose, int64_t timeNs) {
  const PhCameraIntrinsics k = intrinsics();
  auto depth = std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::R32F);
  auto color = std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGB8);
  auto *metres = reinterpret_cast<float *>(depth->data());
  const float lo[3] = {-kHalf, 0.0f, -kHalf};
  const float hi[3] = {kHalf, kCeiling, kHalf};
  for (int v = 0; v < kHeight; ++v)
    for (int u = 0; u < kWidth; ++u) {
      const float d[3] = {(u + 0.5f - k.cx) / k.fx, -(v + 0.5f - k.cy) / k.fy,
                          1.0f};
      float dir[3], from[3];
      for (int r = 0; r < 3; ++r) {
        dir[r] = pose(r, 0) * d[0] + pose(r, 1) * d[1] + pose(r, 2) * d[2];
        from[r] = pose(r, 3);
      }
      float nearest = 1e9f;
      int hit = 0;
      for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(dir[axis]) < 1e-6f)
          continue;
        const float wall = dir[axis] > 0 ? hi[axis] : lo[axis];
        const float t = (wall - from[axis]) / dir[axis];
        if (t < nearest) {
          nearest = t;
          hit = axis;
        }
      }
      metres[v * kWidth + u] = nearest;
      float p[3];
      for (int r = 0; r < 3; ++r)
        p[r] = from[r] + dir[r] * nearest;
      const uint8_t grey = chequer(hit, p[(hit + 1) % 3], p[(hit + 2) % 3]);
      uint8_t *px = color->data() + (v * kWidth + u) * 3;
      px[0] = px[1] = px[2] = grey;
    }
  PhSlamFrame frame;
  frame.timeNs = timeNs;
  frame.depth = depth;
  frame.color = color;
  frame.intrinsics = k;
  return frame;
}

float offTheRoom(const PhVector3f &p) {
  return std::min({std::abs(std::abs(p.x()) - kHalf),
                   std::abs(std::abs(p.z()) - kHalf), std::abs(p.y()),
                   std::abs(p.y() - kCeiling)});
}

} // namespace

TEST(PhantomRTABMap, FollowsTheCameraRoundTheRoomInSceneAxes) {
  PhRtabmapSlamProvider provider;
  std::string error;
  PhSlamSettings settings;
  settings.maxDepth = 6.0f;
  auto session = provider.createSession(settings, error);
  ASSERT_TRUE(session) << error;

  // A metre on and a little up, turning 20 degrees, at 30 frames a second.
  // RTAB-Map's map starts where the camera started: truth is relative to that.
  const PhMatrix4f start = poseAt(-0.5f, 1.2f, -0.6f, 10.0f);
  PhSlamMap map({.resolution = 0.05f, .maxDepth = 6.0f});
  PhMatrix4f last = PhMatrix4f::Identity();
  int lost = 0;
  constexpr int kFrames = 60;
  for (int i = 0; i < kFrames; ++i) {
    const float t = static_cast<float>(i) / (kFrames - 1);
    const PhMatrix4f truth = poseAt(-0.5f + t * 0.8f, 1.2f + t * 0.1f,
                                    -0.6f + t * 0.6f, 10.0f + t * 20.0f);
    PhSlamResult result;
    ASSERT_TRUE(session->process(
        frameAt(truth, int64_t{1'000'000'000} + i * 33'333'333LL), result,
        error))
        << error;
    lost += !result.tracking;
    if (result.keyframe)
      map.addKeyframe(*result.keyframe, frameAt(truth, 0), result.pose);
    last = start.inverse() * truth;
    if (i == kFrames - 1) {
      // Where it says the camera is against where it is, from the start.
      for (int r = 0; r < 3; ++r)
        EXPECT_NEAR(result.pose(r, 3), last(r, 3), 0.05f) << r;
      // Which way it looks.
      for (int r = 0; r < 3; ++r)
        EXPECT_NEAR(result.pose(r, 2), last(r, 2), 0.03f) << r;
    }
  }
  EXPECT_EQ(lost, 0);
  EXPECT_GE(map.keyframeCount(), 2u);

  // The map, carried back into the room's frame, is on the room.
  const PhPointCloud points = map.points();
  ASSERT_GT(points.getPointCount(), 200u);
  int off = 0;
  for (uint32_t i = 0; i < points.getPointCount(); ++i) {
    PhVector3f p;
    points.readPosition(i, p);
    const PhMatrix4f &s = start;
    const PhVector3f room(
        s(0, 0) * p.x() + s(0, 1) * p.y() + s(0, 2) * p.z() + s(0, 3),
        s(1, 0) * p.x() + s(1, 1) * p.y() + s(1, 2) * p.z() + s(1, 3),
        s(2, 0) * p.x() + s(2, 1) * p.y() + s(2, 2) * p.z() + s(2, 3));
    off += offTheRoom(room) > 0.08f;
  }
  EXPECT_LT(off, static_cast<int>(points.getPointCount() / 50));
}

TEST(PhantomRTABMap, SavesAMapThatOpensAgainWithItsKeyframes) {
  const auto file =
      std::filesystem::temp_directory_path() / "phantom_rtabmap_test.db";
  std::filesystem::remove(file);
  PhRtabmapSlamProvider provider;
  std::string error;
  std::vector<int64_t> made;
  {
    auto session = provider.createSession({}, error);
    ASSERT_TRUE(session) << error;
    for (int i = 0; i < 40; ++i) {
      PhSlamResult result;
      ASSERT_TRUE(session->process(
          frameAt(poseAt(0.0f, 1.2f, -0.5f + i * 0.02f, i * 0.5f),
                  int64_t{1'000'000'000} + i * 33'333'333LL),
          result, error))
          << error;
      if (result.keyframe)
        made.push_back(*result.keyframe);
    }
    ASSERT_FALSE(made.empty());
    ASSERT_TRUE(session->save(file.string(), error)) << error;
  }

  PhSlamSettings settings;
  settings.mapFile = file.string();
  settings.localizeOnly = true;
  auto session = provider.createSession(settings, error);
  ASSERT_TRUE(session) << error;
  const auto keyframes = session->keyframes();
  EXPECT_GE(keyframes.size(), made.size());
  PhSlamFrame seen;
  ASSERT_TRUE(session->keyframeFrame(made.front(), seen));
  EXPECT_EQ(seen.depth->width(), kWidth);
  EXPECT_GT(seen.intrinsics.fx, 0.0f);
  std::filesystem::remove(file);
}

TEST(PhantomRTABMap, SaysItNeedsColour) {
  PhRtabmapSlamProvider provider;
  std::string error;
  auto session = provider.createSession({}, error);
  ASSERT_TRUE(session) << error;
  PhSlamFrame frame = frameAt(poseAt(0, 1, 0, 0), 1'000'000'000);
  frame.color.reset();
  PhSlamResult result;
  EXPECT_FALSE(session->process(frame, result, error));
  EXPECT_NE(error.find("colour"), std::string::npos);
}

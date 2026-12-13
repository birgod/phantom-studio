#include <PhEngine.hpp>
#include <codec/3d/PhGltfWriter.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <cv/PhClassNames.hpp>
#include <cv/PhMapChanges.hpp>
#include <cv/PhOccupancyGrid.hpp>
#include <cv/PhRoomPlanes.hpp>
#include <cv/PhSegmentation.hpp>
#include <cv/PhSlamMap.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <device/sensor/PhSensorRecording.hpp>
#include <ml/PhMlBackend.hpp>
#include "PhRtabmapSlam.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <numbers>
#include <sstream>
#include <thread>

#include <gtest/gtest.h>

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

// What the SLAM asset does with a result: a keyframe handed over goes in at
// once; when the graph changes, the keyframes not yet seen are fetched and
// every pose is taken again.
// `added`, when given, hears of each keyframe the map takes.
void follow(
    PhSlamSession &session, const PhSlamResult &result,
    const PhSlamFrame &frame, PhSlamMap &map, uint64_t &graph,
    const std::function<void(int64_t, const PhSlamFrame &)> &added = {}) {
  if (result.keyframe) {
    map.addKeyframe(*result.keyframe, frame, result.pose);
    if (added)
      added(*result.keyframe, frame);
  }
  if (result.graphVersion == graph)
    return;
  graph = result.graphVersion;
  const auto keyframes = session.keyframes();
  for (const PhSlamKeyframe &keyframe : keyframes) {
    PhSlamFrame seen;
    if (!map.hasKeyframe(keyframe.id) &&
        session.keyframeFrame(keyframe.id, seen)) {
      map.addKeyframe(keyframe.id, seen, keyframe.pose);
      if (added)
        added(keyframe.id, seen);
    }
  }
  map.updatePoses(keyframes);
}

// The mapping runs on a thread of its own: what the last frames made is
// fetched once it has caught up.
void catchUp(
    PhSlamSession &session, PhSlamMap &map, uint64_t &graph,
    const std::function<void(int64_t, const PhSlamFrame &)> &added = {}) {
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  PhSlamResult result;
  result.graphVersion = graph + 1;
  follow(session, result, PhSlamFrame{}, map, graph, added);
}

} // namespace

TEST(PhantomRTABMap, FollowsTheCameraRoundTheRoomInSceneAxes) {
  PhRtabmapSlamProvider provider;
  std::string error;
  PhSlamSettings settings;
  settings.maxDepth = 6.0f;
  // Two seconds of frames: a keyframe every second would be two.
  settings.options["Rtabmap/DetectionRate"] = "5";
  auto session = provider.createSession(settings, error);
  ASSERT_TRUE(session) << error;
  uint64_t graph = 0;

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
    follow(*session, result, PhSlamFrame{}, map, graph);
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
  PhSlamSettings settings;
  settings.options["Rtabmap/DetectionRate"] = "5";
  {
    auto session = provider.createSession(settings, error);
    ASSERT_TRUE(session) << error;
    for (int i = 0; i < 40; ++i) {
      PhSlamResult result;
      ASSERT_TRUE(session->process(
          frameAt(poseAt(0.0f, 1.2f, -0.5f + i * 0.02f, i * 0.5f),
                  int64_t{1'000'000'000} + i * 33'333'333LL),
          result, error))
          << error;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    for (const PhSlamKeyframe &keyframe : session->keyframes())
      made.push_back(keyframe.id);
    ASSERT_FALSE(made.empty());
    ASSERT_TRUE(session->save(file.string(), error)) << error;
  }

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

// ── A recorded walk ─────────────────────────────────────────────────────────
// PHANTOM_SLAM_TAKE=<a Sensor Recorder's .mcap of a depth camera> runs RTAB-Map
// over it as the SLAM asset would, and says how it went. Set
// PHANTOM_SLAM_IMU=0 to leave the IMU out, PHANTOM_SLAM_CLOCK=host to put the
// frames on the host's arrival times instead of the device's, and
// PHANTOM_SLAM_OUT=<folder> for the map seen from above and from the side.
// PHANTOM_SLAM_CLASSES=<a segmentation model's .onnx> to label each keyframe
// and say what things the map holds. PHANTOM_SLAM_CHANGES=1 holds every tenth
// frame up to the map it made: nothing changed, so what is found is false.
// PHANTOM_SLAM_SAVE=<.ply> writes the map's points (voxels two keyframes saw)
// to hold another walk up to: PHANTOM_SLAM_AGAINST=<that .ply> with
// PHANTOM_SLAM_MOVE="<16 numbers, row by row>" (this walk's map -> that one,
// as PhantomOpen3DTest's PHANTOM_ALIGN finds it) holds every tenth frame up
// to it instead. PHANTOM_SLAM_LOOKS=<folder> writes those held frames there
// (depth at half size, the lens, the pose: looks.txt and depth_<n>.bin) for
// PhantomOpen3DTest's PHANTOM_FOLLOW.

namespace {

// The map's points, from above (x, z) or from the side (x, y), on a picture
// `size` wide, with the path in red.
void drawMap(const PhPointCloud &points, const std::vector<PhVector3f> &path,
             bool above, const std::filesystem::path &file) {
  PhAABB box = points.getBounds();
  for (const PhVector3f &p : path)
    box.expand(p);
  if (!box.isValid())
    return;
  const int vertical = above ? 2 : 1;
  const float spanX = box.max.x() - box.min.x();
  const float spanV = box.max[vertical] - box.min[vertical];
  const float scale = 800.0f / std::max({spanX, spanV, 0.01f});
  const int w = static_cast<int>(spanX * scale) + 9;
  const int h = static_cast<int>(spanV * scale) + 9;
  PhImage image(w, h, PhPixelFormat::RGB8);
  image.fill(20, 20, 24);
  // Seen from above, a floor plan: only what is within 40 cm of the height
  // the camera was carried at, so walls are lines and a wall mapped twice
  // shows as two. From the side, the nearest to the viewer (smallest z).
  float carried = 0.0f;
  for (const PhVector3f &p : path)
    carried += p.y() / static_cast<float>(path.size());
  std::vector<float> depth(static_cast<size_t>(w) * h, -1e9f);
  auto put = [&](const PhVector3f &p, const uint8_t rgb[3], bool force) {
    const int x = static_cast<int>((p.x() - box.min.x()) * scale) + 4;
    const int y =
        h - 1 -
        (static_cast<int>((p[vertical] - box.min[vertical]) * scale) + 4);
    if (x < 0 || y < 0 || x >= w || y >= h)
      return;
    const float d = above ? p.y() : -p.z();
    float &held = depth[static_cast<size_t>(y) * w + x];
    if (!force && d <= held)
      return;
    held = d;
    std::memcpy(image.data() + (static_cast<size_t>(y) * w + x) * 3, rgb, 3);
  };
  for (uint32_t i = 0; i < points.getPointCount(); ++i) {
    PhVector3f p;
    PhColor c;
    points.readPosition(i, p);
    if (above && std::abs(p.y() - carried) > 0.4f)
      continue;
    points.readColor(i, c);
    const uint8_t rgb[3] = {PhColor::floatToByte(c.r),
                            PhColor::floatToByte(c.g),
                            PhColor::floatToByte(c.b)};
    put(p, rgb, false);
  }
  const uint8_t red[3] = {255, 40, 40};
  for (const PhVector3f &p : path)
    put(p, red, true);
  image.save(file.string().c_str());
}

} // namespace

TEST(PhantomRTABMapTake, RunsOverARecordedWalk) {
  const char *take = std::getenv("PHANTOM_SLAM_TAKE");
  if (!take)
    GTEST_SKIP() << "PHANTOM_SLAM_TAKE is not set";
  const char *imuSetting = std::getenv("PHANTOM_SLAM_IMU");
  const bool useImu = !imuSetting || std::string(imuSetting) != "0";
  const char *clockSetting = std::getenv("PHANTOM_SLAM_CLOCK");
  const bool deviceClock = !clockSetting || std::string(clockSetting) != "host";

  PhSensorRecordingReader reader;
  std::string error;
  ASSERT_TRUE(reader.open(take, error)) << error;
  int depthAt = -1, imuAt = -1;
  for (size_t i = 0; i < reader.sensors().size(); ++i) {
    if (reader.sensors()[i].kind == PhDepthFrame::kKind)
      depthAt = static_cast<int>(i);
    if (reader.sensors()[i].kind == PhImuFrame::kKind)
      imuAt = static_cast<int>(i);
  }
  ASSERT_GE(depthAt, 0) << "no depth in the take";
  const PhMatrix4f imuToOptical =
      imuAt >= 0 ? PhMatrix4f(reader.sensors()[depthAt].toDevice.inverse() *
                              reader.sensors()[imuAt].toDevice)
                 : PhMatrix4f::Identity();

  PhRtabmapSlamProvider provider;
  PhSlamSettings settings;
  settings.maxDepth = 4.0f;
  // "Name=value;Name=value"
  if (const char *options = std::getenv("PHANTOM_SLAM_OPTIONS")) {
    std::string text = options;
    for (size_t at = 0; at < text.size();) {
      const size_t end = std::min(text.find(';', at), text.size());
      const std::string item = text.substr(at, end - at);
      const size_t equals = item.find('=');
      if (equals != std::string::npos)
        settings.options[item.substr(0, equals)] = item.substr(equals + 1);
      at = end + 1;
    }
  }
  const char *realtimeSetting = std::getenv("PHANTOM_SLAM_REALTIME");
  const bool realtime = realtimeSetting && std::string(realtimeSetting) == "1";
  auto session = provider.createSession(settings, error);
  ASSERT_TRUE(session) << error;
  PhSlamMap map({.resolution = 0.03f, .maxDepth = 4.0f});
  uint64_t graph = 0;
  std::unique_ptr<PhSegmenter> segmenter;
  double segmentSeconds = 0.0;
  int segmented = 0;
  if (const char *classes = std::getenv("PHANTOM_SLAM_CLASSES")) {
    // The ML backends are the engine's.
    ASSERT_TRUE(PhEngine::getInstance().initialize());
    PhModelDesc desc;
    desc.path = classes;
    auto made = phCreateMlSession(desc);
    ASSERT_TRUE(made) << "no ML backend reads " << classes;
    segmenter = std::make_unique<PhSegmenter>(std::move(made));
    ASSERT_TRUE(segmenter->isValid()) << segmenter->problem();
  }
  // Each keyframe the map takes, through the segmenter.
  const auto label = [&](int64_t id, const PhSlamFrame &taken) {
    if (!segmenter || !taken.color)
      return;
    const auto began = std::chrono::steady_clock::now();
    map.labelKeyframe(id, segmenter->segment(*taken.color), taken.intrinsics);
    segmentSeconds +=
        std::chrono::duration<double>(std::chrono::steady_clock::now() - began)
            .count();
    ++segmented;
  };
  // As live: a frame that comes while the one before is still being worked
  // on is never seen.
  int64_t busyUntilNs = 0;
  int skipped = 0;

  PhDepthSensor depthPlayed("Depth");
  PhImuSensor imuPlayed("IMU", 512);
  std::vector<PhImuFrame> pending;
  int frames = 0, lost = 0, loops = 0;
  int64_t firstNs = 0, lastNs = 0, lastImuNs = 0;
  double processSeconds = 0;
  int64_t worstImuGapNs = 0;
  std::vector<PhVector3f> route;
  struct Held {
    std::shared_ptr<const PhImage> depth;
    PhCameraIntrinsics intrinsics;
    PhMatrix4f pose;
  };
  std::vector<Held> held;
  const bool changes = std::getenv("PHANTOM_SLAM_CHANGES") != nullptr ||
                       std::getenv("PHANTOM_SLAM_AGAINST") != nullptr ||
                       std::getenv("PHANTOM_SLAM_LOOKS") != nullptr;
  std::vector<std::pair<double, double>> lostSpans;
  ASSERT_TRUE(reader.read(0, [&](size_t which, int64_t hostNs, uint64_t,
                                 std::span<const std::byte> data) {
    if (static_cast<int>(which) == imuAt) {
      phSensorRecordingCodec(PhImuFrame::kKind)->play(imuPlayed, data, 0);
      PhImuFrame sample = *imuPlayed.latest();
      sample.stamp.hostTimeNs =
          deviceClock ? sample.stamp.deviceTimeNs : hostNs;
      if (lastImuNs)
        worstImuGapNs =
            std::max(worstImuGapNs, sample.stamp.hostTimeNs - lastImuNs);
      lastImuNs = sample.stamp.hostTimeNs;
      if (useImu)
        pending.push_back(sample);
      return true;
    }
    if (static_cast<int>(which) != depthAt)
      return true;
    phSensorRecordingCodec(PhDepthFrame::kKind)->play(depthPlayed, data, 0);
    const auto sample = depthPlayed.latest();
    PhSlamFrame frame;
    frame.timeNs = deviceClock ? sample->stamp.deviceTimeNs : hostNs;
    // PHANTOM_SLAM_DUMP_AT="9.5,41.5": the pictures at those seconds, and how
    // fast the camera was turning then.
    if (const char *at = std::getenv("PHANTOM_SLAM_DUMP_AT");
        at && std::getenv("PHANTOM_SLAM_OUT")) {
      const double seconds = firstNs ? (frame.timeNs - firstNs) * 1e-9 : 0.0;
      std::string list = at;
      for (size_t from = 0; from < list.size();) {
        const size_t end = std::min(list.find(',', from), list.size());
        const double wanted = std::stod(list.substr(from, end - from));
        if (std::abs(seconds - wanted) < 0.017) {
          const std::filesystem::path folder(std::getenv("PHANTOM_SLAM_OUT"));
          std::filesystem::create_directories(folder);
          const std::string stem = std::format("{:.1f}", wanted);
          sample->color->save(
              (folder / (stem + "_color.png")).string().c_str());
          PhDepthOps::colorizeDepth(*sample->depth, 0.3f, 4.0f)
              ->save((folder / (stem + "_depth.png")).string().c_str());
          const PhVector3f gyro = imuPlayed.latest() ? imuPlayed.latest()->gyro
                                                     : PhVector3f::Zero();
          std::printf("at %.1f s: turning %.0f deg/s\n", seconds,
                      gyro.norm() * 57.3f);
        }
        from = end + 1;
      }
    }
    frame.depth = sample->depth;
    frame.color = sample->color;
    frame.intrinsics = sample->intrinsics;
    if (realtime && frame.timeNs < busyUntilNs) {
      ++skipped;
      return true;
    }
    frame.imu = std::move(pending);
    pending.clear();
    frame.imuToOptical = imuToOptical;
    if (!firstNs)
      firstNs = frame.timeNs;
    lastNs = frame.timeNs;
    PhSlamResult result;
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(session->process(frame, result, error)) << error;
    const double took =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
            .count();
    processSeconds += took;
    busyUntilNs = frame.timeNs + static_cast<int64_t>(took * 1e9);
    ++frames;
    lost += !result.tracking;
    // Spans of lost frames, in seconds from the start.
    const double now = (frame.timeNs - firstNs) * 1e-9;
    if (!result.tracking && (lostSpans.empty() || lostSpans.back().second >= 0))
      lostSpans.emplace_back(now, -1.0);
    else if (result.tracking && !lostSpans.empty() &&
             lostSpans.back().second < 0)
      lostSpans.back().second = now;
    loops += result.note == "loop closed";
    follow(*session, result, frame, map, graph, label);
    route.emplace_back(result.pose(0, 3), result.pose(1, 3), result.pose(2, 3));
    if (changes && result.tracking && frames % 10 == 0)
      held.push_back({frame.depth, frame.intrinsics, result.pose});
    return true;
  }));
  catchUp(*session, map, graph, label);

  float travelled = 0;
  for (size_t i = 1; i < route.size(); ++i)
    travelled += (route[i] - route[i - 1]).norm();
  std::printf("take: %.1f s, %d frames (%.0f ms each), IMU %s on the %s "
              "clock (worst gap %.1f ms)\n"
              "lost %d frames, %zu keyframes, %d loop closures, %d frames "
              "skipped as live\n"
              "travelled %.2f m, ended %.2f m from the start\n",
              (lastNs - firstNs) * 1e-9, frames,
              frames ? processSeconds * 1000.0 / frames : 0.0,
              useImu ? "used" : "left out", deviceClock ? "device" : "host",
              worstImuGapNs * 1e-6, lost, map.keyframeCount(), loops, skipped,
              travelled, route.empty() ? 0.0f : route.back().norm());
  int brief = 0;
  std::printf("lost from - to (s):");
  for (const auto &[from, to] : lostSpans) {
    if (to >= 0 && to - from < 0.2)
      ++brief;
    else
      std::printf(" %.1f-%.1f", from, to);
  }
  std::printf(", and %d under 0.2 s\n", brief);
  if (const char *out = std::getenv("PHANTOM_SLAM_OUT")) {
    const std::filesystem::path folder(out);
    std::filesystem::create_directories(folder);
    const PhPointCloud points = map.points();
    drawMap(points, map.path(), true, folder / "above.png");
    drawMap(points, map.path(), false, folder / "side.png");
    // Where a robot could go, on a grey that unknown shows through to.
    PhOccupancyOptions under;
    float carriedAt = 0.0f;
    for (const PhVector3f &at : map.path())
      carriedAt += at.y() / static_cast<float>(map.path().size());
    under.cameraY = carriedAt;
    const PhOccupancyGridFrame occupancy = phOccupancyGrid(map.grid(), under);
    if (const auto picture = phSensorPicture(occupancy, {})) {
      PhImage shown(picture->width(), picture->height(), PhPixelFormat::RGB8);
      for (int i = 0; i < picture->width() * picture->height(); ++i) {
        const uint8_t *p = picture->data() + i * 4;
        for (int c = 0; c < 3; ++c)
          shown.data()[i * 3 + c] = p[3] ? p[c] : 110;
      }
      shown.save((folder / "occupancy.png").string().c_str());
      std::printf("floor at %.2f m\n", occupancy.floorY);
    }
    // The surface, made from the same keyframes.
    PhSlamMapOptions surfaced = map.options();
    surfaced.surface = true;
    const auto started = std::chrono::steady_clock::now();
    map.setOptions(surfaced);
    const PhMesh3d surface = map.surface();
    std::printf("surface: %u vertices, %u triangles in %.0f ms\n",
                surface.getVertexCount(), surface.getIndexCount() / 3,
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - started)
                    .count());
    std::string written;
    EXPECT_TRUE(phWriteGlb(surface, (folder / "surface.glb").string(), written))
        << written;
    // And its flat parts.
    PhVector3f inside = PhVector3f::Zero();
    for (const PhVector3f &at : map.path())
      inside = PhVector3f(inside.toEigen() +
                          at.toEigen() / static_cast<float>(map.path().size()));
    const auto planes = phFindRoomPlanes(points, inside);
    const char *kinds[] = {"floor", "ceiling", "wall", "other"};
    for (const PhRoomPlane &plane : planes)
      std::printf("plane: %s, %zu points, normal %.2f %.2f %.2f at %.2f\n",
                  kinds[static_cast<int>(plane.kind)], plane.points,
                  plane.plane.normal.x(), plane.plane.normal.y(),
                  plane.plane.normal.z(), plane.plane.distance);
    EXPECT_TRUE(phWriteGlb(phRoomPlanesMesh(planes),
                           (folder / "room.glb").string(), written))
        << written;
    if (segmenter) {
      std::printf("classes: %d keyframes segmented, %.0f ms each\n", segmented,
                  segmented ? segmentSeconds * 1000.0 / segmented : 0.0);
      for (const PhObject3d &thing : map.things())
        std::printf("thing: %s, %zu voxels, at %.2f %.2f %.2f, %.2f x %.2f x "
                    "%.2f m\n",
                    phClassName(segmenter->classNames(), thing.label).c_str(),
                    thing.points.size(), thing.centre.x(), thing.centre.y(),
                    thing.centre.z(), thing.size.x(), thing.size.y(),
                    thing.size.z());
      const PhPointCloud named = map.classPoints();
      drawMap(named, map.path(), true, folder / "classes_above.png");
    }
  }
  if (const char *save = std::getenv("PHANTOM_SLAM_SAVE")) {
    std::vector<PhPointCloud::Point> points;
    for (const auto &voxel : map.grid().voxels(2))
      points.push_back({voxel.centroid, PhColor::White, 0.0f});
    PhPointCloud cloud;
    cloud.setPoints(points);
    std::string error;
    EXPECT_TRUE(PhWritePointCloud(save, cloud, &error)) << error;
    std::printf("saved %zu points to %s\n", points.size(), save);
  }
  if (const char *looks = std::getenv("PHANTOM_SLAM_LOOKS")) {
    const std::filesystem::path folder(looks);
    std::filesystem::create_directories(folder);
    FILE *index = std::fopen((folder / "looks.txt").string().c_str(), "w");
    ASSERT_TRUE(index);
    for (size_t n = 0; n < held.size(); ++n) {
      const PhImage &depth = *held[n].depth;
      const int w = depth.width() / 2, h = depth.height() / 2;
      std::vector<float> half(static_cast<size_t>(w) * h);
      const auto *full = reinterpret_cast<const float *>(depth.data());
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
          half[static_cast<size_t>(y) * w + x] =
              full[static_cast<size_t>(2 * y) * depth.width() + 2 * x];
      FILE *out = std::fopen(
          (folder / std::format("depth_{}.bin", n)).string().c_str(), "wb");
      std::fwrite(half.data(), sizeof(float), half.size(), out);
      std::fclose(out);
      const PhCameraIntrinsics lens = held[n].intrinsics.resized(
          held[n].intrinsics.width / 2, held[n].intrinsics.height / 2);
      std::fprintf(index, "%zu %d %d %.6f %.6f %.6f %.6f", n, w, h, lens.fx,
                   lens.fy, lens.cx, lens.cy);
      for (int i = 0; i < 16; ++i)
        std::fprintf(index, " %.6f", held[n].pose(i / 4, i % 4));
      std::fprintf(index, "\n");
    }
    std::fclose(index);
    std::printf("wrote %zu looks to %s\n", held.size(), looks);
  }
  if (changes) {
    PhMapChangeDetector detector;
    detector.options.voxelSize = map.options().resolution;
    std::vector<PhVector3f> reference;
    Eigen::Matrix4f move = Eigen::Matrix4f::Identity();
    if (const char *against = std::getenv("PHANTOM_SLAM_AGAINST")) {
      PhPointCloud saved;
      std::string error;
      ASSERT_TRUE(PhReadPointCloud(against, saved, &error)) << error;
      for (uint32_t i = 0; i < saved.getPointCount(); ++i) {
        PhVector3f p;
        saved.readPosition(i, p);
        reference.push_back(p);
      }
      if (const char *moved = std::getenv("PHANTOM_SLAM_MOVE")) {
        std::istringstream numbers(moved);
        for (int i = 0; i < 16; ++i)
          numbers >> move(i / 4, i % 4);
      }
    } else {
      // PHANTOM_SLAM_CHANGES=<n>: the map's voxels n keyframes saw.
      const char *seen = std::getenv("PHANTOM_SLAM_CHANGES");
      const auto seenBy =
          static_cast<uint32_t>(std::max(1, seen ? std::atoi(seen) : 1));
      for (const auto &voxel : map.grid().voxels(seenBy))
        reference.push_back(voxel.centroid);
    }
    detector.setReference(std::move(reference));
    const auto began = std::chrono::steady_clock::now();
    for (const Held &look : held)
      detector.observe(*look.depth, look.intrinsics,
                       PhMatrix4f(Eigen::Matrix4f(move * look.pose.toEigen())));
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - began)
                          .count();
    std::printf("changes: %zu looks against %zu points (%.0f ms each): %zu "
                "added, %zu removed voxels\n",
                held.size(), detector.reference().size(),
                held.empty() ? 0.0 : ms / held.size(), detector.added().size(),
                detector.removed().size());
    for (const PhObject3d &thing : detector.things())
      std::printf(
          "change: %s, %zu voxels at %.2f %.2f %.2f, %.2f x %.2f x "
          "%.2f m\n",
          thing.label == PhMapChangeDetector::kAdded ? "added" : "removed",
          thing.points.size(), thing.centre.x(), thing.centre.y(),
          thing.centre.z(), thing.size.x(), thing.size.y(), thing.size.z());
  }
  EXPECT_GT(frames, 0);
  if (segmenter) {
    segmenter.reset();
    PhEngine::getInstance().finalize();
  }
}

// Lost while it turns: a second of nothing to see (a lens against a wall)
// while the camera turns a quarter, the IMU saying so. Picked up again, it
// faces the way it really does -- not the way it faced when it was lost,
// which would lay everything mapped after turned by a quarter.
TEST(PhantomRTABMap, ATurnWhileLostIsCarriedByTheImu) {
  PhRtabmapSlamProvider provider;
  std::string error;
  PhSlamSettings settings;
  settings.maxDepth = 6.0f;
  auto session = provider.createSession(settings, error);
  ASSERT_TRUE(session) << error;

  constexpr float kQuarter = 90.0f;
  constexpr int64_t kFrameNs = 33'333'333;
  int64_t now = 1'000'000'000;
  float yaw = 0.0f;
  // The IMU sits on the optical frame: turning +z towards +x (the scene's
  // yaw) is a turn about the optical +y, and at rest it feels the floor
  // pushing up, along the optical -y.
  auto imuFor = [&](float degreesPerSecond) {
    std::vector<PhImuFrame> samples;
    for (int i = 0; i < 8; ++i) {
      PhImuFrame sample;
      sample.stamp.hostTimeNs = now - kFrameNs + (i + 1) * kFrameNs / 8;
      sample.gyro = PhVector3f(0.0f, degreesPerSecond * 0.0174533f, 0.0f);
      sample.accel = PhVector3f(0.0f, -9.81f, 0.0f);
      sample.hasGyro = sample.hasAccel = true;
      samples.push_back(sample);
    }
    return samples;
  };
  auto step = [&](bool blind, float degreesPerSecond) {
    now += kFrameNs;
    yaw += degreesPerSecond * static_cast<float>(kFrameNs * 1e-9);
    PhSlamFrame frame = frameAt(poseAt(0.0f, 1.2f, 0.0f, yaw), now);
    if (blind) {
      auto depth =
          std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::R32F);
      auto color =
          std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGB8);
      std::memset(depth->data(), 0, kWidth * kHeight * 4);
      std::memset(color->data(), 0, kWidth * kHeight * 3);
      frame.depth = depth;
      frame.color = color;
    }
    frame.imu = imuFor(degreesPerSecond);
    PhSlamResult result;
    EXPECT_TRUE(session->process(frame, result, error)) << error;
    return result;
  };
  // Which way it looks, in the map: whose heading is the IMU's (with an IMU,
  // RTAB-Map turns its map to the IMU's world), not the camera's at the start.
  auto facing = [](const PhSlamResult &r) {
    return std::atan2(r.pose(0, 2), r.pose(2, 2)) * 57.2958f;
  };
  PhSlamResult before;
  for (int i = 0; i < 30; ++i)
    before = step(false, 0.0f);
  bool lost = false;
  for (int i = 0; i < 30; ++i)
    lost |= !step(true, kQuarter).tracking;
  EXPECT_TRUE(lost);
  PhSlamResult result;
  for (int i = 0; i < 30; ++i)
    result = step(false, 0.0f);
  EXPECT_TRUE(result.tracking);
  EXPECT_NEAR(yaw, kQuarter, 1.0f);
  EXPECT_NEAR(facing(result) - facing(before), kQuarter, 12.0f);
}

// Blind for a metre's walk and a turn: the legs' count carries it, so when it
// sees again it is where it went. Their odometry has an origin of its own --
// only how it moved is taken from it.
TEST(PhantomRTABMap, AWalkWhileBlindIsCarriedByTheLegs) {
  PhRtabmapSlamProvider provider;
  std::string error;
  PhSlamSettings settings;
  settings.maxDepth = 6.0f;
  auto session = provider.createSession(settings, error);
  ASSERT_TRUE(session) << error;

  const PhMatrix4f odometryOrigin = poseAt(3.0f, -0.4f, 7.0f, 40.0f);
  constexpr int64_t kFrameNs = 33'333'333;
  int64_t now = 1'000'000'000;
  PhMatrix4f truth = poseAt(0.0f, 1.2f, -1.0f, 0.0f);
  auto step = [&](bool blind) {
    now += kFrameNs;
    PhSlamFrame frame = frameAt(truth, now);
    if (blind) {
      auto depth =
          std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::R32F);
      auto color =
          std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGB8);
      std::memset(depth->data(), 0, kWidth * kHeight * 4);
      std::memset(color->data(), 0, kWidth * kHeight * 3);
      frame.depth = depth;
      frame.color = color;
    }
    frame.odometry = odometryOrigin * truth;
    PhSlamResult result;
    EXPECT_TRUE(session->process(frame, result, error)) << error;
    return result;
  };
  PhSlamResult before;
  for (int i = 0; i < 30; ++i)
    before = step(false);
  ASSERT_TRUE(before.tracking);
  const PhMatrix4f start = truth;

  bool lost = false;
  for (int i = 1; i <= 30; ++i) {
    truth = poseAt(0.0f, 1.2f, -1.0f + i / 30.0f, i);
    lost |= !step(true).tracking;
  }
  EXPECT_TRUE(lost);
  PhSlamResult result;
  for (int i = 0; i < 30; ++i)
    result = step(false);
  EXPECT_TRUE(result.tracking);

  // How it moved, in the camera's frame before: a metre ahead, turned 30
  // degrees right.
  const PhMatrix4f expected = start.inverse() * truth;
  const PhMatrix4f moved = before.pose.inverse() * result.pose;
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(moved(r, 3), expected(r, 3), 0.1f) << "axis " << r;
  const float turned = std::atan2(moved(0, 2), moved(2, 2)) * 57.2958f;
  EXPECT_NEAR(turned, 30.0f, 3.0f);
}

// With legs, the map is in their frame: its first pose is where they have the
// camera, and it stays there while the camera stands still -- a camera tilted
// down maps a level floor.
TEST(PhantomRTABMap, WithLegsTheMapStartsInTheirFrame) {
  PhRtabmapSlamProvider provider;
  std::string error;
  PhSlamSettings settings;
  settings.maxDepth = 6.0f;
  auto session = provider.createSession(settings, error);
  ASSERT_TRUE(session) << error;

  // Their frame is turned and tilted against the room's: a pitch of 15
  // degrees as well as a turn.
  PhMatrix4f tilt = PhMatrix4f::Identity();
  const float pitch = 15.0f * std::numbers::pi_v<float> / 180.0f;
  tilt(1, 1) = std::cos(pitch);
  tilt(1, 2) = -std::sin(pitch);
  tilt(2, 1) = std::sin(pitch);
  tilt(2, 2) = std::cos(pitch);
  const PhMatrix4f odometryOrigin = poseAt(3.0f, -0.4f, 7.0f, 40.0f) * tilt;
  const PhMatrix4f truth = poseAt(0.0f, 1.2f, -1.0f, 0.0f);
  const PhMatrix4f legs = odometryOrigin * truth;
  int64_t now = 1'000'000'000;
  PhSlamResult result;
  for (int i = 0; i < 10; ++i) {
    now += 33'333'333;
    PhSlamFrame frame = frameAt(truth, now);
    frame.odometry = legs;
    ASSERT_TRUE(session->process(frame, result, error)) << error;
  }
  EXPECT_TRUE(result.tracking);
  for (int r = 0; r < 3; ++r) {
    EXPECT_NEAR(result.pose(r, 3), legs(r, 3), 0.02f) << "axis " << r;
    for (int c = 0; c < 3; ++c)
      EXPECT_NEAR(result.pose(r, c), legs(r, c), 0.01f) << r << ", " << c;
  }
}

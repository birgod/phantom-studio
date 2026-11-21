#include <codec/3d/Ph3dCodec.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhFrameStamp.hpp>
#include <cv/PhOccupancyGrid.hpp>
#include <cv/PhSlam.hpp>
#include <cv/PhSlamMap.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <device/range/PhRange.hpp>
#include <resource/cv/PhSlamResource.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <numbers>
#include <thread>

#include "../PhTestProviders.hpp"
#include <gtest/gtest.h>

// A camera moving round a box room, seen as depth by casting rays, and a SLAM
// that knows where the camera truly is: what is tested is the engine's half --
// the map from keyframes, its axes, and how it follows the provider.
namespace {

constexpr float kHalf = 2.0f;    // the room is 4 m by 4 m
constexpr float kCeiling = 2.5f; // and 2.5 m high, floor at y = 0
constexpr int kWidth = 64;
constexpr int kHeight = 48;

PhMatrix4f poseAt(float x, float y, float z, float yawDegrees) {
  const float yaw = yawDegrees * std::numbers::pi_v<float> / 180.0f;
  PhMatrix4f pose = PhMatrix4f::Identity();
  // Yaw about y, turning +z towards +x (left handed, seen from above).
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

// What a camera at `pose` (its scene axes -> room) measures: the depth along
// its optical axis to the room's walls, floor and ceiling.
std::shared_ptr<PhImage> depthFrom(const PhMatrix4f &pose) {
  const PhCameraIntrinsics k = intrinsics();
  auto depth = std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth->data());
  const float lo[3] = {-kHalf, 0.0f, -kHalf};
  const float hi[3] = {kHalf, kCeiling, kHalf};
  for (int v = 0; v < kHeight; ++v)
    for (int u = 0; u < kWidth; ++u) {
      // Optical (x right, y down, z forward) -> scene axes: y flips. z is 1,
      // so the distance along the ray is the depth.
      const float d[3] = {(u + 0.5f - k.cx) / k.fx, -(v + 0.5f - k.cy) / k.fy,
                          1.0f};
      float dir[3], from[3];
      for (int r = 0; r < 3; ++r) {
        dir[r] = pose(r, 0) * d[0] + pose(r, 1) * d[1] + pose(r, 2) * d[2];
        from[r] = pose(r, 3);
      }
      float nearest = 1e9f;
      for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(dir[axis]) < 1e-6f)
          continue;
        const float wall = dir[axis] > 0 ? hi[axis] : lo[axis];
        nearest = std::min(nearest, (wall - from[axis]) / dir[axis]);
      }
      values[v * kWidth + u] = nearest;
    }
  return depth;
}

PhSlamFrame frameAt(const PhMatrix4f &pose, int64_t timeNs) {
  PhSlamFrame frame;
  frame.timeNs = timeNs;
  frame.depth = depthFrom(pose);
  frame.intrinsics = intrinsics();
  return frame;
}

// How far a point is from the room's nearest wall, floor or ceiling.
float offTheRoom(const PhVector3f &p) {
  return std::min({std::abs(std::abs(p.x()) - kHalf),
                   std::abs(std::abs(p.z()) - kHalf), std::abs(p.y()),
                   std::abs(p.y() - kCeiling)});
}

float worstOffTheRoom(const PhPointCloud &cloud) {
  float worst = 0.0f;
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i) {
    PhVector3f p;
    cloud.readPosition(i, p);
    worst = std::max(worst, offTheRoom(p));
  }
  return worst;
}

// A SLAM that knows the truth: each frame's time in milliseconds is one past
// the index of a pose in `path`. Every third frame is a keyframe; nudge() moves
// them all, as a loop closing would.
class TruthSlam final : public PhSlamSession {
public:
  explicit TruthSlam(std::vector<PhMatrix4f> path) : _path(std::move(path)) {}

  bool process(const PhSlamFrame &frame, PhSlamResult &result,
               std::string &error) override {
    // Times start at 1 ms: a sensor stamps a time of 0 with now.
    const auto index = static_cast<size_t>(frame.timeNs / 1'000'000 - 1);
    if (index >= _path.size()) {
      error = "no such pose";
      return false;
    }
    odometry.push_back(frame.odometry);
    result.tracking = true;
    result.pose = _path[index];
    if (index % 3 == 0) {
      _keyframes.push_back({_nextId, frame.timeNs, result.pose});
      result.keyframe = _nextId++;
    }
    result.graphVersion = _graph;
    return true;
  }
  std::vector<PhSlamKeyframe> keyframes() const override { return _keyframes; }
  bool keyframeFrame(int64_t id, PhSlamFrame &frame) const override {
    for (const PhSlamKeyframe &keyframe : _keyframes)
      if (keyframe.id == id && id < 0) {
        frame = frameAt(keyframe.pose, 0);
        return true;
      }
    return false;
  }
  bool save(const std::string &, std::string &) override { return true; }

  // A map as if loaded from a file: keyframes with negative ids, which the
  // caller never saw, and a graph version that says they are there.
  void loadMap(const std::vector<PhMatrix4f> &poses) {
    for (size_t i = 0; i < poses.size(); ++i)
      _keyframes.push_back({-1 - static_cast<int64_t>(i), 0, poses[i]});
    _graph = 1;
  }

  std::vector<PhMatrix4f> _path;
  std::vector<std::optional<PhMatrix4f>> odometry; // as each frame had it
  std::vector<PhSlamKeyframe> _keyframes;
  int64_t _nextId = 1;
  uint64_t _graph = 0;
};

class TruthSlamProvider final : public PhSlamProvider {
public:
  std::vector<PhMatrix4f> path;
  std::vector<PhMatrix4f> loaded;
  TruthSlam *session = nullptr; // the newest made
  std::string name() const override { return "Truth"; }
  std::vector<PhSlamMethod> methods() const override {
    return {{"Truth", false, false, "Knows where the camera is."}};
  }
  std::unique_ptr<PhSlamSession> createSession(const PhSlamSettings &,
                                               std::string &) override {
    auto made = std::make_unique<TruthSlam>(path);
    made->loadMap(loaded);
    session = made.get();
    return made;
  }
};

class FakeDepthCamera final : public PhSensorSourceResource {
public:
  FakeDepthCamera() { setSensors({depth}); }
  std::shared_ptr<PhDepthSensor> depth =
      std::make_shared<PhDepthSensor>("Depth");
};

class FakePoseSource final : public PhSensorSourceResource {
public:
  FakePoseSource() { setSensors({odometry}); }
  std::shared_ptr<PhPoseSensor> odometry =
      std::make_shared<PhPoseSensor>("Odometry", 16);
};

bool waitFor(const std::function<bool()> &done) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < until) {
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return false;
}

} // namespace

// The camera stands in the room and turns round: every keyframe's points land
// on the room, whichever way it faced -- the map, the pose and the depth's
// axes agree.
TEST(PhSlamMap, KeyframesLandOnTheRoomWhicheverWayTheyFaced) {
  PhSlamMap map({.resolution = 0.05f, .maxDepth = 10.0f, .stride = 1});
  int64_t id = 0;
  for (float yaw : {0.0f, 90.0f, 180.0f, 270.0f})
    map.addKeyframe(++id, frameAt(poseAt(0.3f, 1.2f, -0.4f, yaw), 0),
                    poseAt(0.3f, 1.2f, -0.4f, yaw));
  EXPECT_EQ(map.keyframeCount(), 4u);

  const PhPointCloud points = map.points();
  ASSERT_GT(points.getPointCount(), 500u);
  // Within a voxel of a surface: a centroid sits inside its voxel.
  EXPECT_LT(worstOffTheRoom(points), 0.05f);
  // All four walls are there.
  const PhAABB box = points.getBounds();
  EXPECT_NEAR(box.min.x(), -kHalf, 0.06f);
  EXPECT_NEAR(box.max.x(), kHalf, 0.06f);
  EXPECT_NEAR(box.min.z(), -kHalf, 0.06f);
  EXPECT_NEAR(box.max.z(), kHalf, 0.06f);

  const auto path = map.path();
  ASSERT_EQ(path.size(), 4u);
  EXPECT_TRUE(path[2].isApprox(PhVector3f(0.3f, 1.2f, -0.4f)));
}

TEST(PhSlamMap, MovedKeyframesRemakeTheMap) {
  PhSlamMap map({.resolution = 0.05f, .maxDepth = 10.0f});
  const PhMatrix4f seen = poseAt(0.0f, 1.2f, 0.0f, 0.0f);
  map.addKeyframe(7, frameAt(seen, 0), seen);
  const uint64_t before = map.version();
  const float wall = map.points().getBounds().max.z();

  // The provider now believes the keyframe was 0.5 m further on.
  PhMatrix4f moved = seen;
  moved(2, 3) += 0.5f;
  map.updatePoses({{7, 0, moved}, {99, 0, moved}});
  EXPECT_GT(map.version(), before);
  EXPECT_NEAR(map.points().getBounds().max.z(), wall + 0.5f, 0.06f);

  // A coarser map from the same keyframes.
  map.setOptions({.resolution = 0.2f, .maxDepth = 10.0f});
  EXPECT_LT(map.points().getPointCount(), 200u);
  EXPECT_GT(map.points().getPointCount(), 0u);
}

TEST(PhSlamResource, PublishesWhereTheCameraIsAndTheMap) {
  PhTestProviders providers;
  auto provider = std::make_shared<TruthSlamProvider>();
  for (int i = 0; i < 12; ++i)
    provider->path.push_back(poseAt(0.2f, 1.0f + 0.02f * i, 0.0f, i * 30.0f));
  providers.add<PhSlamProvider>(provider);

  auto camera = std::make_shared<FakeDepthCamera>();
  PhSlamResource slam;
  slam.setCamera(camera);
  slam.setMaxDepth(10.0f);
  slam.enable();
  auto pose = slam.find<PhPoseSensor>();
  auto map = slam.find<PhPointCloudSensor>("Map");
  ASSERT_TRUE(pose && map);

  for (int i = 0; i < 12; ++i) {
    PhDepthFrame frame;
    frame.stamp.hostTimeNs = int64_t{i + 1} * 1'000'000;
    frame.depth = depthFrom(provider->path[i]);
    frame.intrinsics = intrinsics();
    const uint64_t before = pose->frameCount();
    camera->depth->publish(std::move(frame));
    ASSERT_TRUE(waitFor([&] { return pose->frameCount() > before; }))
        << i << ": " << slam.getStatus().message;
  }

  // Where the last frame was, in scene axes.
  const auto where = pose->latest();
  const PhMatrix4f &truth = provider->path.back();
  EXPECT_TRUE(where->position.isApprox(
      PhVector3f(truth(0, 3), truth(1, 3), truth(2, 3)), 1e-5f));
  const PhVector3f forward = where->rotation * PhVector3f(0.0f, 0.0f, 1.0f);
  EXPECT_NEAR(forward.x(), truth(0, 2), 1e-5f);
  EXPECT_NEAR(forward.z(), truth(2, 2), 1e-5f);

  EXPECT_EQ(slam.getKeyframeCount(), 4);
  EXPECT_TRUE(slam.isTracking());
  ASSERT_TRUE(waitFor([&] {
    const auto latest = map->latest();
    return latest && latest->points && latest->points->getPointCount() > 500;
  }));
  EXPECT_LT(worstOffTheRoom(*map->latest()->points), 0.05f);
  EXPECT_EQ(slam.getStatus().severity, PhSeverity::Ok);
  slam.disable();
}

// The legs' odometry as the camera had it when each picture was taken: the
// base's pose between the two samples around that instant, and the camera
// where it is mounted on the base.
TEST(PhSlamResource, HandsOnWhereTheLegsHadTheCamera) {
  PhTestProviders providers;
  auto provider = std::make_shared<TruthSlamProvider>();
  for (int i = 0; i < 4; ++i)
    provider->path.push_back(poseAt(0.0f, 1.0f, 0.0f, 0.0f));
  providers.add<PhSlamProvider>(provider);

  auto camera = std::make_shared<FakeDepthCamera>();
  auto legs = std::make_shared<FakePoseSource>();
  PhSlamResource slam;
  slam.setCamera(camera);
  slam.setOdometrySource(legs);
  slam.setCameraOnRobot(PhVector3f(0.0f, 0.3f, 0.2f));
  slam.setCameraOnRobotRotation(PhVector3f(10.0f, 0.0f, 0.0f));
  slam.enable();
  auto pose = slam.find<PhPoseSensor>();

  // The base walks along x at 0.1 m a millisecond.
  const auto walk = [&](double ms) {
    PhPoseFrame base;
    base.stamp.hostTimeNs = static_cast<int64_t>(ms * 1e6);
    base.position = PhVector3f(static_cast<float>(0.1 * ms), 0.0f, 0.0f);
    legs->odometry->publish(base);
  };
  for (int i = 0; i < 4; ++i) {
    walk(i + 0.5);
    walk(i + 1.5);
    PhDepthFrame frame;
    frame.stamp.hostTimeNs = int64_t{i + 1} * 1'000'000;
    frame.depth = depthFrom(provider->path[i]);
    frame.intrinsics = intrinsics();
    const uint64_t before = pose->frameCount();
    camera->depth->publish(std::move(frame));
    ASSERT_TRUE(waitFor([&] { return pose->frameCount() > before; }))
        << i << ": " << slam.getStatus().message;
  }
  slam.disable();

  ASSERT_TRUE(provider->session);
  const auto &seen = provider->session->odometry;
  ASSERT_EQ(seen.size(), 4u);
  for (int i = 0; i < 4; ++i) {
    ASSERT_TRUE(seen[i]) << i;
    const PhMatrix4f &at = *seen[i];
    EXPECT_NEAR(at(0, 3), 0.1f * (i + 1), 1e-4f) << i;
    EXPECT_NEAR(at(1, 3), 0.3f, 1e-5f);
    EXPECT_NEAR(at(2, 3), 0.2f, 1e-5f);
    // Tilted down: its forward points below the horizon.
    EXPECT_NEAR(at(1, 2), -std::sin(10.0f * 3.14159265f / 180.0f), 1e-4f);
  }
}

TEST(PhSlamResource, SaysWhenThereIsNoWayOfMapping) {
  auto camera = std::make_shared<FakeDepthCamera>();
  PhSlamResource slam;
  slam.setCamera(camera);
  slam.setMethod("Nothing Like It");
  slam.enable();
  ASSERT_TRUE(
      waitFor([&] { return slam.getStatus().severity == PhSeverity::Error; }));
  EXPECT_NE(slam.getStatus().message.find("Nothing Like It"),
            std::string::npos);
  slam.disable();
}

// A map opened from a file: its keyframes were never frames of this run, so
// their pictures are asked of the provider and the map shows them at once.
TEST(PhSlamResource, AMapLoadedFromAFileIsShown) {
  PhTestProviders providers;
  auto provider = std::make_shared<TruthSlamProvider>();
  provider->path = {poseAt(0.0f, 1.2f, 0.0f, 0.0f)};
  for (float yaw : {0.0f, 120.0f, 240.0f})
    provider->loaded.push_back(poseAt(0.0f, 1.2f, 0.0f, yaw));
  providers.add<PhSlamProvider>(provider);

  auto camera = std::make_shared<FakeDepthCamera>();
  PhSlamResource slam;
  slam.setCamera(camera);
  slam.setMaxDepth(10.0f);
  slam.enable();
  auto map = slam.find<PhPointCloudSensor>("Map");
  PhDepthFrame frame;
  frame.stamp.hostTimeNs = 1'000'000;
  frame.depth = depthFrom(provider->path[0]);
  frame.intrinsics = intrinsics();
  camera->depth->publish(std::move(frame));

  // The first frame was a keyframe of its own, and the three loaded ones.
  ASSERT_TRUE(waitFor([&] { return slam.getKeyframeCount() == 4; }));
  ASSERT_TRUE(waitFor([&] {
    const auto latest = map->latest();
    return latest && latest->points && latest->points->getPointCount() > 500;
  }));
  EXPECT_LT(worstOffTheRoom(*map->latest()->points), 0.05f);
  slam.disable();
}

// A floor with a table on it and a lamp hanging over it: the table's top is in
// a robot's way, the lamp is above it, the floor round them is free, and past
// what was seen nothing is known.
TEST(PhOccupancyGrid, WhatIsInTheWayOfARobotOnTheFloor) {
  PhVoxelGrid grid(0.05f);
  const float floorY = -0.4f; // the camera started 40 cm up
  for (float x = -1.0f; x < 1.0f; x += 0.025f)
    for (float z = 0.0f; z < 2.0f; z += 0.025f)
      grid.insert(PhVector3f(x, floorY + 0.01f, z));
  for (float x = 0.2f; x < 0.6f; x += 0.025f) // the table, 0.7 m high
    for (float z = 1.0f; z < 1.4f; z += 0.025f)
      grid.insert(PhVector3f(x, floorY + 0.7f, z));
  for (float x = -0.6f; x < -0.4f; x += 0.025f) // the lamp, 1.8 m high
    for (float z = 0.4f; z < 0.6f; z += 0.025f)
      grid.insert(PhVector3f(x, floorY + 1.8f, z));

  const auto floor = phFindFloorHeight(grid);
  ASSERT_TRUE(floor);
  EXPECT_NEAR(*floor, floorY, 0.03f);

  const PhOccupancyGridFrame map = phOccupancyGrid(grid, {});
  ASSERT_GT(map.width, 0);
  auto cellAt = [&](float x, float z) {
    const int i =
        static_cast<int>(std::floor((x - map.originX) / map.cellSize));
    const int j =
        static_cast<int>(std::floor((z - map.originZ) / map.cellSize));
    return map.at(i, j);
  };
  EXPECT_EQ(cellAt(0.4f, 1.2f), 100) << "under the table";
  EXPECT_EQ(cellAt(-0.5f, 0.5f), 0) << "under the lamp";
  EXPECT_EQ(cellAt(0.0f, 0.2f), 0) << "open floor";
  EXPECT_EQ(map.cellSize, 0.05f);

  // A taller robot passes under nothing: the lamp is in its way too.
  PhOccupancyOptions tall;
  tall.obstacleHigh = 2.0f;
  tall.floorY = floorY;
  EXPECT_EQ(phOccupancyGrid(grid, tall)
                .at(static_cast<int>((-0.5f - map.originX) / map.cellSize),
                    static_cast<int>((0.5f - map.originZ) / map.cellSize)),
            100);

  // Seen from above: occupied dark, free light, unknown clear.
  const auto picture = phSensorPicture(map, {});
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->width(), map.width);
  const auto points = phSensorPoints(map, {});
  EXPECT_GT(points->getPointCount(), 1000u);
}

TEST(PhSlamResource, TheRoomAsWhereARobotCanGo) {
  PhTestProviders providers;
  auto provider = std::make_shared<TruthSlamProvider>();
  for (int i = 0; i < 12; ++i)
    provider->path.push_back(poseAt(0.0f, 0.4f, 0.0f, i * 30.0f));
  providers.add<PhSlamProvider>(provider);

  auto camera = std::make_shared<FakeDepthCamera>();
  PhSlamResource slam;
  slam.setCamera(camera);
  slam.setMaxDepth(10.0f);
  slam.setStride(1);
  slam.enable();
  auto occupancy = slam.find<PhOccupancyGridSensor>();
  ASSERT_TRUE(occupancy);
  auto pose = slam.find<PhPoseSensor>();
  for (int i = 0; i < 12; ++i) {
    PhDepthFrame frame;
    frame.stamp.hostTimeNs = int64_t{i + 1} * 1'000'000;
    frame.depth = depthFrom(provider->path[i]);
    frame.intrinsics = intrinsics();
    const uint64_t before = pose->frameCount();
    camera->depth->publish(std::move(frame));
    ASSERT_TRUE(waitFor([&] { return pose->frameCount() > before; }));
  }
  std::shared_ptr<const PhOccupancyGridFrame> map;
  auto cellAt = [&](float x, float z) {
    const int i =
        static_cast<int>(std::floor((x - map->originX) / map->cellSize));
    const int j =
        static_cast<int>(std::floor((z - map->originZ) / map->cellSize));
    return map->at(std::clamp(i, 0, map->width - 1),
                   std::clamp(j, 0, map->height - 1));
  };
  // The last keyframes' part comes after the last frame: the whole room is
  // there once the map goes out again. The wall's points are at x = 2, in
  // the cells from 2.00 on.
  const bool walled = waitFor([&] {
    map = occupancy->latest();
    return map && !map->cells.empty() && cellAt(kHalf + 0.01f, 0.0f) == 100;
  });
  ASSERT_TRUE(walled) << "a wall";

  EXPECT_NEAR(map->floorY, 0.0f, 0.05f);
  EXPECT_EQ(cellAt(-kHalf + 0.02f, 0.3f), 100) << "the wall across";
  // Floor the camera saw: 40 cm up, it sees the floor from 0.73 m on, the
  // further the sparser (a 64 x 48 depth).
  bool floorNear = false;
  for (float dx = -0.1f; dx <= 0.1f; dx += 0.05f)
    for (float dz = -0.1f; dz <= 0.1f; dz += 0.05f)
      floorNear |= cellAt(0.0f + dx, 1.5f + dz) == 0;
  EXPECT_TRUE(floorNear) << "the floor";
  EXPECT_NE(slam.getStatus().message.find("floor at"), std::string::npos);
  slam.disable();
}

// With a surface asked for: the room's walls, floor and ceiling as triangles
// on them, facing in, where the camera stood.
TEST(PhSlamResource, TheRoomAsASurface) {
  PhTestProviders providers;
  auto provider = std::make_shared<TruthSlamProvider>();
  for (int i = 0; i < 12; ++i)
    provider->path.push_back(poseAt(0.0f, 1.2f, 0.0f, i * 30.0f));
  providers.add<PhSlamProvider>(provider);

  auto camera = std::make_shared<FakeDepthCamera>();
  PhSlamResource slam;
  slam.setCamera(camera);
  slam.setMaxDepth(10.0f);
  slam.setStride(1);
  slam.setSurface(true);
  slam.setRoomPlanes(true);
  slam.enable();
  auto surface = slam.find<PhMeshSensor>("Surface");
  ASSERT_TRUE(surface);
  auto room = slam.find<PhMeshSensor>("Room");
  ASSERT_TRUE(room);
  auto pose = slam.find<PhPoseSensor>();
  for (int i = 0; i < 12; ++i) {
    PhDepthFrame frame;
    frame.stamp.hostTimeNs = int64_t{i + 1} * 1'000'000;
    frame.depth = depthFrom(provider->path[i]);
    frame.intrinsics = intrinsics();
    const uint64_t before = pose->frameCount();
    camera->depth->publish(std::move(frame));
    ASSERT_TRUE(waitFor([&] { return pose->frameCount() > before; }));
  }
  // Every keyframe in: the last ones go out after the last frame.
  std::shared_ptr<const PhMeshFrame> latest;
  ASSERT_TRUE(waitFor([&] {
    latest = surface->latest();
    return latest && latest->mesh && slam.getKeyframeCount() == 4 &&
           latest->mesh->getVertexCount() > 500;
  }));

  // The room's planes: their corners on its walls, floor and ceiling.
  std::shared_ptr<const PhMeshFrame> shape;
  ASSERT_TRUE(waitFor([&] {
    shape = room->latest();
    return shape && shape->mesh && shape->mesh->getVertexCount() >= 12;
  })) << (shape && shape->mesh ? shape->mesh->getVertexCount() : 0)
      << " corners, map of "
      << (slam.find<PhPointCloudSensor>("Map")->latest()
              ? slam.find<PhPointCloudSensor>("Map")
                    ->latest()
                    ->points->getPointCount()
              : 0);
  std::vector<PhMesh3d::Vertex> corners(shape->mesh->getVertexCount());
  std::memcpy(corners.data(), shape->mesh->getVertexData().data(),
              corners.size() * sizeof(PhMesh3d::Vertex));
  for (const PhMesh3d::Vertex &corner : corners)
    EXPECT_LT(offTheRoom(corner.position), 0.05f)
        << corner.position.transpose();

  // Saved, it opens as a model with the same surface.
  const std::filesystem::path file =
      std::filesystem::temp_directory_path() /
      ("ph-slam-surface-" +
       std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
       ".glb");
  slam.setSurfaceFile(file.string());
  slam.saveSurface();
  ASSERT_TRUE(waitFor([&] { return !slam.getLastSurface().empty(); }));
  slam.disable();
  Ph3dDecodeResult model;
  auto *codec = Ph3dCodecForExtension("glb");
  ASSERT_TRUE(codec && codec->decode(file.string(), model));
  std::filesystem::remove(file);
  ASSERT_EQ(model.primitives.size(), 1u);
  EXPECT_GT(model.primitives[0].mesh.vertices.size(), 500u);

  const PhMesh3d &mesh = *latest->mesh;
  std::vector<PhMesh3d::Vertex> vertices(mesh.getVertexCount());
  std::memcpy(vertices.data(), mesh.getVertexData().data(),
              vertices.size() * sizeof(PhMesh3d::Vertex));
  int facingIn = 0;
  for (const PhMesh3d::Vertex &vertex : vertices) {
    EXPECT_LT(offTheRoom(vertex.position), 0.05f)
        << vertex.position.transpose();
    const PhVector3f in = PhVector3f(0.0f, 1.2f, 0.0f) - vertex.position;
    facingIn += vertex.normal.dot(in) > 0.0f;
  }
  EXPECT_GT(facingIn, static_cast<int>(vertices.size() * 0.98));
}

#include "cv/PhMapChanges.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhPointCloud.hpp"
#include "cv/PhMapAlignment.hpp"
#include "cv/PhPointCloudRegistration.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "resource/cv/PhChangeDetectorResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <numbers>
#include <optional>
#include <thread>
#include <vector>

#include "../PhTestProviders.hpp"
#include <gtest/gtest.h>

namespace {

constexpr float kHalf = 2.0f;    // the room is 4 m by 4 m
constexpr float kCeiling = 2.5f; // and 2.5 m high, floor at y = 0

struct Box {
  Eigen::Vector3f low, high;
};

PhCameraIntrinsics lens() {
  return PhCameraIntrinsics::fromFovY(160, 120, 1.0f);
}

// A camera at (x, y, z) turned `yaw` degrees (+z towards +x) and pitched
// `pitch` degrees down: its scene axes to the room.
PhMatrix4f poseAt(float x, float y, float z, float yaw, float pitch = 0.0f) {
  const float a = yaw * std::numbers::pi_v<float> / 180.0f;
  const float b = pitch * std::numbers::pi_v<float> / 180.0f;
  Eigen::Matrix3f turn = (Eigen::AngleAxisf(a, Eigen::Vector3f::UnitY()) *
                          Eigen::AngleAxisf(b, Eigen::Vector3f::UnitX()))
                             .toRotationMatrix();
  Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
  m.block<3, 3>(0, 0) = turn;
  m.block<3, 1>(0, 3) = Eigen::Vector3f(x, y, z);
  return PhMatrix4f(m);
}

// What the camera at `pose` measures of the room and the boxes in it.
PhImage depthOf(const PhMatrix4f &pose, const std::vector<Box> &boxes) {
  const PhCameraIntrinsics k = lens();
  PhImage depth(k.width, k.height, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  const Eigen::Matrix4f m = pose.toEigen();
  const Eigen::Vector3f from = m.block<3, 1>(0, 3);
  for (int v = 0; v < k.height; ++v)
    for (int u = 0; u < k.width; ++u) {
      const PhVector3f o =
          k.deproject(static_cast<float>(u), static_cast<float>(v), 1.0f);
      // z is 1 along the ray, so the distance along it is the depth.
      const Eigen::Vector3f dir =
          m.block<3, 3>(0, 0) * Eigen::Vector3f(o.x(), -o.y(), 1.0f);
      float nearest = 1e9f;
      const float lo[3] = {-kHalf, 0.0f, -kHalf};
      const float hi[3] = {kHalf, kCeiling, kHalf};
      for (int a = 0; a < 3; ++a)
        if (std::abs(dir[a]) > 1e-6f)
          nearest = std::min(nearest,
                             ((dir[a] > 0 ? hi[a] : lo[a]) - from[a]) / dir[a]);
      for (const Box &box : boxes) {
        float t0 = 0.0f, t1 = 1e9f;
        for (int a = 0; a < 3; ++a) {
          if (std::abs(dir[a]) < 1e-9f) {
            if (from[a] < box.low[a] || from[a] > box.high[a])
              t0 = 1e9f;
            continue;
          }
          const float ta = (box.low[a] - from[a]) / dir[a];
          const float tb = (box.high[a] - from[a]) / dir[a];
          t0 = std::max(t0, std::min(ta, tb));
          t1 = std::min(t1, std::max(ta, tb));
        }
        if (t0 <= t1 && t0 > 0.0f)
          nearest = std::min(nearest, t0);
      }
      values[v * k.width + u] = nearest;
    }
  return depth;
}

// Looking round the room from its middle, a little down.
std::vector<PhMatrix4f> round(float jitter = 0.0f) {
  std::vector<PhMatrix4f> poses;
  for (int i = 0; i < 12; ++i) {
    // A pose a little off, as a SLAM's is: centimetres and a degree.
    const float off = (i % 2 ? 1.0f : -1.0f) * jitter;
    poses.push_back(poseAt(0.1f + off, 1.0f, -0.1f - off,
                           i * 30.0f + 50.0f * off, 20.0f + 50.0f * off));
  }
  return poses;
}

PhMapChangeDetector learnt(const std::vector<Box> &boxes) {
  PhMapChangeDetector detector;
  for (const PhMatrix4f &pose : round())
    detector.learn(depthOf(pose, boxes), lens(), pose);
  detector.finishLearning(1);
  return detector;
}

void look(PhMapChangeDetector &detector, const std::vector<Box> &boxes,
          int times, float jitter = 0.0f) {
  for (int t = 0; t < times; ++t)
    for (const PhMatrix4f &pose : round(jitter))
      detector.observe(depthOf(pose, boxes), lens(), pose);
}

const Box kChair{{0.8f, 0.0f, 0.8f}, {1.3f, 0.9f, 1.3f}};
const Box kCrate{{-1.3f, 0.0f, 0.6f}, {-0.8f, 0.5f, 1.1f}};

} // namespace

// The reference drawn from where it was learnt is what the camera saw.
TEST(PhMapChanges, TheReferenceIsDrawnAsTheCameraSawIt) {
  const PhMapChangeDetector detector = learnt({kChair});
  ASSERT_TRUE(detector.hasReference());
  const PhMatrix4f pose = round()[1];
  const PhImage seen = depthOf(pose, {kChair});
  const PhExpectedDepth drawn =
      phExpectedDepth(detector.reference(), 0.05f,
                      PhMatrix4f(pose.toEigen().inverse()), lens());
  const auto *values = reinterpret_cast<const float *>(seen.data());
  int near = 0, drawnAt = 0;
  for (size_t i = 0; i < drawn.depth.size(); ++i) {
    if (drawn.point[i] < 0)
      continue;
    ++drawnAt;
    near += std::abs(drawn.depth[i] - values[i]) < 0.08f;
  }
  EXPECT_GT(drawnAt, static_cast<int>(drawn.depth.size() * 0.95));
  EXPECT_GT(near, static_cast<int>(drawnAt * 0.97));
}

// Looked at again as it was, a little off where the camera thinks it is:
// nothing changed.
TEST(PhMapChanges, NothingChangedIsNoChange) {
  PhMapChangeDetector detector = learnt({kChair, kCrate});
  look(detector, {kChair, kCrate}, 3, 0.02f);
  EXPECT_TRUE(detector.things().empty())
      << detector.added().size() << " added, " << detector.removed().size()
      << " removed";
}

// The chair taken away, a crate brought in: one removed, one added, where
// they are.
TEST(PhMapChanges, ATakenThingIsRemovedABroughtOneAdded) {
  PhMapChangeDetector detector = learnt({kChair});
  const uint64_t before = detector.version();
  look(detector, {kCrate}, 2);
  EXPECT_NE(detector.version(), before);
  const auto things = detector.things();
  ASSERT_EQ(things.size(), 2u);
  const PhObject3d *added = nullptr, *removed = nullptr;
  for (const PhObject3d &thing : things)
    (thing.label == PhMapChangeDetector::kAdded ? added : removed) = &thing;
  ASSERT_TRUE(added && removed);
  // What of the chair was mapped: the faces seen from the room's middle, so
  // its box leans towards there, within the chair.
  EXPECT_GT(removed->centre.x(), kChair.low.x());
  EXPECT_LT(removed->centre.x(), kChair.high.x());
  EXPECT_GT(removed->centre.z(), kChair.low.z());
  EXPECT_LT(removed->centre.z(), kChair.high.z());
  EXPECT_NEAR(removed->centre.y() + 0.5f * removed->size.y(), 0.9f, 0.08f);
  EXPECT_NEAR(added->centre.x(), -1.05f, 0.1f);
  EXPECT_NEAR(added->centre.z(), 0.85f, 0.1f);
  EXPECT_NEAR(added->centre.y() + 0.5f * added->size.y(), 0.5f, 0.08f);

  // Put back, the chair is there again and the crate gone: no change.
  look(detector, {kChair}, 2);
  EXPECT_TRUE(detector.things().empty())
      << detector.added().size() << " added, " << detector.removed().size()
      << " removed";
}

// A crate set down in front of the chair hides it from where the camera
// stands: the chair is not removed for being out of sight.
TEST(PhMapChanges, WhatIsHiddenIsNotRemoved) {
  PhMapChangeDetector detector;
  const PhMatrix4f pose = poseAt(0.0f, 1.0f, -1.0f, 45.0f, 20.0f);
  for (int i = 0; i < 3; ++i)
    detector.learn(depthOf(pose, {kChair}), lens(), pose);
  detector.finishLearning(1);
  const Box inFront{{0.1f, 0.0f, 0.1f}, {0.7f, 1.3f, 0.5f}};
  for (int i = 0; i < 6; ++i)
    detector.observe(depthOf(pose, {kChair, inFront}), lens(), pose);
  EXPECT_TRUE(detector.removed().empty()) << detector.removed().size();
  EXPECT_FALSE(detector.added().empty());
}

// Seen once is not yet a change.
TEST(PhMapChanges, AChangeCountsOnceItIsSeenAgain) {
  PhMapChangeDetector detector = learnt({kChair});
  const PhMatrix4f pose = round()[1];
  detector.observe(depthOf(pose, {}), lens(), pose);
  EXPECT_TRUE(detector.removed().empty());
  for (int i = 0; i < detector.options.confirm; ++i)
    detector.observe(depthOf(pose, {}), lens(), pose);
  EXPECT_FALSE(detector.removed().empty());
}

// Mapped from 1 m up looking down a little, the floor at the camera's feet
// was never seen. From 0.3 m up it is in front of the floor beyond, as a
// thing brought in would be -- but it lies on the floor: no change.
TEST(PhMapChanges, AFloorNeverSeenIsNoChange) {
  PhMapChangeDetector detector = learnt({kChair});
  std::vector<PhMatrix4f> low;
  for (int i = 0; i < 12; ++i)
    low.push_back(poseAt(0.1f, 0.3f, -0.1f, i * 30.0f + 15.0f));
  for (int t = 0; t < 3; ++t)
    for (const PhMatrix4f &pose : low)
      detector.observe(depthOf(pose, {kChair}), lens(), pose);
  EXPECT_TRUE(detector.added().empty()) << detector.added().size();
  // And a crate on it still is.
  for (int t = 0; t < 3; ++t)
    for (const PhMatrix4f &pose : low)
      detector.observe(depthOf(pose, {kChair, kCrate}), lens(), pose);
  EXPECT_FALSE(detector.added().empty());
}

// ── The asset ────────────────────────────────────────────────────────────

namespace {

class FakeDepthCamera final : public PhSensorSourceResource {
public:
  FakeDepthCamera() { setSensors({depth}); }
  std::shared_ptr<PhDepthSensor> depth =
      std::make_shared<PhDepthSensor>("Depth");
  int64_t time = 1'000'000'000;
  // The next frame's time: 30 frames a second.
  int64_t next() { return time += 33'000'000; }
  void show(const PhMatrix4f &pose, const std::vector<Box> &boxes, int64_t at) {
    PhDepthFrame frame;
    frame.stamp.hostTimeNs = at;
    frame.depth = std::make_shared<PhImage>(depthOf(pose, boxes));
    frame.intrinsics = lens();
    depth->publish(std::move(frame));
  }
};

// A SLAM as the detector sees one: where the camera is, and the map.
class FakeSlam final : public PhSensorSourceResource {
public:
  FakeSlam() { setSensors({pose, map}); }
  std::shared_ptr<PhPoseSensor> pose = std::make_shared<PhPoseSensor>("Pose");
  std::shared_ptr<PhPointCloudSensor> map =
      std::make_shared<PhPointCloudSensor>("Map");
  void at(const PhMatrix4f &where, int64_t time) {
    PhPoseFrame frame;
    frame.stamp.hostTimeNs = time;
    const Eigen::Matrix4f m = where.toEigen();
    frame.position = PhVector3f(m(0, 3), m(1, 3), m(2, 3));
    frame.rotation =
        PhQuaternionf(PhMatrix3f(m.block<3, 3>(0, 0))).normalized();
    pose->publish(frame);
  }
};

bool waitFor(const std::function<bool()> &done, double seconds = 10.0) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < until) {
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
  }
  return done();
}

bool has(const PhObjectSensor &objects, const std::string &label) {
  const auto frame = objects.latest();
  return frame && std::ranges::any_of(frame->objects, [&](const auto &o) {
           return o.label == label;
         });
}

} // namespace

// A camera standing still learns the room, then the chair is taken away.
TEST(PhChangeDetectorResource, AStillCameraLearnsThenSeesWhatWasTaken) {
  auto camera = std::make_shared<FakeDepthCamera>();
  PhChangeDetectorResource changes;
  changes.setSource(PhRef<PhSensorSourceResource>(camera));
  changes.setLearnTime(0.5f);
  changes.enable();
  const auto objects = changes.find<PhObjectSensor>("Objects");
  const auto points = changes.find<PhPointCloudSensor>("Changes");
  ASSERT_TRUE(objects && points);
  const PhMatrix4f pose = round()[1];
  ASSERT_TRUE(waitFor([&] {
    camera->show(pose, {kChair}, camera->next());
    return changes.getReferencePoints() > 0;
  })) << changes.getStatus().message;
  ASSERT_TRUE(waitFor([&] {
    camera->show(pose, {}, camera->next());
    return has(*objects, "removed");
  })) << changes.getStatus().message;
  EXPECT_FALSE(has(*objects, "added"));
  ASSERT_TRUE(points->latest() && points->latest()->points);
  EXPECT_GT(points->latest()->points->getPointCount(), 10u);

  // Taken again, what is there now is the reference: nothing has changed.
  changes.takeReference();
  ASSERT_TRUE(waitFor([&] {
    camera->show(pose, {}, camera->next());
    return changes.getReferencePoints() > 0 && objects->latest() &&
           objects->latest()->objects.empty();
  })) << changes.getStatus().message;
  changes.disable();
}

// A camera going round, placed by a SLAM and held up to its map: the crate
// brought in is added, where it is in the map.
TEST(PhChangeDetectorResource, AMovingCameraIsHeldUpToASlamsMap) {
  PhMapChangeDetector learnt = ::learnt({kChair});
  auto camera = std::make_shared<FakeDepthCamera>();
  auto slam = std::make_shared<FakeSlam>();
  {
    std::vector<PhPointCloud::Point> map;
    for (const PhVector3f &p : learnt.reference())
      map.push_back({p, PhColor::White, 0.0f});
    auto cloud = std::make_shared<PhPointCloud>();
    cloud->setPoints(map);
    slam->map->publish(PhPointCloudFrame{{}, std::move(cloud), 0.0f, 0.0f});
  }
  PhChangeDetectorResource changes;
  changes.setSource(PhRef<PhSensorSourceResource>(camera));
  changes.setPoseSource(PhRef<PhSensorSourceResource>(slam));
  changes.setReferenceSource(PhRef<PhSensorSourceResource>(slam));
  changes.enable();
  const auto objects = changes.find<PhObjectSensor>("Objects");
  const auto poses = round();
  size_t i = 0;
  ASSERT_TRUE(waitFor([&] {
    const PhMatrix4f &pose = poses[i++ % poses.size()];
    const int64_t at = camera->next();
    slam->at(pose, at);
    camera->show(pose, {kChair, kCrate}, at);
    return has(*objects, "added");
  })) << changes.getStatus().message;
  EXPECT_EQ(changes.getReferencePoints(),
            static_cast<int>(learnt.reference().size()));
  const auto frame = objects->latest();
  const auto crate = std::ranges::find(frame->objects, std::string("added"),
                                       &PhTrackedObject::label);
  EXPECT_NEAR(crate->position.x(), -1.05f, 0.15f);
  // Its foot is within the margin of the floor, which is no change: it
  // stands that much above it.
  EXPECT_NEAR(crate->position.y(), 0.1f, 0.05f);
  EXPECT_NEAR(crate->position.y() + crate->height, 0.5f, 0.06f);
  EXPECT_FALSE(has(*objects, "removed"));
  changes.disable();
}

// ── A reference from another day ─────────────────────────────────────────

namespace {

// Answers a known move, and says what it was asked.
class KnownMove final : public PhRegistrationProvider {
public:
  explicit KnownMove(PhMatrix4f move) : move(move) {}
  PhMatrix4f move;
  std::atomic<int> calls{0};
  std::atomic<uint32_t> sourcePoints{0}, targetPoints{0};
  std::atomic<bool> upright{false};

  std::string name() const override { return "Known Move"; }
  std::vector<PhRegistrationMethod> methods() const override {
    return {{"Known", "The move it was given."}};
  }
  bool align(const PhPointCloud &source, const PhPointCloud &target,
             const PhRegistrationSettings &settings, std::stop_token,
             PhRegistration &out, std::string &) override {
    ++calls;
    sourcePoints = source.getPointCount();
    targetPoints = target.getPointCount();
    upright = settings.upright;
    out.found = true;
    out.transform = move;
    out.fitness = 0.8f;
    out.rmse = 0.01f;
    return true;
  }
};

std::filesystem::path scratchFile(const std::string &name) {
  const auto folder =
      std::filesystem::temp_directory_path() /
      ("ph-changes-" +
       std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
  std::filesystem::create_directories(folder);
  return folder / name;
}

PhVector3f moved(const PhMatrix4f &m, const PhVector3f &p) {
  const Eigen::Vector4f q =
      m.toEigen() * Eigen::Vector4f(p.x(), p.y(), p.z(), 1.0f);
  return PhVector3f(q.x(), q.y(), q.z());
}

} // namespace

// Mapped one day and saved; the next, today's SLAM starts somewhere else, so
// its map is turned and shifted from the saved one. The saved reference is
// found in today's map, and the crate brought in since is told where it is
// in today's.
TEST(PhChangeDetectorResource, AReferenceFileIsFoundInTodaysMap) {
  const auto file = scratchFile("found.ply");
  std::filesystem::remove(file);
  PhMapChangeDetector learnt = ::learnt({kChair});

  // The first day: the SLAM's map is the reference, saved.
  {
    auto camera = std::make_shared<FakeDepthCamera>();
    auto slam = std::make_shared<FakeSlam>();
    std::vector<PhPointCloud::Point> map;
    for (const PhVector3f &p : learnt.reference())
      map.push_back({p, PhColor::White, 0.0f});
    auto cloud = std::make_shared<PhPointCloud>();
    cloud->setPoints(map);
    slam->map->publish(PhPointCloudFrame{{}, std::move(cloud), 0.0f, 0.0f});
    PhChangeDetectorResource changes;
    changes.setSource(PhRef<PhSensorSourceResource>(camera));
    changes.setPoseSource(PhRef<PhSensorSourceResource>(slam));
    changes.setReferenceSource(PhRef<PhSensorSourceResource>(slam));
    changes.setReferenceFile(file.string());
    changes.enable();
    ASSERT_TRUE(waitFor([&] {
      camera->show(round()[0], {kChair}, camera->next());
      return changes.getReferencePoints() > 0;
    })) << changes.getStatus().message;
    changes.saveReference();
    ASSERT_TRUE(waitFor([&] {
      camera->show(round()[0], {kChair}, camera->next());
      return std::filesystem::exists(file);
    })) << changes.getStatus().message;
    changes.disable();
  }

  // Today: today's map -> the first day's is a turn of 40 degrees and a step.
  const PhMatrix4f todayToSaved = poseAt(0.7f, 0.0f, -0.4f, 40.0f);
  const PhMatrix4f savedToToday(todayToSaved.toEigen().inverse());
  PhTestProviders providers;
  auto known = std::make_shared<KnownMove>(todayToSaved);
  providers.add(known);

  auto camera = std::make_shared<FakeDepthCamera>();
  auto slam = std::make_shared<FakeSlam>();
  PhMapChangeDetector seenToday = ::learnt({kChair, kCrate});
  std::vector<PhPointCloud::Point> map;
  for (const PhVector3f &p : seenToday.reference())
    map.push_back({moved(savedToToday, p), PhColor::White, 0.0f});
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(map);
  slam->map->publish(PhPointCloudFrame{{}, std::move(cloud), 0.0f, 0.0f});

  PhChangeDetectorResource changes;
  changes.setSource(PhRef<PhSensorSourceResource>(camera));
  changes.setPoseSource(PhRef<PhSensorSourceResource>(slam));
  changes.setReferenceFile(file.string());
  EXPECT_FALSE(changes.isAligned());
  changes.enable();
  const auto objects = changes.find<PhObjectSensor>("Objects");
  const auto poses = round();
  // The crate, taken back to the saved map's frame. Seen from one side
  // only, it is a box short of where it stands; seen round, where it is.
  const auto crateThere = [&]() -> std::optional<PhVector3f> {
    const auto frame = objects->latest();
    if (!frame)
      return std::nullopt;
    const auto crate = std::ranges::find(frame->objects, std::string("added"),
                                         &PhTrackedObject::label);
    if (crate == frame->objects.end())
      return std::nullopt;
    return moved(todayToSaved, crate->position);
  };
  size_t i = 0;
  ASSERT_TRUE(waitFor([&] {
    const PhMatrix4f pose(savedToToday.toEigen() *
                          poses[i++ % poses.size()].toEigen());
    const int64_t at = camera->next();
    slam->at(pose, at);
    camera->show(poses[(i - 1) % poses.size()], {kChair, kCrate}, at);
    const auto there = crateThere();
    return there && std::abs(there->x() + 1.05f) < 0.15f;
  })) << changes.getStatus().message;

  EXPECT_EQ(changes.getReferencePoints(),
            static_cast<int>(learnt.reference().size()));
  EXPECT_TRUE(changes.isAligned());
  EXPECT_FLOAT_EQ(changes.getAlignFitness(), 0.8f);
  EXPECT_TRUE(changes.getMapToReference().toEigen().isApprox(
      todayToSaved.toEigen(), 1e-5f));
  // Today's map searched for the saved one, both whole, kept upright.
  EXPECT_GE(known->calls.load(), 1);
  EXPECT_EQ(known->sourcePoints.load(), map.size());
  EXPECT_EQ(known->targetPoints.load(), learnt.reference().size());
  EXPECT_TRUE(known->upright.load());

  // Told in today's map: taken back to the saved one's, where the crate is
  // (as the same check against a map of today's finds it).
  const auto frame = objects->latest();
  const auto crate = std::ranges::find(frame->objects, std::string("added"),
                                       &PhTrackedObject::label);
  const PhVector3f there = moved(todayToSaved, crate->position);
  EXPECT_NEAR(there.x(), -1.05f, 0.15f);
  EXPECT_NEAR(there.z(), 0.85f, 0.3f);
  EXPECT_NEAR(there.y(), 0.1f, 0.05f);
  // Square to the saved room's walls, so turned as today's map is from it:
  // 40 degrees less, give or take a quarter turn.
  const float off = std::remainder(
      crate->yaw * 180.0f / std::numbers::pi_v<float> + 40.0f, 90.0f);
  EXPECT_NEAR(off, 0.0f, 8.0f);
  EXPECT_FALSE(has(*objects, "removed"));
  changes.disable();
  std::filesystem::remove(file);
}

// A camera on a stand, put somewhere else than the day the place was mapped:
// with no SLAM, today's map is learnt from it first, and the saved reference
// found in that.
TEST(PhChangeDetectorResource, AStillCameraFindsTheSavedPlace) {
  const auto file = scratchFile("still.ply");
  PhMapChangeDetector learnt = ::learnt({kChair});
  std::vector<PhPointCloud::Point> points;
  for (const PhVector3f &p : learnt.reference())
    points.push_back({p, PhColor::White, 0.0f});
  PhPointCloud saved;
  saved.setPoints(points);
  ASSERT_TRUE(PhWritePointCloud(file.string(), saved));

  // The camera's scene axes are today's map; it stands where round()[1] is.
  const PhMatrix4f stand = round()[1];
  PhTestProviders providers;
  auto known = std::make_shared<KnownMove>(stand);
  providers.add(known);
  auto camera = std::make_shared<FakeDepthCamera>();
  PhChangeDetectorResource changes;
  changes.setSource(PhRef<PhSensorSourceResource>(camera));
  changes.setReferenceFile(file.string());
  changes.setLearnTime(0.3f);
  changes.enable();
  const auto objects = changes.find<PhObjectSensor>("Objects");
  ASSERT_TRUE(waitFor([&] {
    camera->show(stand, {kChair}, camera->next());
    return changes.isAligned();
  })) << changes.getStatus().message;
  EXPECT_GT(known->sourcePoints.load(), 100u);
  ASSERT_TRUE(waitFor([&] {
    camera->show(stand, {}, camera->next());
    return has(*objects, "removed");
  })) << changes.getStatus().message;
  EXPECT_FALSE(has(*objects, "added"));
  changes.disable();
  std::filesystem::remove(file);
}

// A file that is not there says so.
TEST(PhChangeDetectorResource, AMissingReferenceFileIsAnError) {
  auto camera = std::make_shared<FakeDepthCamera>();
  PhChangeDetectorResource changes;
  changes.setSource(PhRef<PhSensorSourceResource>(camera));
  changes.setReferenceFile(scratchFile("nothing.ply").string());
  changes.enable();
  ASSERT_TRUE(waitFor([&] {
    camera->show(round()[0], {}, camera->next());
    return changes.getStatus().severity == PhSeverity::Error;
  })) << changes.getStatus().message;
  EXPECT_EQ(changes.getReferencePoints(), 0);
  changes.disable();
}

// ── Keeping a bent map aligned ───────────────────────────────────────────

namespace {

// Answers as told: a search from nothing gives `found` (or, at the coarser
// voxel, `coarse`); one drawn along from a start gives the start moved by
// `drift`, or nothing when `followFails`.
class Scripted final : public PhRegistrationProvider {
public:
  PhMatrix4f found = PhMatrix4f::Identity();
  std::optional<PhMatrix4f> coarse;
  PhMatrix4f drift = PhMatrix4f::Identity();
  bool followFails = false;
  float fitness = 0.8f;
  std::vector<PhRegistrationSettings> asked;
  std::vector<uint32_t> sourcePoints;

  std::string name() const override { return "Scripted"; }
  std::vector<PhRegistrationMethod> methods() const override {
    return {{"Scripted", "As told."}};
  }
  bool align(const PhPointCloud &source, const PhPointCloud &,
             const PhRegistrationSettings &settings, std::stop_token,
             PhRegistration &out, std::string &) override {
    asked.push_back(settings);
    sourcePoints.push_back(source.getPointCount());
    out.fitness = fitness;
    if (settings.start) {
      out.found = !followFails;
      out.transform = PhMatrix4f(
          Eigen::Matrix4f(drift.toEigen() * settings.start->toEigen()));
      return true;
    }
    out.found = true;
    out.transform = coarse && settings.voxel > 0.2f ? *coarse : found;
    return true;
  }
};

// A floor of points, 10 m by 10 m, one every 10 cm.
std::vector<PhVector3f> floorPoints() {
  std::vector<PhVector3f> points;
  for (float x = -5.0f; x < 5.0f; x += 0.1f)
    for (float z = -5.0f; z < 5.0f; z += 0.1f)
      points.emplace_back(x, 0.0f, z);
  return points;
}

} // namespace

TEST(PhMapAligner, FindsWhenBothScalesAgreeThenFollowsAroundTheCamera) {
  PhTestProviders providers;
  auto scripted = std::make_shared<Scripted>();
  providers.add<PhRegistrationProvider>(scripted);
  const PhMatrix4f there = poseAt(1.0f, 0.0f, 2.0f, 30.0f);
  scripted->found = there;
  scripted->coarse = poseAt(-2.0f, 0.0f, 0.0f, 120.0f); // a symmetry
  PhMapAligner aligner;
  aligner.options.radius = 2.0f;
  aligner.setReference(floorPoints());
  std::string error;
  const PhVector3f camera(1.0f, 1.0f, 1.0f);

  // The scales disagree: not found.
  ASSERT_TRUE(aligner.step(floorPoints(), camera, {}, error)) << error;
  EXPECT_FALSE(aligner.alignment());
  ASSERT_EQ(scripted->asked.size(), 2u);
  EXPECT_FLOAT_EQ(scripted->asked[0].voxel, 0.15f);
  EXPECT_FLOAT_EQ(scripted->asked[1].voxel, 0.25f);
  EXPECT_TRUE(scripted->asked[0].upright);
  // Only today's map around the camera, against the whole saved one.
  EXPECT_LT(scripted->sourcePoints[0], 1300u);
  EXPECT_GT(scripted->sourcePoints[0], 1200u); // pi 2^2 m^2 at 100 a m^2

  // They agree: found.
  scripted->coarse.reset();
  ASSERT_TRUE(aligner.step(floorPoints(), camera, {}, error));
  ASSERT_TRUE(aligner.alignment());
  EXPECT_TRUE(
      aligner.alignment()->transform.toEigen().isApprox(there.toEigen()));
  EXPECT_FALSE(aligner.searching());

  // Then drawn along from where it was, a little each time.
  scripted->drift = poseAt(0.02f, 0.0f, 0.0f, 0.5f);
  scripted->asked.clear();
  ASSERT_TRUE(aligner.step(floorPoints(), camera, {}, error));
  ASSERT_EQ(scripted->asked.size(), 1u);
  ASSERT_TRUE(scripted->asked[0].start);
  EXPECT_TRUE(scripted->asked[0].start->toEigen().isApprox(there.toEigen()));
  EXPECT_FLOAT_EQ(scripted->asked[0].voxel, 0.15f);
  EXPECT_TRUE(aligner.alignment()->transform.toEigen().isApprox(
      scripted->drift.toEigen() * there.toEigen()));
  EXPECT_EQ(aligner.follows(), 1);

  // Following fails over and over (somewhere the saved map never was): kept
  // as it was, then searched for again.
  scripted->followFails = true;
  for (int i = 0; i < PhMapAligner::kLostAfter; ++i) {
    EXPECT_FALSE(aligner.searching());
    ASSERT_TRUE(aligner.step(floorPoints(), camera, {}, error));
  }
  EXPECT_TRUE(aligner.searching());
  EXPECT_TRUE(aligner.alignment());
  // Found somewhere else, no surer: not believed.
  const PhMatrix4f elsewhere = poseAt(3.0f, 0.0f, -2.0f, 100.0f);
  scripted->found = elsewhere;
  scripted->asked.clear();
  ASSERT_TRUE(aligner.step(floorPoints(), camera, {}, error));
  EXPECT_FALSE(scripted->asked[0].start);
  EXPECT_TRUE(aligner.searching());
  // Surer: believed.
  scripted->fitness = 0.95f;
  ASSERT_TRUE(aligner.step(floorPoints(), camera, {}, error));
  EXPECT_FALSE(aligner.searching());
  EXPECT_TRUE(
      aligner.alignment()->transform.toEigen().isApprox(elsewhere.toEigen()));
}

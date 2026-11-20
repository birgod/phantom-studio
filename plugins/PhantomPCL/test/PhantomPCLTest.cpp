#include <codec/PhCodecs.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhTensor.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhPclAlignNode.hpp"
#include "PhPclPointCloud.hpp"
#include "PhPclRegionGrowingNode.hpp"
#include "PhPclRegistration.hpp"
#include "PhPclSegmentation.hpp"
#include "PhPclVoxelDownsampleNode.hpp"

#include <algorithm>
#include <filesystem>
#include <numbers>
#include <numeric>
#include <random>

#include <gtest/gtest.h>
#include <pcl/io/pcd_io.h>
#include <pcl/io/ply_io.h>
#include <pcl/point_types.h>

namespace {

PhPointCloud makeTestCloud() {
  PhPointCloud cloud;
  cloud.setFrameId("pcl_test");
  cloud.setTimestampNs(42);
  cloud.setPoints({
      {PhVector3f(1.0f, 2.0f, 3.0f), PhColor(1.0f, 0.0f, 0.0f, 1.0f), 0.25f},
      {PhVector3f(-1.0f, 0.5f, 4.0f), PhColor(0.0f, 1.0f, 0.0f, 1.0f), 0.75f},
  });
  return cloud;
}

} // namespace

// The engine's PLY / PCD codecs against PCL's own reader and writer: what one
// writes, the other reads, in every PCD body PCL writes (binary_compressed is
// LZF, field after field).
TEST(PhPclPointCloudCodecTest, EngineFilesAndPclFilesReadEachOther) {
  const auto dir = std::filesystem::temp_directory_path() / "phantom_pcl_test";
  std::filesystem::create_directories(dir);

  for (const char *ext : {"pcd", "ply"}) {
    const auto path = (dir / (std::string("engine.") + ext)).string();
    auto *codec = PhPointCloudCodecs().findIf(
        [&](const PhPointCloudCodecInterface &c) { return c.canEncode(ext); });
    ASSERT_NE(codec, nullptr);
    ASSERT_TRUE(codec->encode(path, makeTestCloud()));
    pcl::PointCloud<pcl::PointXYZRGBA> read;
    ASSERT_EQ(std::string(ext) == "pcd" ? pcl::io::loadPCDFile(path, read)
                                        : pcl::io::loadPLYFile(path, read),
              0)
        << ext;
    ASSERT_EQ(read.size(), 2u);
    EXPECT_FLOAT_EQ(read[0].z, 3.0f);
    EXPECT_EQ(read[0].r, 255);
    EXPECT_EQ(read[1].g, 255);
    std::filesystem::remove(path);
  }

  pcl::PointCloud<pcl::PointXYZRGB> written;
  const PhPointCloud source = makeTestCloud();
  for (uint32_t i = 0; i < source.getPointCount(); ++i) {
    PhVector3f position;
    PhColor color;
    source.readPosition(i, position);
    source.readColor(i, color);
    pcl::PointXYZRGB p;
    p.x = position.x();
    p.y = position.y();
    p.z = position.z();
    p.r = PhColor::floatToByte(color.r);
    p.g = PhColor::floatToByte(color.g);
    p.b = PhColor::floatToByte(color.b);
    written.push_back(p);
  }
  auto *pcd = PhPointCloudCodecs().findIf(
      [](const PhPointCloudCodecInterface &c) { return c.canDecode("pcd"); });
  auto *ply = PhPointCloudCodecs().findIf(
      [](const PhPointCloudCodecInterface &c) { return c.canDecode("ply"); });
  ASSERT_NE(pcd, nullptr);
  ASSERT_NE(ply, nullptr);
  const auto check = [](const PhPointCloud &cloud) {
    ASSERT_EQ(cloud.getPointCount(), 2u);
    PhVector3f position;
    PhColor color;
    cloud.readPosition(1, position);
    cloud.readColor(1, color);
    EXPECT_FLOAT_EQ(position.x(), -1.0f);
    EXPECT_FLOAT_EQ(position.z(), 4.0f);
    EXPECT_NEAR(color.g, 1.0f, 1e-3f);
    EXPECT_NEAR(color.r, 0.0f, 1e-3f);
  };
  const auto path = [&](const char *name) { return (dir / name).string(); };
  pcl::PCDWriter pcdWriter;
  ASSERT_EQ(pcdWriter.writeASCII(path("ascii.pcd"), written), 0);
  ASSERT_EQ(pcdWriter.writeBinary(path("binary.pcd"), written), 0);
  ASSERT_EQ(pcdWriter.writeBinaryCompressed(path("compressed.pcd"), written),
            0);
  for (const char *name : {"ascii.pcd", "binary.pcd", "compressed.pcd"}) {
    SCOPED_TRACE(name);
    PhPointCloud cloud;
    ASSERT_TRUE(pcd->decode(path(name), cloud));
    check(cloud);
    std::filesystem::remove(path(name));
  }
  pcl::PLYWriter plyWriter;
  ASSERT_EQ(plyWriter.write(path("ascii.ply"), written, false), 0);
  ASSERT_EQ(plyWriter.write(path("binary.ply"), written, true), 0);
  for (const char *name : {"ascii.ply", "binary.ply"}) {
    SCOPED_TRACE(name);
    PhPointCloud cloud;
    ASSERT_TRUE(ply->decode(path(name), cloud));
    check(cloud);
    std::filesystem::remove(path(name));
  }
}

TEST(PhPclPointCloudTest, RoundTripsThroughPclWithItsHeader) {
  PhPointCloud cloud = makeTestCloud();
  PhMatrix4f pose = PhMatrix4f::Identity();
  pose(1, 1) = -1.0f;
  pose(2, 2) = -1.0f;
  pose(2, 3) = 0.5f;
  cloud.setSensorToLocal(pose);

  auto pcl = PhPcl::toPcl(cloud);
  ASSERT_EQ(pcl->size(), 2u);
  EXPECT_FLOAT_EQ((*pcl)[0].x, 1.0f);
  EXPECT_EQ((*pcl)[0].r, 255);
  EXPECT_EQ(pcl->header.frame_id, "pcl_test");

  PhPointCloud back = PhPcl::fromPcl(*pcl);
  ASSERT_EQ(back.getPointCount(), 2u);
  EXPECT_EQ(back.getFrameId(), "pcl_test");
  EXPECT_TRUE(back.getSensorToLocal().isApprox(pose, 1e-5f));
}

TEST(PhPclVoxelDownsampleNode, MergesPointsSharingAVoxel) {
  // Two tight clusters a metre apart, one red and one blue.
  std::vector<PhPointCloud::Point> points;
  for (int i = 0; i < 10; ++i) {
    const float jitter = 0.001f * i;
    points.push_back({PhVector3f(0.05f + jitter, 0.05f, 0.05f),
                      PhColor(1.0f, 0.0f, 0.0f, 1.0f), 0.0f});
    // Not 1.05: that is exactly ten voxels on, and float rounding would
    // decide which side of the boundary the cluster lands.
    points.push_back({PhVector3f(1.02f + jitter, 0.05f, 0.05f),
                      PhColor(0.0f, 0.0f, 1.0f, 1.0f), 0.0f});
  }
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  cloud->setFrameId("realsense:123");
  cloud->setTimestampNs(5'000'000);
  PhMatrix4f pose = PhMatrix4f::Identity();
  pose(1, 1) = -1.0f;
  pose(2, 2) = -1.0f;
  pose(0, 3) = 0.25f;
  cloud->setSensorToLocal(pose);

  PhPclVoxelDownsampleNode node;
  node.setLeafSize(0.1f);
  node.getInputs()[0]->setValue(PhVariant(cloud));
  node.process();

  auto out = node.getOutputs()[0]->value().getAs<PhPointCloud>();
  ASSERT_TRUE(out);
  ASSERT_EQ(out->getPointCount(), 2u);
  EXPECT_EQ(node.getOutputs()[1]->value().toInteger(), 2);

  // Each survivor is its cluster's centroid in its cluster's colour.
  for (uint32_t i = 0; i < 2; ++i) {
    PhVector3f p;
    PhColor c;
    ASSERT_TRUE(out->readPosition(i, p));
    ASSERT_TRUE(out->readColor(i, c));
    const bool red = p.x() < 0.5f;
    EXPECT_NEAR(p.x(), red ? 0.0545f : 1.0245f, 1e-4f);
    EXPECT_NEAR(c.r, red ? 1.0f : 0.0f, 1.0f / 255.0f);
    EXPECT_NEAR(c.b, red ? 0.0f : 1.0f, 1.0f / 255.0f);
  }

  // Where it was measured from survives the trip through PCL.
  EXPECT_EQ(out->getFrameId(), "realsense:123");
  EXPECT_EQ(out->getTimestampNs(), 5'000'000u);
  EXPECT_TRUE(out->getSensorToLocal().isApprox(pose, 1e-5f));
}

// ── Segmentation and tracking ──────────────────────────────────────────────
// Scenes made up here: flat patches, balls and an L of points, laid out on a
// grid so that nothing depends on a random draw.

namespace {

void addPatch(std::vector<PhPointCloud::Point> &into, const PhVector3f &corner,
              const PhVector3f &across, const PhVector3f &down, int steps,
              const PhColor &colour = PhColor::White) {
  for (int i = 0; i <= steps; ++i)
    for (int j = 0; j <= steps; ++j) {
      const float a = static_cast<float>(i) / steps;
      const float b = static_cast<float>(j) / steps;
      into.push_back({corner + across * a + down * b, colour, 0.0f});
    }
}

void addBall(std::vector<PhPointCloud::Point> &into, const PhVector3f &centre,
             float radius, int rings) {
  constexpr float kPi = 3.14159265f;
  for (int i = 1; i < rings; ++i) {
    const float polar = kPi * i / rings;
    const int around =
        std::max(6, static_cast<int>(2 * rings * std::sin(polar)));
    for (int j = 0; j < around; ++j) {
      const float azimuth = 2.0f * kPi * j / around;
      into.push_back({centre + PhVector3f(std::sin(polar) * std::cos(azimuth),
                                          std::cos(polar),
                                          std::sin(polar) * std::sin(azimuth)) *
                                   radius,
                      PhColor::White, 0.0f});
    }
  }
}

std::shared_ptr<PhPointCloud>
cloudOf(const std::vector<PhPointCloud::Point> &points) {
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  return cloud;
}

PhVector3f centreOf(const PhPointCloud &cloud,
                    const std::vector<int> &indices) {
  PhVector3f sum(0.0f, 0.0f, 0.0f);
  PhVector3f p;
  for (const int i : indices) {
    cloud.readPosition(static_cast<uint32_t>(i), p);
    sum = sum + p;
  }
  return sum / static_cast<float>(indices.size());
}

} // namespace

TEST(PhPclRegionGrowing, AFoldIsTwoSurfaces) {
  // An L: a floor and a wall meeting along x, 2 cm apart point to point.
  std::vector<PhPointCloud::Point> points;
  addPatch(points, PhVector3f(0, 0, 0), PhVector3f(0.6f, 0, 0),
           PhVector3f(0, 0, 0.6f), 30);
  addPatch(points, PhVector3f(0, 0.02f, 0), PhVector3f(0.6f, 0, 0),
           PhVector3f(0, 0.58f, 0), 29);
  const auto cloud = cloudOf(points);
  PhPcl::RegionGrowingSettings settings;
  settings.curvature = 0.05f;
  const PhPcl::Clusters clusters = PhPcl::regionGrowing(*cloud, settings);
  ASSERT_EQ(clusters.size(), 2u);
  std::vector<PhVector3f> centres = {centreOf(*cloud, clusters[0]),
                                     centreOf(*cloud, clusters[1])};
  std::ranges::sort(centres, {}, [](const PhVector3f &c) { return c.y(); });
  EXPECT_NEAR(centres[0].y(), 0.0f, 0.03f); // the floor
  EXPECT_NEAR(centres[0].z(), 0.3f, 0.05f);
  EXPECT_NEAR(centres[1].z(), 0.0f, 0.03f); // the wall
  EXPECT_NEAR(centres[1].y(), 0.3f, 0.05f);

  const auto table = PhPcl::clusterTable(*cloud, clusters);
  ASSERT_TRUE(table);
  EXPECT_EQ(table->shape(), (std::vector<int64_t>{2, 10}));
}

TEST(PhPclSupervoxels, APatchDoesNotCrossAColourEdge) {
  // Two flat squares side by side, red and blue, seen from a metre away.
  std::vector<PhPointCloud::Point> points;
  addPatch(points, PhVector3f(-0.4f, -0.2f, 1.0f), PhVector3f(0.4f, 0, 0),
           PhVector3f(0, 0.4f, 0), 80, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  addPatch(points, PhVector3f(0.005f, -0.2f, 1.0f), PhVector3f(0.4f, 0, 0),
           PhVector3f(0, 0.4f, 0), 80, PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  const auto cloud = cloudOf(points);
  PhPcl::SupervoxelSettings settings;
  settings.voxelResolution = 0.01f;
  settings.seedResolution = 0.08f;
  settings.colourImportance = 1.0f;
  const PhPcl::Supervoxels found = PhPcl::supervoxels(*cloud, settings);
  ASSERT_GT(found.clusters.size(), 4u);
  EXPECT_EQ(found.centroids.getPointCount(), found.clusters.size());
  EXPECT_FALSE(found.adjacency.empty());
  size_t covered = 0;
  for (const auto &cluster : found.clusters) {
    covered += cluster.size();
    int red = 0;
    for (const int i : cluster) {
      PhColor c;
      cloud->readColor(static_cast<uint32_t>(i), c);
      red += c.r > 0.5f;
    }
    EXPECT_TRUE(red == 0 || red == static_cast<int>(cluster.size()))
        << red << " red of " << cluster.size();
  }
  EXPECT_GT(covered, points.size() * 9 / 10);
  for (const auto &[a, b] : found.adjacency) {
    EXPECT_LT(a, b);
    EXPECT_LT(static_cast<size_t>(b), found.clusters.size());
  }
}

TEST(PhPclMinCut, TheSeedsBallComesAwayFromTheOther) {
  std::vector<PhPointCloud::Point> points;
  addBall(points, PhVector3f(0, 0, 2), 0.1f, 20);
  const size_t first = points.size();
  addBall(points, PhVector3f(0.5f, 0, 2), 0.1f, 20);
  const auto cloud = cloudOf(points);
  PhPcl::MinCutSettings settings;
  settings.seed = PhVector3f(0, 0, 2);
  settings.radius = 0.25f;
  settings.sigma = 0.02f;
  const PhPcl::MinCut cut = PhPcl::minCut(*cloud, settings);
  EXPECT_EQ(cut.object.size() + cut.rest.size(), points.size());
  int fromFirst = 0;
  for (const int i : cut.object)
    fromFirst += static_cast<size_t>(i) < first;
  EXPECT_EQ(fromFirst, static_cast<int>(cut.object.size()));
  EXPECT_GT(cut.object.size(), first * 9 / 10);
  EXPECT_GT(cut.flow, 0.0);
}

TEST(PhPclParticleTracker, FollowsAShapeAsItMoves) {
  // An L of points, then the same L moved a little at a time.
  std::vector<PhPointCloud::Point> shape;
  addPatch(shape, PhVector3f(0, 0, 1), PhVector3f(0.2f, 0, 0),
           PhVector3f(0, 0.05f, 0), 20);
  addPatch(shape, PhVector3f(0, 0.05f, 1), PhVector3f(0.05f, 0, 0),
           PhVector3f(0, 0.15f, 0), 10);
  const auto reference = cloudOf(shape);
  const PhVector3f start = centreOf(*reference, [&] {
    std::vector<int> all(shape.size());
    std::iota(all.begin(), all.end(), 0);
    return all;
  }());

  PhPcl::ParticleTrackerSettings settings;
  settings.leafSize = 0.01f;
  PhPcl::ParticleTracker tracker;
  tracker.setReference(*reference, settings);
  ASSERT_TRUE(tracker.hasReference());
  EXPECT_NEAR(tracker.position().x(), start.x(), 1e-4f);

  // PCL seeds its particles from random_device, so every run differs: moving
  // for 40 steps and then holding still for 20 asks where it caught up to, not
  // how far behind one draw happened to be.
  PhVector3f offset(0, 0, 0);
  for (int step = 0; step < 60; ++step) {
    if (step < 40)
      offset = offset + PhVector3f(0.004f, 0.0f, -0.002f);
    std::vector<PhPointCloud::Point> moved = shape;
    for (auto &p : moved)
      p.position = p.position + offset;
    // And something else in the room.
    addBall(moved, PhVector3f(-0.5f, 0, 1.5f), 0.1f, 12);
    ASSERT_TRUE(tracker.track(*cloudOf(moved)));
  }
  EXPECT_NEAR(tracker.position().x(), start.x() + offset.x(), 0.02f);
  EXPECT_NEAR(tracker.position().y(), start.y() + offset.y(), 0.02f);
  EXPECT_NEAR(tracker.position().z(), start.z() + offset.z(), 0.02f);
  EXPECT_GT(tracker.placedReference().getPointCount(), 10u);
  // As sure as it is now, KLD keeps only a few.
  EXPECT_GT(tracker.particles().getPointCount(), 0u);
}

TEST(PhPclNodes, RunOnANewCloudOrNewSettingsAndNotOtherwise) {
  std::vector<PhPointCloud::Point> points;
  addPatch(points, PhVector3f(0, 0, 0), PhVector3f(0.6f, 0, 0),
           PhVector3f(0, 0, 0.6f), 30);
  auto cloud = cloudOf(points);
  PhPclRegionGrowingNode node;
  node.findInput("pointCloud")->setValue(PhVariant(cloud));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  node.onProcessTick();
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 1.0);
  const auto out = node.findOutput("pointCloud")->value().getAs<PhPointCloud>();
  ASSERT_TRUE(out);
  EXPECT_EQ(out->getPointCount(), points.size());
  ASSERT_TRUE(node.findOutput("clusters")->value().getAs<PhTensor>());

  // The same cloud again: nothing to do.
  EXPECT_FALSE(node.prepareJob());
  // A setting changed: again.
  ASSERT_TRUE(node.setProperty("smallest", PhVariant(5000)));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  node.onProcessTick();
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 0.0);
}

TEST(PhPclNodes, EveryKindIsMadeByName) {
  for (const char *name :
       {"PclRegionGrowingNode", "PclSupervoxelNode", "PclMinCutNode",
        "PclParticleTrackerNode", "PclAlignNode"}) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(name);
    ASSERT_TRUE(type) << name;
    EXPECT_EQ(PhTypeChain::metadataString(type, PhMeta::Category, ""), "CV")
        << name;
  }
}

// ── Registration ───────────────────────────────────────────────────────────

namespace {

constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;

// A shape with nothing to slide along: a seat, a back, an arm at one side
// (without it, seat and back are both flat along x, and the shape could slide
// that way held only by its edges) and one leg, of different sizes.
// `density` times as many points each way: a scan samples a surface on a grid
// of its own, never the model's.
std::vector<PhPointCloud::Point> chair(float density = 1.0f) {
  const auto steps = [density](int n) {
    return static_cast<int>(std::lround(n * density));
  };
  std::vector<PhPointCloud::Point> points;
  addPatch(points, PhVector3f(0, 0.4f, 0), PhVector3f(0, 0.25f, 0),
           PhVector3f(0, 0, 0.35f), steps(16));
  addPatch(points, PhVector3f(0, 0.4f, 0), PhVector3f(0.4f, 0, 0),
           PhVector3f(0, 0, 0.35f), steps(24));
  addPatch(points, PhVector3f(0, 0.4f, 0.35f), PhVector3f(0.4f, 0, 0),
           PhVector3f(0, 0.45f, 0.05f), steps(24));
  addPatch(points, PhVector3f(0, 0, 0), PhVector3f(0.04f, 0, 0),
           PhVector3f(0, 0.4f, 0), steps(12));
  return points;
}

PhMatrix4f poseOf(const PhVector3f &position, const PhVector3f &degrees) {
  PhMatrix4f pose = PhMatrix4f::Identity();
  pose.toEigen().block<3, 3>(0, 0) =
      PhQuaternionf::fromEulerYXZ(degrees * kDegree)
          .toEigen()
          .toRotationMatrix();
  pose.toEigen().block<3, 1>(0, 3) = position.toEigen();
  return pose;
}

// The shape where `pose` puts it, a little noisy, on a floor, with a ball
// beside it.
std::shared_ptr<PhPointCloud>
sceneWith(const std::vector<PhPointCloud::Point> &shape, const PhMatrix4f &pose,
          uint32_t seed = 3) {
  std::mt19937 random(seed);
  std::normal_distribution<float> grain(0.0f, 0.002f);
  std::vector<PhPointCloud::Point> points;
  const Eigen::Matrix4f m = pose.toEigen();
  for (const auto &p : shape) {
    const Eigen::Vector4f moved =
        m *
        Eigen::Vector4f(p.position.x(), p.position.y(), p.position.z(), 1.0f);
    points.push_back(
        {PhVector3f(moved.x() + grain(random), moved.y() + grain(random),
                    moved.z() + grain(random)),
         PhColor::White, 0.0f});
  }
  addPatch(points, PhVector3f(-1.0f, -0.01f, -1.0f), PhVector3f(3.0f, 0, 0),
           PhVector3f(0, 0, 3.0f), 60);
  addBall(points, PhVector3f(1.2f, 0.2f, 0.4f), 0.2f, 14);
  return cloudOf(points);
}

float turnBetween(const PhMatrix4f &a, const PhMatrix4f &b) {
  const Eigen::Matrix3f ra = a.toEigen().block<3, 3>(0, 0);
  const Eigen::Matrix3f rb = b.toEigen().block<3, 3>(0, 0);
  return Eigen::AngleAxisf(ra.transpose() * rb).angle() / kDegree;
}

float moveBetween(const PhMatrix4f &a, const PhMatrix4f &b) {
  return (a.toEigen().block<3, 1>(0, 3) - b.toEigen().block<3, 1>(0, 3)).norm();
}

} // namespace

TEST(PhPclAlign, FindsTheShapeFromNearItEachWay) {
  const auto shape = cloudOf(chair());
  const PhMatrix4f truth =
      poseOf(PhVector3f(0.3f, 0.0f, 0.5f), PhVector3f(0.0f, 25.0f, 0.0f));
  // ⚠️ Sampled on a grid of its own: made from the shape's own points, plain
  // point to point stops a grid spacing along a flat face (each point lands on
  // a neighbour and nothing pulls), 1 to 3 cm off however many steps. A scan
  // never samples a surface on the model's grid.
  const auto scene = sceneWith(chair(1.37f), truth);
  // Off by 8 cm and 10 degrees.
  const PhMatrix4f guess =
      poseOf(PhVector3f(0.36f, 0.04f, 0.45f), PhVector3f(4.0f, 15.0f, -3.0f));
  for (const auto method :
       {PhPcl::AlignMethod::PointToPoint, PhPcl::AlignMethod::PointToPlane,
        PhPcl::AlignMethod::Generalized}) {
    PhPcl::AlignSettings settings;
    settings.method = method;
    settings.leafSize = 0.01f;
    settings.maxDistance = 0.15f;
    settings.iterations = 80;
    const PhPcl::Alignment found =
        PhPcl::align(*shape, *scene, guess, settings);
    const int which = static_cast<int>(method);
    ASSERT_TRUE(found.converged) << which;
    EXPECT_LT(moveBetween(found.transform, truth), 0.005f) << which;
    EXPECT_LT(turnBetween(found.transform, truth), 0.5f) << which;
    EXPECT_LT(found.error, 0.01) << which;
  }
}

TEST(PhPclAlign, AnswersNothingForTooFewPoints) {
  const auto empty = std::make_shared<PhPointCloud>();
  const PhPcl::Alignment found =
      PhPcl::align(*empty, *cloudOf(chair()), PhMatrix4f::Identity(),
                   PhPcl::AlignSettings{});
  EXPECT_FALSE(found.converged);
}

TEST(PhPclAlignNode, FollowsTheShapeAsItMoves) {
  PhPclAlignNode node;
  node.settings.maxDistance = 0.12f;
  node.findInput("reference")->setValue(PhVariant(cloudOf(chair())));
  // The guess: where it starts.
  node.findInput("position")
      ->setValue(PhVariant(std::make_shared<PhVector3f>(0.02f, 0.0f, 0.02f)));
  PhMatrix4f truth = PhMatrix4f::Identity();
  for (int step = 0; step < 15; ++step) {
    // 2 cm and 3 degrees a step: far more than the guess, little each time.
    truth = poseOf(PhVector3f(0.02f * step, 0.0f, 0.0f),
                   PhVector3f(0.0f, 3.0f * step, 0.0f));
    node.findInput("pointCloud")
        ->setValue(PhVariant(sceneWith(chair(1.37f), truth, 10 + step)));
    ASSERT_TRUE(node.prepareJob()) << step;
    node.runJob();
    node.publishResult();
    node.onProcessTick();
    ASSERT_TRUE(node.findOutput("converged")->value().toBool()) << step;
  }
  const auto position =
      node.findOutput("position")->value().getAs<PhVector3f>();
  const auto rotation =
      node.findOutput("rotation")->value().getAs<PhVector3f>();
  ASSERT_TRUE(position && rotation);
  EXPECT_NEAR(position->x(), 0.28f, 0.006f);
  EXPECT_NEAR(rotation->y(), 42.0f, 0.6f);
  const auto rows = node.findOutput("transform")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  EXPECT_EQ(rows->shape(), (std::vector<int64_t>{4, 4}));
  EXPECT_NEAR(rows->floatData()[3], position->x(), 1e-6f) << "row by row";
  const auto placed =
      node.findOutput("pointCloud")->value().getAs<PhPointCloud>();
  ASSERT_TRUE(placed);
  EXPECT_EQ(placed->getPointCount(), chair().size());
}

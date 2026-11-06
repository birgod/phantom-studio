#include "PhPclPointCloud.hpp"
#include "PhPclPointCloudCodec.hpp"
#include "PhPclRegionGrowingNode.hpp"
#include "PhPclSegmentation.hpp"
#include "PhPclVoxelDownsampleNode.hpp"
#include <PhCodecs.hpp>
#include <PhGraphPort.hpp>
#include <PhPointCloud.hpp>
#include <PhReflection.hpp>
#include <PhTensor.hpp>
#include <PhTypeChain.hpp>
#include <PhTypeRegistry.hpp>
#include <algorithm>
#include <filesystem>
#include <gtest/gtest.h>
#include <numeric>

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

void expectCloudShape(const PhPointCloud &cloud) {
  ASSERT_TRUE(cloud.isValid());
  EXPECT_EQ(cloud.getPointCount(), 2u);

  PhVector3f position;
  PhColor color;
  float intensity = 0.0f;
  ASSERT_TRUE(cloud.readPosition(0, position));
  ASSERT_TRUE(cloud.readColor(0, color));
  ASSERT_TRUE(cloud.readIntensity(0, intensity));
  EXPECT_FLOAT_EQ(position.x(), 1.0f);
  EXPECT_FLOAT_EQ(position.y(), 2.0f);
  EXPECT_FLOAT_EQ(position.z(), 3.0f);
  EXPECT_NEAR(color.r, 1.0f, 1.0f / 255.0f);
  EXPECT_NEAR(color.g, 0.0f, 1.0f / 255.0f);
  EXPECT_NEAR(color.b, 0.0f, 1.0f / 255.0f);
  EXPECT_FLOAT_EQ(intensity, 0.25f);
}

} // namespace

// The codec is a reflected type, found by the registry without a registration
// call -- see PhPCLPlugin::initialize.
TEST(PhantomPCLPluginTest, CodecIsDiscoveredThroughReflection) {
  EXPECT_NE(
      PhPointCloudCodecs().findIf([](const PhPointCloudCodecInterface &c) {
        return c.canDecode("pcd");
      }),
      nullptr);
  EXPECT_NE(
      PhPointCloudCodecs().findIf([](const PhPointCloudCodecInterface &c) {
        return c.canEncode("ply");
      }),
      nullptr);
}

TEST(PhPclPointCloudCodecTest, RoundTripsPcdAndPly) {
  PhPclPointCloudCodec codec;
  const auto dir = std::filesystem::temp_directory_path() / "phantom_pcl_test";
  std::filesystem::create_directories(dir);

  for (const char *ext : {"pcd", "ply"}) {
    const auto path = dir / (std::string("cloud.") + ext);

    ASSERT_TRUE(codec.encode(path.string(), makeTestCloud()));

    PhPointCloud decoded;
    ASSERT_TRUE(codec.decode(path.string(), decoded));
    expectCloudShape(decoded);

    std::error_code ec;
    std::filesystem::remove(path, ec);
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
  for (const char *name : {"PclRegionGrowingNode", "PclSupervoxelNode",
                           "PclMinCutNode", "PclParticleTrackerNode"}) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(name);
    ASSERT_TRUE(type) << name;
    EXPECT_EQ(PhTypeChain::metadataString(type, PhMeta::Category, ""), "CV")
        << name;
  }
}

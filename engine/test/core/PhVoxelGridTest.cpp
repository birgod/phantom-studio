#include <core/PhVoxelGrid.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/cv/PhVoxelizeNode.hpp>

#include <gtest/gtest.h>

TEST(PhVoxelGrid, VoxelsLineUpOnTheOriginWhateverThePoints) {
  PhVoxelGrid grid(0.1f);
  grid.insert(PhVector3f(0.05f, -0.05f, 0.25f));
  grid.insert(PhVector3f(0.09f, -0.01f, 0.21f));
  grid.insert(PhVector3f(-0.01f, 0.0f, 0.0f));
  ASSERT_EQ(grid.size(), 2u);
  EXPECT_EQ(grid.countAt(PhVector3i(0, -1, 2)), 2u);
  EXPECT_EQ(grid.countAt(PhVector3i(-1, 0, 0)), 1u);
  EXPECT_EQ(grid.countAt(PhVector3i(0, 0, 0)), 0u);
  EXPECT_TRUE(grid.centreOf(PhVector3i(-1, 0, 0))
                  .isApprox(PhVector3f(-0.05f, 0.05f, 0.05f)));

  const PhAABB bounds = grid.bounds();
  EXPECT_NEAR(bounds.min.x(), -0.1f, 1e-6f);
  EXPECT_NEAR(bounds.max.z(), 0.3f, 1e-6f);

  // In z, y, x order, so the same points give the same list.
  const auto voxels = grid.voxels();
  ASSERT_EQ(voxels.size(), 2u);
  EXPECT_EQ(voxels[0].index, PhVector3i(-1, 0, 0));
  EXPECT_TRUE(voxels[1].centroid.isApprox(PhVector3f(0.07f, -0.03f, 0.23f)));
}

TEST(PhVoxelGrid, ACloudGoesInThroughItsPoseAndComesOutAsCentres) {
  PhPointCloud cloud;
  cloud.setPoints(
      {{PhVector3f(0.01f, 0.01f, 0.01f), PhColor(1.0f, 0.0f, 0.0f), 0},
       {PhVector3f(0.03f, 0.01f, 0.01f), PhColor(0.0f, 0.0f, 1.0f), 0},
       {PhVector3f(0.5f, 0.5f, 0.5f), PhColor::White, 0}});
  PhMatrix4f toGrid = PhMatrix4f::Identity();
  toGrid(0, 3) = 1.0f;
  PhVoxelGrid grid(0.1f);
  grid.insert(cloud, toGrid);
  EXPECT_EQ(grid.countAt(PhVector3i(10, 0, 0)), 2u);

  // The lone point is a stray reading: at least 2 leaves only the pair.
  const PhPointCloud centres = grid.toPointCloud(PhVoxelPoint::Centre, 2);
  ASSERT_EQ(centres.getPointCount(), 1u);
  PhVector3f p;
  PhColor c;
  float points = 0;
  centres.readPosition(0, p);
  centres.readColor(0, c);
  centres.readIntensity(0, points);
  EXPECT_TRUE(p.isApprox(PhVector3f(1.05f, 0.05f, 0.05f)));
  EXPECT_NEAR(c.r, 0.5f, 1.0f / 255.0f);
  EXPECT_NEAR(c.b, 0.5f, 1.0f / 255.0f);
  EXPECT_EQ(points, 2.0f);
}

TEST(PhVoxelizeNode, MergesPointsSharingAVoxel) {
  // Two tight clusters a metre apart, one red and one blue.
  std::vector<PhPointCloud::Point> points;
  for (int i = 0; i < 10; ++i) {
    const float jitter = 0.001f * i;
    points.push_back({PhVector3f(0.02f + jitter, 0.05f, 0.05f),
                      PhColor(1.0f, 0.0f, 0.0f, 1.0f), 0.0f});
    points.push_back({PhVector3f(1.02f + jitter, 0.05f, 0.05f),
                      PhColor(0.0f, 0.0f, 1.0f, 1.0f), 0.0f});
  }
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  cloud->setFrameId("realsense:123");
  cloud->setTimestampNs(5'000'000);
  PhMatrix4f pose = PhMatrix4f::Identity();
  pose(1, 1) = -1.0f;
  pose(0, 3) = 0.25f;
  cloud->setSensorToLocal(pose);

  PhVoxelizeNode node;
  node.setVoxelSize(0.1f);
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
    EXPECT_NEAR(p.x(), red ? 0.0245f : 1.0245f, 1e-4f);
    EXPECT_NEAR(c.r, red ? 1.0f : 0.0f, 1.0f / 255.0f);
    EXPECT_NEAR(c.b, red ? 0.0f : 1.0f, 1.0f / 255.0f);
  }
  // Where it was measured from goes with it.
  EXPECT_EQ(out->getFrameId(), "realsense:123");
  EXPECT_EQ(out->getTimestampNs(), 5'000'000u);
  EXPECT_TRUE(out->getSensorToLocal().isApprox(pose, 1e-5f));
}

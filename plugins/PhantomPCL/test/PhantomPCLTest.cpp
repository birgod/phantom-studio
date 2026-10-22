#include "PhPclPointCloud.hpp"
#include "PhPclPointCloudCodec.hpp"
#include "PhPclVoxelDownsampleNode.hpp"
#include <PhGraphPort.hpp>
#include <PhCodecs.hpp>
#include <PhPointCloud.hpp>
#include <filesystem>
#include <gtest/gtest.h>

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
  EXPECT_NE(PhPointCloudCodecs().findIf([](const PhPointCloudCodecInterface &c) {
    return c.canDecode("pcd");
  }),
            nullptr);
  EXPECT_NE(PhPointCloudCodecs().findIf([](const PhPointCloudCodecInterface &c) {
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

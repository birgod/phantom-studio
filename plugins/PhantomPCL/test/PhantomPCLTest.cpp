#include "PhPCLPlugin.hpp"
#include "PhPclPointCloudCodec.hpp"
#include <PhPointCloud.hpp>
#include <PhPointCloudCodecRegistry.hpp>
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

TEST(PhantomPCLPluginTest, RegistersPointCloudCodec) {
  PhPCLPlugin plugin;

  ASSERT_TRUE(plugin.initialize());
  EXPECT_NE(PhPointCloudCodecRegistry::getInstance().findDecoder("pcd"),
            nullptr);
  EXPECT_NE(PhPointCloudCodecRegistry::getInstance().findEncoder("ply"),
            nullptr);

  plugin.finalize();
  EXPECT_EQ(PhPointCloudCodecRegistry::getInstance().findDecoder("pcd"),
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

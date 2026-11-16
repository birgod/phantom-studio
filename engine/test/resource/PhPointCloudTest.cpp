#include <codec/PhCodecs.hpp>
#include <core/PhPointCloud.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>

#include <gtest/gtest.h>

namespace {

class FakePointCloudCodec : public PhPointCloudCodecInterface {
public:
  static constexpr const char *CodecName = "fake-point-cloud";

  const char *name() const override { return CodecName; }

  bool canDecode(const char *ext) const override {
    return ext && std::string(ext) == "fakepc";
  }

  bool decode(const std::string &, PhPointCloud &out,
              const PhPointCloudCodecParams & = {}) const override {
    out.setPoints({
        {PhVector3f(2.0f, 0.0f, 0.0f), PhColor::White, 1.0f},
        {PhVector3f(0.0f, 3.0f, 0.0f), PhColor::White, 2.0f},
    });
    return true;
  }

  bool canEncode(const char *ext) const override {
    return ext && std::string(ext) == "fakepc";
  }

  bool encode(const std::string &, const PhPointCloud &cloud,
              const PhPointCloudCodecParams & = {}) const override {
    return cloud.isValid();
  }
};

} // namespace

TEST(PhPointCloudTest, SetPointsBuildsStandardSchemaAndBounds) {
  PhPointCloud cloud;
  cloud.setFrameId("sensor");
  cloud.setTimestampNs(123);
  cloud.setPoints({
      {PhVector3f(1.0f, 2.0f, 3.0f), PhColor(1.0f, 0.0f, 0.0f, 1.0f), 0.2f},
      {PhVector3f(-1.0f, 4.0f, 0.5f), PhColor(0.0f, 1.0f, 0.0f, 1.0f), 0.8f},
  });

  EXPECT_TRUE(cloud.isValid());
  EXPECT_EQ(cloud.getFrameId(), "sensor");
  EXPECT_EQ(cloud.getTimestampNs(), 123u);
  EXPECT_EQ(cloud.getPointCount(), 2u);
  // The packed layout, which is also what the renderer draws.
  EXPECT_EQ(cloud.getPointStride(), 20u);
  EXPECT_TRUE(cloud.isPacked());
  EXPECT_TRUE(cloud.hasAttribute("position"));
  EXPECT_TRUE(cloud.hasAttribute("color"));
  EXPECT_TRUE(cloud.hasAttribute("intensity"));

  const PhAABB &bounds = cloud.getBounds();
  ASSERT_TRUE(bounds.isValid());
  EXPECT_FLOAT_EQ(bounds.min.x(), -1.0f);
  EXPECT_FLOAT_EQ(bounds.min.y(), 2.0f);
  EXPECT_FLOAT_EQ(bounds.min.z(), 0.5f);
  EXPECT_FLOAT_EQ(bounds.max.x(), 1.0f);
  EXPECT_FLOAT_EQ(bounds.max.y(), 4.0f);
  EXPECT_FLOAT_EQ(bounds.max.z(), 3.0f);

  PhVector3f position;
  PhColor color;
  float intensity = 0.0f;
  ASSERT_TRUE(cloud.readPosition(1, position));
  ASSERT_TRUE(cloud.readColor(1, color));
  ASSERT_TRUE(cloud.readIntensity(1, intensity));
  EXPECT_FLOAT_EQ(position.x(), -1.0f);
  EXPECT_EQ(color, PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  EXPECT_FLOAT_EQ(intensity, 0.8f);
}

TEST(PhPointCloudResourceTest, SetPointCloudUpdatesCountAndDirtyState) {
  PhPointCloud cloud;
  cloud.setPoints({
      {PhVector3f(0.0f, 0.0f, 0.0f), PhColor::White, 1.0f},
      {PhVector3f(1.0f, 0.0f, 0.0f), PhColor::White, 2.0f},
      {PhVector3f(0.0f, 1.0f, 0.0f), PhColor::White, 3.0f},
  });

  PhPointCloudResource resource;
  EXPECT_EQ(resource.getPointCount(), 0u);
  EXPECT_FALSE(resource.isDirty());

  resource.setPointCloud(std::move(cloud));

  EXPECT_EQ(resource.getPointCount(), 3u);
  EXPECT_TRUE(resource.isDirty());
  EXPECT_FALSE(resource.isGpuReady());
  ASSERT_TRUE(resource.getLocalBounds().isValid());
  EXPECT_FLOAT_EQ(resource.getLocalBounds().max.y(), 1.0f);
}

TEST(PhPointCloudResourceTest, LoadsAndSavesThroughCodecRegistry) {
  // A test double is a runtime-configured codec: added by hand, and it wins
  // over the reflected ones.
  auto &registry = PhPointCloudCodecs();
  registry.add(std::make_shared<FakePointCloudCodec>());

  PhPointCloudResource resource;
  ASSERT_TRUE(resource.loadSource("sensor.fakepc"));
  resource.load();

  EXPECT_EQ(resource.getPointCount(), 2u);
  EXPECT_TRUE(resource.getLocalBounds().isValid());
  EXPECT_FLOAT_EQ(resource.getLocalBounds().max.y(), 3.0f);
  EXPECT_TRUE(resource.saveSource("out.fakepc"));

  registry.remove(FakePointCloudCodec::CodecName);
}

TEST(PhPointCloudRendererComponent3dTest,
     LoadedComponentHoldsOneResourceEnableClaim) {
  auto resource = std::make_shared<PhPointCloudResource>();
  PhPointCloud cloud;
  cloud.setPoints({{PhVector3f(0.0f, 0.0f, 0.0f), PhColor::White, 0.0f}});
  resource->setPointCloud(std::move(cloud));

  PhPointCloudRendererComponent3d renderer;
  renderer.setPointCloud(resource);

  EXPECT_EQ(resource->getEnableCount(), 0);

  renderer.load();
  EXPECT_EQ(resource->getEnableCount(), 1);
  EXPECT_TRUE(resource->isLoaded());
  EXPECT_TRUE(resource->isEnabled());

  renderer.unload();
  EXPECT_EQ(resource->getEnableCount(), 0);
  EXPECT_TRUE(resource->isLoaded());
  EXPECT_FALSE(resource->isEnabled());
}

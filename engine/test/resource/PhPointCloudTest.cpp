#include <codec/PhCodecs.hpp>
#include <core/PhPointCloud.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>

#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>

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

std::filesystem::path codecDir() {
  const auto dir =
      std::filesystem::temp_directory_path() / "phantom_point_cloud_codecs";
  std::filesystem::create_directories(dir);
  return dir;
}

std::string writeBytes(const std::string &name, const std::string &bytes) {
  const auto path = (codecDir() / name).string();
  std::ofstream(path, std::ios::binary) << bytes;
  return path;
}

std::string bytesOf(const std::vector<float> &values) {
  std::string out(values.size() * 4, '\0');
  std::memcpy(out.data(), values.data(), out.size());
  return out;
}

PhPointCloud decodeFile(const std::string &path) {
  const std::string ext =
      std::filesystem::path(path).extension().string().substr(1);
  auto *codec =
      PhPointCloudCodecs().findIf([&](const PhPointCloudCodecInterface &c) {
        return c.canDecode(ext.c_str());
      });
  PhPointCloud cloud;
  EXPECT_NE(codec, nullptr);
  if (codec)
    EXPECT_TRUE(codec->decode(path, cloud)) << path;
  return cloud;
}

PhVector3f positionOf(const PhPointCloud &cloud, uint32_t i) {
  PhVector3f p;
  cloud.readPosition(i, p);
  return p;
}

PhColor colorOf(const PhPointCloud &cloud, uint32_t i) {
  PhColor c;
  cloud.readColor(i, c);
  return c;
}

} // namespace

TEST(PhPointCloudCodecs, PlyAndPcdRoundTripWithoutAPlugin) {
  PhPointCloud cloud;
  cloud.setPoints({
      {PhVector3f(1.0f, 2.0f, 3.0f), PhColor(1.0f, 0.0f, 0.0f, 1.0f), 0.25f},
      {PhVector3f(-1.0f, 0.5f, 4.0f),
       PhColor(0.0f, 1.0f, 0.0f, 128.0f / 255.0f), 0.75f},
  });
  for (const char *ext : {"ply", "pcd"}) {
    SCOPED_TRACE(ext);
    auto *codec = PhPointCloudCodecs().findIf(
        [&](const PhPointCloudCodecInterface &c) { return c.canEncode(ext); });
    ASSERT_NE(codec, nullptr);
    const auto path = (codecDir() / (std::string("round.") + ext)).string();
    ASSERT_TRUE(codec->encode(path, cloud));
    const PhPointCloud back = decodeFile(path);
    ASSERT_EQ(back.getPointCount(), 2u);
    EXPECT_TRUE(back.isPacked());
    EXPECT_FLOAT_EQ(positionOf(back, 1).z(), 4.0f);
    EXPECT_NEAR(colorOf(back, 1).g, 1.0f, 1e-3f);
    EXPECT_NEAR(colorOf(back, 1).a, 128.0f / 255.0f, 1e-3f);
    float intensity = 0;
    back.readIntensity(1, intensity);
    EXPECT_FLOAT_EQ(intensity, 0.75f);
    std::filesystem::remove(path);
  }
}

// A mesh exporter's PLY: faces after the vertices, colours as red / green /
// blue bytes, a property the points do not use, CRLF line ends.
TEST(PhPointCloudCodecs, ReadsAsciiPlyAndSkipsFaces) {
  const auto path = writeBytes(
      "mesh.ply",
      "ply\r\nformat ascii 1.0\r\ncomment made by hand\r\n"
      "element vertex 3\r\nproperty float x\r\nproperty float y\r\n"
      "property float z\r\nproperty float nx\r\nproperty uchar red\r\n"
      "property uchar green\r\nproperty uchar blue\r\n"
      "element face 1\r\nproperty list uchar int vertex_indices\r\n"
      "end_header\r\n"
      "0 0 0 1 255 0 0\r\n1 0 0 1 0 255 0\r\n0 1 +2.5e0 1 0 0 255\r\n"
      "3 0 1 2\r\n");
  const PhPointCloud cloud = decodeFile(path);
  ASSERT_EQ(cloud.getPointCount(), 3u);
  EXPECT_FLOAT_EQ(positionOf(cloud, 2).z(), 2.5f);
  EXPECT_NEAR(colorOf(cloud, 2).b, 1.0f, 1e-3f);
  EXPECT_NEAR(colorOf(cloud, 2).r, 0.0f, 1e-3f);
}

TEST(PhPointCloudCodecs, ReadsBigEndianPlyWithAFaceBeforeTheVertices) {
  std::string body;
  // One face first: a list the reader has to walk to find the vertices.
  body += std::string("\x03\0\0\0\0\0\0\0\x01\0\0\0\x02", 13);
  for (float v : {1.0f, 2.0f, 3.0f}) {
    auto bits = std::bit_cast<uint32_t>(v);
    for (int shift = 24; shift >= 0; shift -= 8)
      body += static_cast<char>((bits >> shift) & 0xff);
  }
  const auto path = writeBytes(
      "big.ply",
      "ply\nformat binary_big_endian 1.0\nelement face 1\n"
      "property list uchar int vertex_indices\nelement vertex 1\n"
      "property float x\nproperty float y\nproperty float z\nend_header\n" +
          body);
  const PhPointCloud cloud = decodeFile(path);
  ASSERT_EQ(cloud.getPointCount(), 1u);
  EXPECT_FLOAT_EQ(positionOf(cloud, 0).x(), 1.0f);
  EXPECT_FLOAT_EQ(positionOf(cloud, 0).z(), 3.0f);
}

// An organised cloud's hole is NaN; a field with COUNT 3 is stepped over; the
// packed colour typed float is written as its integer, the way PCL does.
TEST(PhPointCloudCodecs, ReadsAsciiPcdDroppingHoles) {
  const auto path = writeBytes(
      "holes.pcd",
      "# .PCD v0.7\nVERSION 0.7\nFIELDS x y z normal rgb\nSIZE 4 4 4 4 4\n"
      "TYPE F F F F F\nCOUNT 1 1 1 3 1\nWIDTH 2\nHEIGHT 2\n"
      "VIEWPOINT 0 0 0 1 0 0 0\nPOINTS 4\nDATA ascii\n"
      "1 2 3 0 0 1 16711680"
      "\nnan nan nan 0 0 1 0\n4 5 6 0 0 1 0\nnan nan nan 0 0 1 0\n");
  const PhPointCloud cloud = decodeFile(path);
  ASSERT_EQ(cloud.getPointCount(), 2u);
  EXPECT_FLOAT_EQ(positionOf(cloud, 1).y(), 5.0f);
  EXPECT_NEAR(colorOf(cloud, 0).r, 1.0f, 1e-3f);
}

// binary_compressed: LZF over the fields one after another. The x values are
// the same, so the second is a back reference to the first.
TEST(PhPointCloudCodecs, ReadsCompressedPcd) {
  const std::string x = bytesOf({1.0f});
  const std::string yz = bytesOf({2.0f, 3.0f, 4.0f, 5.0f});
  std::string lzf;
  lzf += '\x03' + x;                 // 4 literal bytes
  lzf += std::string("\x40\x03", 2); // copy 4 bytes from 4 back
  lzf += '\x0f' + yz;                // 16 literal bytes
  std::string sizes(8, '\0');
  const uint32_t packed = static_cast<uint32_t>(lzf.size()), unpacked = 24;
  std::memcpy(sizes.data(), &packed, 4);
  std::memcpy(sizes.data() + 4, &unpacked, 4);
  const auto path = writeBytes(
      "compressed.pcd",
      "VERSION 0.7\nFIELDS x y z\nSIZE 4 4 4\nTYPE F F F\nCOUNT 1 1 1\n"
      "WIDTH 2\nHEIGHT 1\nPOINTS 2\nDATA binary_compressed\n" +
          sizes + lzf);
  const PhPointCloud cloud = decodeFile(path);
  ASSERT_EQ(cloud.getPointCount(), 2u);
  EXPECT_FLOAT_EQ(positionOf(cloud, 1).x(), 1.0f);
  EXPECT_FLOAT_EQ(positionOf(cloud, 0).y(), 2.0f);
  EXPECT_FLOAT_EQ(positionOf(cloud, 1).z(), 5.0f);
}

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

  renderer.sceneLoad();
  EXPECT_EQ(resource->getEnableCount(), 1);
  EXPECT_TRUE(resource->isLoaded());
  EXPECT_TRUE(resource->isEnabled());

  renderer.sceneUnload();
  EXPECT_EQ(resource->getEnableCount(), 0);
  EXPECT_TRUE(resource->isLoaded());
  EXPECT_FALSE(resource->isEnabled());
}

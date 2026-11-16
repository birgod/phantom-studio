#include <PhEngine.hpp>
#include <core/PhBlockCompression.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/texture/PhTextureResource.hpp>

#include <cstring>
#include <vector>

#include <gtest/gtest.h>

// Block-compressed frames (HAP) reach the GPU by one of three routes, and which
// one runs is invisible from the outside -- the caller always ends up with a
// sampleable texture. These drive a real device to check that the route taken
// is the right one, and that Hap Q's YCoCg resolve agrees with the CPU
// fallback that stands in for it on a GPU without BC.
namespace {

// PhTextureResource keeps uploadImageToGpu protected; a texture that publishes
// it is the smallest thing that can drive the paths under test.
class TestTexture : public PhTextureResource {
public:
  void prepareGpuResources() override {}
  using PhTextureResource::uploadImageToGpu;
};

void writeSolidBc1(uint8_t *block, uint16_t color565) {
  block[0] = static_cast<uint8_t>(color565 & 0xFF);
  block[1] = static_cast<uint8_t>(color565 >> 8);
  block[2] = block[0];
  block[3] = block[1];
  std::memset(block + 4, 0, 4);
}

void writeSolidAlphaBlock(uint8_t *block, uint8_t value) {
  block[0] = value;
  block[1] = value;
  std::memset(block + 2, 0, 6);
}

void writeSolidBc3(uint8_t *block, uint8_t alpha, uint16_t color565) {
  writeSolidAlphaBlock(block, alpha);
  writeSolidBc1(block + 8, color565);
}

uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

// A whole image of identical blocks, so any texel may be compared.
PhImage solidBlockImage(int width, int height, PhPixelFormat format,
                        uint8_t alpha, uint16_t color565) {
  PhImage image(width, height, format);
  const size_t blockBytes = static_cast<size_t>(phBlockBytes(format));
  for (size_t offset = 0; offset + blockBytes <= image.totalBytes();
       offset += blockBytes) {
    if (format == PhPixelFormat::BC1_RGB)
      writeSolidBc1(image.data() + offset, color565);
    else
      writeSolidBc3(image.data() + offset, alpha, color565);
  }
  return image;
}

// A Hap Q Alpha frame: a BC3 YCoCg plane followed by a BC4 alpha plane.
PhImage solidTwoPlaneImage(int width, int height, uint8_t luma,
                           uint16_t color565, uint8_t alpha) {
  PhImage image(width, height, PhPixelFormat::BC3_YCoCg_BC4_A);
  const size_t alphaOffset =
      phImagePlaneOffset(width, height, PhPixelFormat::BC3_YCoCg_BC4_A, 1);
  for (size_t offset = 0; offset + 16 <= alphaOffset; offset += 16)
    writeSolidBc3(image.data() + offset, luma, color565);
  for (size_t offset = alphaOffset; offset + 8 <= image.totalBytes();
       offset += 8)
    writeSolidAlphaBlock(image.data() + offset, alpha);
  return image;
}

class PhBlockTextureRender : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    auto *server = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    if (!server || !server->getDevice())
      GTEST_SKIP() << "no GPU device";
    _device = server->getDevice();
  }

  bool deviceHasBc() const {
    return _device->supportsTextureFormat(PhGpuTextureFormat::BC1_RGBA) &&
           _device->supportsTextureFormat(PhGpuTextureFormat::BC3_RGBA);
  }

  PhGpuDevice *_device = nullptr;
};

bool PhBlockTextureRender::_engineReady = false;

} // namespace

TEST_F(PhBlockTextureRender, UploadsBc1WithoutDecompressing) {
  const PhImage image =
      solidBlockImage(16, 16, PhPixelFormat::BC1_RGB, 255, rgb565(200, 40, 90));

  TestTexture texture;
  ASSERT_TRUE(texture.uploadImageToGpu(image));
  ASSERT_TRUE(texture.isGpuReady());
  ASSERT_NE(texture.getGpuTexture(), nullptr);

  if (deviceHasBc()) {
    // The blocks are what the GPU samples: decompressing them here would undo
    // the only reason the format exists.
    EXPECT_EQ(texture.getGpuTexture()->format(), PhGpuTextureFormat::BC1_RGBA);
  } else {
    EXPECT_EQ(texture.getGpuTexture()->format(), PhGpuTextureFormat::RGBA8);
  }
  EXPECT_EQ(texture.getGpuTexture()->width(), 16u);
  EXPECT_EQ(texture.getGpuTexture()->height(), 16u);
}

TEST_F(PhBlockTextureRender, UploadsBc3WithAlpha) {
  const PhImage image = solidBlockImage(16, 16, PhPixelFormat::BC3_RGBA, 128,
                                        rgb565(10, 220, 30));

  TestTexture texture;
  ASSERT_TRUE(texture.uploadImageToGpu(image));
  ASSERT_NE(texture.getGpuTexture(), nullptr);
  EXPECT_EQ(texture.getGpuTexture()->format(),
            deviceHasBc() ? PhGpuTextureFormat::BC3_RGBA
                          : PhGpuTextureFormat::RGBA8);
}

TEST_F(PhBlockTextureRender, ResolvesYCoCgToAnOrdinaryRgbaTexture) {
  // Hap Q blocks are BC3, but their channels are luma/chroma/scale. Whatever
  // route ran, what comes out the other side has to be a plain RGBA8 texture,
  // because that is what every material downstream assumes.
  const PhImage image = solidBlockImage(16, 16, PhPixelFormat::BC3_YCoCg,
                                        /*luma*/ 180, rgb565(128, 128, 0));

  TestTexture texture;
  ASSERT_TRUE(texture.uploadImageToGpu(image));
  ASSERT_NE(texture.getGpuTexture(), nullptr);
  EXPECT_EQ(texture.getGpuTexture()->format(), PhGpuTextureFormat::RGBA8);

  // Midpoint chroma means no colour: the frame should come back near-grey at
  // its luma. A sign error in the shader's offset shows up as a colour cast.
  std::vector<uint8_t> pixels(16 * 16 * 4, 0);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(texture.getGpuTexture()->download(*commandBuffer, pixels.data()));

  EXPECT_NEAR(pixels[0], 180, 12);
  EXPECT_NEAR(pixels[1], 180, 12);
  EXPECT_NEAR(pixels[2], 180, 12);
  EXPECT_EQ(pixels[3], 255);
}

TEST_F(PhBlockTextureRender, ResolvesHapQAlphaFromTwoPlanes) {
  // The alpha arrives as its own BC4 plane because BC3's alpha channel is
  // already carrying luma. If the second plane were dropped, or uploaded at the
  // wrong offset, the frame would come back opaque.
  const PhImage image = solidTwoPlaneImage(16, 16, /*luma*/ 180,
                                           rgb565(128, 128, 0), /*alpha*/ 64);

  TestTexture texture;
  ASSERT_TRUE(texture.uploadImageToGpu(image));
  ASSERT_NE(texture.getGpuTexture(), nullptr);
  EXPECT_EQ(texture.getGpuTexture()->format(), PhGpuTextureFormat::RGBA8);

  std::vector<uint8_t> pixels(16 * 16 * 4, 0);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(texture.getGpuTexture()->download(*commandBuffer, pixels.data()));

  EXPECT_NEAR(pixels[0], 180, 12);
  EXPECT_NEAR(pixels[1], 180, 12);
  EXPECT_NEAR(pixels[2], 180, 12);
  EXPECT_NEAR(pixels[3], 64, 2);
}

TEST_F(PhBlockTextureRender, TwoPlaneGpuResolveMatchesTheCpuFallback) {
  if (!deviceHasBc() ||
      !_device->supportsTextureFormat(PhGpuTextureFormat::BC4_R))
    GTEST_SKIP() << "no BC support; both paths would be the CPU one";

  const PhImage image = solidTwoPlaneImage(16, 16, /*luma*/ 140,
                                           rgb565(200, 60, 24), /*alpha*/ 96);

  TestTexture texture;
  ASSERT_TRUE(texture.uploadImageToGpu(image));

  std::vector<uint8_t> gpuPixels(16 * 16 * 4, 0);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(
      texture.getGpuTexture()->download(*commandBuffer, gpuPixels.data()));

  PhImage cpuPixels;
  ASSERT_TRUE(phDecompressBlockImage(image, cpuPixels));

  for (int channel = 0; channel < 4; ++channel) {
    EXPECT_NEAR(gpuPixels[channel], cpuPixels.data()[channel], 2)
        << "channel " << channel;
  }
}

TEST_F(PhBlockTextureRender, GpuResolveMatchesTheCpuFallback) {
  if (!deviceHasBc())
    GTEST_SKIP() << "no BC support; both paths would be the CPU one";

  // The two YCoCg paths exist so a GPU without BC still shows the frame. They
  // are only interchangeable if they produce the same picture, and nothing but
  // a comparison says so.
  const PhImage image = solidBlockImage(16, 16, PhPixelFormat::BC3_YCoCg,
                                        /*luma*/ 140, rgb565(200, 60, 24));

  TestTexture texture;
  ASSERT_TRUE(texture.uploadImageToGpu(image));

  std::vector<uint8_t> gpuPixels(16 * 16 * 4, 0);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(
      texture.getGpuTexture()->download(*commandBuffer, gpuPixels.data()));

  PhImage cpuPixels;
  ASSERT_TRUE(phDecompressBlockImage(image, cpuPixels));

  for (int channel = 0; channel < 4; ++channel) {
    EXPECT_NEAR(gpuPixels[channel], cpuPixels.data()[channel], 2)
        << "channel " << channel;
  }
}

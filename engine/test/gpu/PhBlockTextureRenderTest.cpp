#include <PhEngine.hpp>
#include <codec/image/PhPictureCompression.hpp>
#include <core/PhBlockCompression.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuSampler.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhColorConvertBlit.hpp>
#include <resource/texture/PhTextureResource.hpp>

#include <algorithm>
#include <cstring>
#include <memory>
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
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!server || !server->device())
      GTEST_SKIP() << "no GPU device";
    _device = server->device();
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
  ASSERT_NE(texture.gpuTexture(), nullptr);

  if (deviceHasBc()) {
    // The blocks are what the GPU samples: decompressing them here would undo
    // the only reason the format exists.
    EXPECT_EQ(texture.gpuTexture()->format(), PhGpuTextureFormat::BC1_RGBA);
  } else {
    EXPECT_EQ(texture.gpuTexture()->format(), PhGpuTextureFormat::RGBA8);
  }
  EXPECT_EQ(texture.gpuTexture()->width(), 16u);
  EXPECT_EQ(texture.gpuTexture()->height(), 16u);
}

TEST_F(PhBlockTextureRender, UploadsBc3WithAlpha) {
  const PhImage image = solidBlockImage(16, 16, PhPixelFormat::BC3_RGBA, 128,
                                        rgb565(10, 220, 30));

  TestTexture texture;
  ASSERT_TRUE(texture.uploadImageToGpu(image));
  ASSERT_NE(texture.gpuTexture(), nullptr);
  EXPECT_EQ(texture.gpuTexture()->format(), deviceHasBc()
                                                ? PhGpuTextureFormat::BC3_RGBA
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
  ASSERT_NE(texture.gpuTexture(), nullptr);
  EXPECT_EQ(texture.gpuTexture()->format(), PhGpuTextureFormat::RGBA8);

  // Midpoint chroma means no colour: the frame should come back near-grey at
  // its luma. A sign error in the shader's offset shows up as a colour cast.
  std::vector<uint8_t> pixels(16 * 16 * 4, 0);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(texture.gpuTexture()->download(*commandBuffer, pixels.data()));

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
  ASSERT_NE(texture.gpuTexture(), nullptr);
  EXPECT_EQ(texture.gpuTexture()->format(), PhGpuTextureFormat::RGBA8);

  std::vector<uint8_t> pixels(16 * 16 * 4, 0);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(texture.gpuTexture()->download(*commandBuffer, pixels.data()));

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
  ASSERT_TRUE(texture.gpuTexture()->download(*commandBuffer, gpuPixels.data()));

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
  ASSERT_TRUE(texture.gpuTexture()->download(*commandBuffer, gpuPixels.data()));

  PhImage cpuPixels;
  ASSERT_TRUE(phDecompressBlockImage(image, cpuPixels));

  for (int channel = 0; channel < 4; ++channel) {
    EXPECT_NEAR(gpuPixels[channel], cpuPixels.data()[channel], 2)
        << "channel " << channel;
  }
}

// A picture of one channel is grey, whichever channel is asked for, in blocks
// and not.
TEST_F(PhBlockTextureRender, GreyIsGrey) {
  auto grey = std::make_shared<PhImage>(16, 16, PhPixelFormat::R8);
  std::fill_n(grey->data(), grey->totalBytes(), uint8_t{100});
  for (const bool inBlocks : {false, true}) {
    SCOPED_TRACE(inBlocks ? "in blocks" : "as it is");
    const std::shared_ptr<const PhImage> picture =
        inBlocks ? phCompressPicture(grey, PhPictureUse::Data) : grey;
    ASSERT_NE(picture, nullptr);
    EXPECT_EQ(phIsBlockCompressed(picture->format()), inBlocks);
    TestTexture texture;
    ASSERT_TRUE(texture.uploadImageToGpu(*picture));
    auto target = _device->newTexture();
    target->setFormat(PhGpuTextureFormat::RGBA8);
    target->setSize(16, 16);
    target->setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
    ASSERT_TRUE(target->create());
    const auto sampler = PhColorConvertBlit::newSampler();
    auto commands = _device->acquireCommandBuffer();
    ASSERT_TRUE(PhColorConvertBlit::draw(*commands, *texture.gpuTexture(),
                                         *sampler, *target));
    std::vector<uint8_t> pixels(16 * 16 * 4);
    ASSERT_TRUE(target->download(*commands, pixels.data()));
    for (int c = 0; c < 4; ++c)
      EXPECT_NEAR(pixels[c], c < 3 ? 100 : 255, 1) << "channel " << c;
  }
}

// A picture of a surface has its mipmaps on the GPU: seen at a size, it is the
// level of that size, down to those smaller than a block.
TEST_F(PhBlockTextureRender, EveryMipmapIsWhereItIsSeen) {
  const auto check = [&](int fullWidth, int fullHeight, PhPixelFormat format,
                         PhPictureUse use, PhGpuTextureFormat blocks,
                         int channels) {
    auto first = std::make_shared<PhImage>(fullWidth, fullHeight, format);
    if (format == PhPixelFormat::RGBA16F) {
      auto *halves = reinterpret_cast<uint16_t *>(first->data());
      std::fill_n(halves, first->totalBytes() / 2, uint16_t{0x3C00}); // 1
    } else {
      std::fill_n(first->data(), first->totalBytes(), uint8_t{200});
    }
    // Every level in a grey of its own, which no averaging would make.
    const auto plain = phCompressPicture(first, use);
    ASSERT_NE(plain, nullptr);
    std::vector<std::shared_ptr<const PhImage>> levels;
    for (size_t i = 0; i < plain->mipmaps().size(); ++i) {
      const PhImage &size = *plain->mipmaps()[i];
      auto level = std::make_shared<PhImage>(size.width() * 4,
                                             size.height() * 4, format);
      if (format == PhPixelFormat::RGBA16F) {
        auto *halves = reinterpret_cast<uint16_t *>(level->data());
        for (size_t at = 0; at < level->totalBytes() / 2; ++at)
          halves[at] =
              at % 4 == 3 ? 0x3C00 : static_cast<uint16_t>(0x3800 - i * 0x200);
      } else {
        std::fill_n(level->data(), level->totalBytes(),
                    static_cast<uint8_t>(180 - i * 25));
      }
      // Its blocks, of one colour, are those of the smaller one as well.
      const auto large = phCompressPicture(level, use);
      auto small = std::make_shared<PhImage>(size.width(), size.height(),
                                             plain->format());
      std::memcpy(small->data(), large->data(), small->totalBytes());
      levels.push_back(std::move(small));
    }
    plain->setMipmaps(levels);

    TestTexture texture;
    ASSERT_TRUE(texture.uploadImageToGpu(*plain));
    ASSERT_NE(texture.gpuTexture(), nullptr);
    if (_device->supportsTextureFormat(blocks))
      EXPECT_EQ(texture.gpuTexture()->format(), blocks);
    ASSERT_EQ(texture.gpuTexture()->mipLevels(), levels.size() + 1);

    PhImage decompressed;
    if (phIsBlockCompressed(plain->format())) {
      ASSERT_TRUE(phDecompressBlockImage(*plain, decompressed));
    }
    const PhImage &read =
        phIsBlockCompressed(plain->format()) ? decompressed : *plain;
    const auto sampler = PhColorConvertBlit::newSampler();
    for (size_t i = 0; i < levels.size(); ++i) {
      const int width = levels[i]->width(), height = levels[i]->height();
      // Rounded down too far, it is between two levels.
      if (fullHeight / height > 1.2 * (2 << i) && i + 1 < levels.size())
        continue;
      // In the texture's own kind, so that nothing is converted.
      const bool isLight = format == PhPixelFormat::RGBA16F;
      auto target = _device->newTexture();
      target->setFormat(isLight ? PhGpuTextureFormat::RGBA16F
                                : PhGpuTextureFormat::RGBA8);
      target->setSize(width, height);
      target->setUsage(PhGpuTextureUsage::ColorTarget |
                       PhGpuTextureUsage::Sampler);
      ASSERT_TRUE(target->create());
      auto commands = _device->acquireCommandBuffer();
      ASSERT_TRUE(PhColorConvertBlit::draw(*commands, *texture.gpuTexture(),
                                           *sampler, *target));
      std::vector<uint8_t> pixels(static_cast<size_t>(width) * height *
                                  (isLight ? 8 : 4));
      ASSERT_TRUE(target->download(*commands, pixels.data()));
      const PhImage &wanted = *read.mipmaps()[i];
      for (int c = 0; c < channels; ++c)
        if (isLight)
          EXPECT_NEAR(reinterpret_cast<const uint16_t *>(pixels.data())[c],
                      reinterpret_cast<const uint16_t *>(wanted.data())[c], 150)
              << "level " << i + 1 << " channel " << c;
        else
          EXPECT_NEAR(pixels[c], wanted.data()[c], 12)
              << "level " << i + 1 << " channel " << c;
    }
  };
  // One that fits no blocks brings its own too, and none are drawn over them.
  check(130, 66, PhPixelFormat::RGB8, PhPictureUse::Color,
        PhGpuTextureFormat::RGBA8, 3);
  // Sides that halve to the end, and others: 30x14, 15x7, 7x3.
  for (const auto &[width, height] : {std::pair{128, 64}, {120, 56}}) {
    check(width, height, PhPixelFormat::RGB8, PhPictureUse::Color,
          PhGpuTextureFormat::BC7_RGBA, 3);
    check(width, height, PhPixelFormat::RGB8, PhPictureUse::Normal,
          PhGpuTextureFormat::BC5_RG, 2);
    check(width, height, PhPixelFormat::R8, PhPictureUse::Data,
          PhGpuTextureFormat::BC7_RGBA, 3);
    check(width, height, PhPixelFormat::RGBA16F, PhPictureUse::Color,
          PhGpuTextureFormat::BC6H_RGB, 3);
  }
}

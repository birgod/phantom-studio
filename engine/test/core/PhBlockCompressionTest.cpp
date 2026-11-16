#include <core/PhBlockCompression.hpp>
#include <core/PhImage.hpp>

#include <cstring>

#include <gtest/gtest.h>

// Block-compressed images size and decompress differently from pixel images,
// and both are reached through the same PhImage. These pin the arithmetic (a
// 4x4 block is the addressable unit, and a partial edge block still occupies a
// whole one) and the decoders that stand in for a GPU without BC support.
namespace {

// A BC1 block whose four texels are all `color565`: identical endpoints and
// all-zero indices select endpoint 0 everywhere.
void writeSolidBc1(uint8_t *block, uint16_t color565) {
  block[0] = static_cast<uint8_t>(color565 & 0xFF);
  block[1] = static_cast<uint8_t>(color565 >> 8);
  block[2] = block[0];
  block[3] = block[1];
  std::memset(block + 4, 0, 4);
}

// The eight-byte interpolated-value block BC3 uses for alpha and BC4 uses on
// its own: identical endpoints and all-zero indices select endpoint 0.
void writeSolidAlphaBlock(uint8_t *block, uint8_t value) {
  block[0] = value;
  block[1] = value;
  std::memset(block + 2, 0, 6);
}

// A BC3 block: constant alpha plus a constant colour, by the same trick.
void writeSolidBc3(uint8_t *block, uint8_t alpha, uint16_t color565) {
  writeSolidAlphaBlock(block, alpha);
  writeSolidBc1(block + 8, color565);
}

uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

// What unpacking a 5- or 6-bit channel gives back, which is what both the GPU
// and phDecompressBlockImage see -- not the value that was written.
uint8_t unpack5(uint8_t v) {
  const uint8_t q = v >> 3;
  return static_cast<uint8_t>((q << 3) | (q >> 2));
}
uint8_t unpack6(uint8_t v) {
  const uint8_t q = v >> 2;
  return static_cast<uint8_t>((q << 2) | (q >> 4));
}

PhImage makeBlockImage(int width, int height, PhPixelFormat format) {
  return PhImage(width, height, format);
}

} // namespace

TEST(PhBlockCompression, SizesByBlocksNotPixels) {
  EXPECT_TRUE(phIsBlockCompressed(PhPixelFormat::BC1_RGB));
  EXPECT_TRUE(phIsBlockCompressed(PhPixelFormat::BC3_RGBA));
  EXPECT_TRUE(phIsBlockCompressed(PhPixelFormat::BC3_YCoCg));
  EXPECT_FALSE(phIsBlockCompressed(PhPixelFormat::RGBA8));

  // 8x8 is 2x2 blocks: BC1 8 bytes each, BC3 16.
  EXPECT_EQ(phImageByteSize(8, 8, PhPixelFormat::BC1_RGB), 4u * 8u);
  EXPECT_EQ(phImageByteSize(8, 8, PhPixelFormat::BC3_RGBA), 4u * 16u);
  EXPECT_EQ(phImageRowBytes(8, PhPixelFormat::BC1_RGB), 2u * 8u);

  // Uncompressed sizing is untouched.
  EXPECT_EQ(phImageByteSize(8, 8, PhPixelFormat::RGBA8), 8u * 8u * 4u);
}

TEST(PhBlockCompression, PartialEdgeBlocksAreWholeBlocks) {
  // 5x5 needs 2x2 blocks: the last row and column of texels live inside blocks
  // that mostly fall outside the image, and those bytes still exist.
  EXPECT_EQ(phImageByteSize(5, 5, PhPixelFormat::BC1_RGB), 4u * 8u);

  PhImage image = makeBlockImage(5, 5, PhPixelFormat::BC1_RGB);
  EXPECT_TRUE(image.isValid());
  EXPECT_EQ(image.totalBytes(), 4u * 8u);
}

TEST(PhBlockCompression, DecompressesBc1ToRgba) {
  PhImage source = makeBlockImage(4, 4, PhPixelFormat::BC1_RGB);
  writeSolidBc1(source.data(), rgb565(200, 100, 50));

  PhImage decoded;
  ASSERT_TRUE(phDecompressBlockImage(source, decoded));
  ASSERT_EQ(decoded.format(), PhPixelFormat::RGBA8);
  ASSERT_EQ(decoded.width(), 4);
  ASSERT_EQ(decoded.height(), 4);

  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      const uint8_t *texel = decoded.data() + (y * 4 + x) * 4;
      EXPECT_EQ(texel[0], unpack5(200));
      EXPECT_EQ(texel[1], unpack6(100));
      EXPECT_EQ(texel[2], unpack5(50));
      EXPECT_EQ(texel[3], 255);
    }
  }
}

TEST(PhBlockCompression, DecompressesBc3Alpha) {
  PhImage source = makeBlockImage(4, 4, PhPixelFormat::BC3_RGBA);
  writeSolidBc3(source.data(), /*alpha*/ 96, rgb565(0, 255, 0));

  PhImage decoded;
  ASSERT_TRUE(phDecompressBlockImage(source, decoded));

  const uint8_t *texel = decoded.data();
  EXPECT_EQ(texel[1], unpack6(255));
  EXPECT_EQ(texel[3], 96);
}

TEST(PhBlockCompression, ResolvesYCoCgToGrey) {
  // Chroma at the midpoint means no colour at all, whatever the scale: the
  // result is the luma, repeated. A sign error in the offset shows up here as a
  // colour cast.
  const uint8_t mid = 128;
  PhImage source = makeBlockImage(4, 4, PhPixelFormat::BC3_YCoCg);
  writeSolidBc3(source.data(), /*luma*/ 180, rgb565(mid, mid, 0));

  PhImage decoded;
  ASSERT_TRUE(phDecompressBlockImage(source, decoded));

  const uint8_t *texel = decoded.data();
  // 5/6-bit quantisation moves the chroma slightly off the midpoint, so this is
  // near-grey rather than exactly grey.
  EXPECT_NEAR(texel[0], 180, 12);
  EXPECT_NEAR(texel[1], 180, 12);
  EXPECT_NEAR(texel[2], 180, 12);
  EXPECT_EQ(texel[3], 255);
  EXPECT_NEAR(texel[0], texel[2], 12);
}

TEST(PhBlockCompression, TwoPlaneFormatSizesAsBothPlanes) {
  // Hap Q Alpha is BC3 colour plus a BC4 alpha of the same dimensions, stored
  // one after the other -- 24 bytes per 4x4 block between them.
  using Fmt = PhPixelFormat;
  EXPECT_EQ(phImagePlaneCount(Fmt::BC3_YCoCg_BC4_A), 2);
  EXPECT_EQ(phImagePlaneFormat(Fmt::BC3_YCoCg_BC4_A, 0), Fmt::BC3_YCoCg);
  EXPECT_EQ(phImagePlaneFormat(Fmt::BC3_YCoCg_BC4_A, 1), Fmt::BC4_R);

  EXPECT_EQ(phImageByteSize(8, 8, Fmt::BC3_YCoCg_BC4_A), 4u * 16u + 4u * 8u);
  // The alpha plane starts where the colour plane ends.
  EXPECT_EQ(phImagePlaneOffset(8, 8, Fmt::BC3_YCoCg_BC4_A, 0), 0u);
  EXPECT_EQ(phImagePlaneOffset(8, 8, Fmt::BC3_YCoCg_BC4_A, 1), 4u * 16u);

  // A single-plane format answers the same questions without a special case.
  EXPECT_EQ(phImagePlaneCount(Fmt::BC1_RGB), 1);
  EXPECT_EQ(phImagePlaneFormat(Fmt::BC1_RGB, 0), Fmt::BC1_RGB);
  EXPECT_EQ(phImagePlaneOffset(8, 8, Fmt::BC1_RGB, 0), 0u);
}

TEST(PhBlockCompression, DecompressesTwoPlaneAlpha) {
  PhImage source = makeBlockImage(4, 4, PhPixelFormat::BC3_YCoCg_BC4_A);
  // Colour plane: midpoint chroma at luma 180, i.e. near-grey.
  writeSolidBc3(source.data(), /*luma*/ 180, rgb565(128, 128, 0));
  // Alpha plane: a BC4 block is the same eight bytes as BC3's alpha half.
  const size_t alphaOffset =
      phImagePlaneOffset(4, 4, PhPixelFormat::BC3_YCoCg_BC4_A, 1);
  writeSolidAlphaBlock(source.data() + alphaOffset, /*alpha*/ 64);

  PhImage decoded;
  ASSERT_TRUE(phDecompressBlockImage(source, decoded));
  ASSERT_EQ(decoded.format(), PhPixelFormat::RGBA8);

  const uint8_t *texel = decoded.data();
  EXPECT_NEAR(texel[0], 180, 12);
  EXPECT_NEAR(texel[1], 180, 12);
  EXPECT_NEAR(texel[2], 180, 12);
  // The separate plane wins: the YCoCg resolve leaves alpha opaque, and this
  // is the only thing that can put a real value there.
  EXPECT_EQ(texel[3], 64);
}

TEST(PhBlockCompression, DecompressesStandaloneBc4AsGrey) {
  PhImage source = makeBlockImage(4, 4, PhPixelFormat::BC4_R);
  writeSolidAlphaBlock(source.data(), /*value*/ 200);

  PhImage decoded;
  ASSERT_TRUE(phDecompressBlockImage(source, decoded));

  const uint8_t *texel = decoded.data();
  EXPECT_EQ(texel[0], 200);
  EXPECT_EQ(texel[1], 200);
  EXPECT_EQ(texel[2], 200);
  EXPECT_EQ(texel[3], 255);
}

TEST(PhBlockCompression, RejectsUncompressedInput) {
  PhImage rgba(4, 4, PhPixelFormat::RGBA8);
  PhImage decoded;
  EXPECT_FALSE(phDecompressBlockImage(rgba, decoded));
}

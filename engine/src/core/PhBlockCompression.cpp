#include "core/PhBlockCompression.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#define BCDECDEF static inline
#define BCDEC_IMPLEMENTATION
#include <bcdec.h>

namespace {

struct Rgba {
  uint8_t r = 0, g = 0, b = 0, a = 255;
};

Rgba unpack565(uint16_t value) {
  Rgba c;
  // Replicate the high bits into the low ones so 31 maps to 255, not 248.
  const uint8_t r5 = static_cast<uint8_t>((value >> 11) & 0x1F);
  const uint8_t g6 = static_cast<uint8_t>((value >> 5) & 0x3F);
  const uint8_t b5 = static_cast<uint8_t>(value & 0x1F);
  c.r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
  c.g = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
  c.b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
  return c;
}

uint16_t readU16(const uint8_t *p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint8_t lerp8(uint8_t a, uint8_t b, int numerator, int denominator) {
  return static_cast<uint8_t>((a * (denominator - numerator) + b * numerator) /
                              denominator);
}

// The 8-byte colour half of a BC1/BC3 block. `alwaysFourColor` is what
// separates them: BC3 has a real alpha block, so its colour endpoints never
// mean the punch-through mode even when c0 <= c1.
void decodeColorBlock(const uint8_t *block, bool alwaysFourColor,
                      Rgba out[16]) {
  const uint16_t c0 = readU16(block);
  const uint16_t c1 = readU16(block + 2);

  Rgba palette[4];
  palette[0] = unpack565(c0);
  palette[1] = unpack565(c1);

  if (alwaysFourColor || c0 > c1) {
    for (int i = 0; i < 3; ++i) {
      const uint8_t a = (&palette[0].r)[i];
      const uint8_t b = (&palette[1].r)[i];
      (&palette[2].r)[i] = lerp8(a, b, 1, 3);
      (&palette[3].r)[i] = lerp8(a, b, 2, 3);
    }
    palette[2].a = 255;
    palette[3].a = 255;
  } else {
    for (int i = 0; i < 3; ++i) {
      const uint8_t a = (&palette[0].r)[i];
      const uint8_t b = (&palette[1].r)[i];
      (&palette[2].r)[i] = lerp8(a, b, 1, 2);
      (&palette[3].r)[i] = 0;
    }
    palette[2].a = 255;
    palette[3].a = 0;
  }

  uint32_t indices = 0;
  std::memcpy(&indices, block + 4, 4);
  for (int i = 0; i < 16; ++i)
    out[i] = palette[(indices >> (i * 2)) & 0x3];
}

// The 8-byte alpha half of a BC3 block: two endpoints and 16 three-bit indices.
// BC4 is the same eight bytes standing alone, which is why Hap Q Alpha can
// carry alpha as its own plane.
void decodeAlphaBlock(const uint8_t *block, Rgba out[16]) {
  const uint8_t a0 = block[0];
  const uint8_t a1 = block[1];

  uint8_t alpha[8];
  alpha[0] = a0;
  alpha[1] = a1;
  if (a0 > a1) {
    for (int i = 1; i < 7; ++i)
      alpha[i + 1] = lerp8(a0, a1, i, 7);
  } else {
    for (int i = 1; i < 5; ++i)
      alpha[i + 1] = lerp8(a0, a1, i, 5);
    alpha[6] = 0;
    alpha[7] = 255;
  }

  uint64_t indices = 0;
  for (int i = 0; i < 6; ++i)
    indices |= static_cast<uint64_t>(block[2 + i]) << (i * 8);
  for (int i = 0; i < 16; ++i)
    out[i].a = alpha[(indices >> (i * 3)) & 0x7];
}

// Scaled YCoCg -> RGB. Kept in step with shader/ycocg_resolve.frag.hlsl: the
// two paths differ in where they run, not in what they compute.
void ycocgToRgb(Rgba texels[16]) {
  for (int i = 0; i < 16; ++i) {
    const float co = texels[i].r / 255.0f - 0.50196078431373f;
    const float cg = texels[i].g / 255.0f - 0.50196078431373f;
    const float scale = (texels[i].b / 255.0f) * (255.0f / 8.0f) + 1.0f;
    const float Co = co / scale;
    const float Cg = cg / scale;
    const float Y = texels[i].a / 255.0f;

    const float rgb[3] = {Y + Co - Cg, Y + Cg, Y - Co - Cg};
    for (int c = 0; c < 3; ++c) {
      const float clamped = std::clamp(rgb[c], 0.0f, 1.0f);
      (&texels[i].r)[c] = static_cast<uint8_t>(std::lround(clamped * 255.0f));
    }
    texels[i].a = 255;
  }
}

// Light, which RGBA8 does not hold.
void decompressLight(const PhImage &source, PhImage &destination) {
  const int width = source.width(), height = source.height();
  const uint8_t *block = source.data();
  auto *halves = reinterpret_cast<uint16_t *>(destination.data());
  for (int y = 0; y < height; y += 4)
    for (int x = 0; x < width; x += 4, block += BCDEC_BC6H_BLOCK_SIZE) {
      uint16_t texels[16][3];
      bcdec_bc6h_half(block, texels, 4 * 3, /*isSigned=*/0);
      // As far as the block is in the picture.
      for (int i = 0; i < 16; ++i)
        if (x + i % 4 < width && y + i / 4 < height) {
          uint16_t *out =
              halves + (static_cast<size_t>(y + i / 4) * width + x + i % 4) * 4;
          std::memcpy(out, texels[i], sizeof(texels[i]));
          out[3] = 0x3C00; // 1
        }
    }
}

bool decompress(const PhImage &source, PhImage &destination) {
  if (!source.isValid() || !phIsBlockCompressed(source.format()))
    return false;
  if (source.format() == PhPixelFormat::BC6H_RGB) {
    destination.resize(source.width(), source.height(), PhPixelFormat::RGBA16F);
    decompressLight(source, destination);
    return true;
  }

  const int width = source.width();
  const int height = source.height();
  const int blocksX = (width + 3) / 4;
  const int blocksY = (height + 3) / 4;

  if (source.totalBytes() <
      static_cast<size_t>(blocksX) * blocksY * phBlockBytes(source.format()))
    return false;

  // Plane 0 is the colour; a second plane (Hap Q Alpha) carries alpha alone.
  const PhPixelFormat colorFormat = phImagePlaneFormat(source.format(), 0);
  const int blockBytes = phBlockBytes(colorFormat);
  const uint8_t *alphaPlane = nullptr;
  int alphaBlockBytes = 0;
  if (phImagePlaneCount(source.format()) > 1) {
    alphaPlane =
        source.data() + phImagePlaneOffset(width, height, source.format(), 1);
    alphaBlockBytes = phBlockBytes(phImagePlaneFormat(source.format(), 1));
  }

  destination.resize(width, height, PhPixelFormat::RGBA8);
  if (!destination.isValid())
    return false;

  const uint8_t *src = source.data();
  uint8_t *dst = destination.data();
  const size_t dstStride = static_cast<size_t>(width) * 4;

  for (int by = 0; by < blocksY; ++by) {
    for (int bx = 0; bx < blocksX; ++bx) {
      const uint8_t *block =
          src + (static_cast<size_t>(by) * blocksX + bx) * blockBytes;

      Rgba texels[16];
      switch (colorFormat) {
      case PhPixelFormat::BC1_RGB:
        decodeColorBlock(block, false, texels);
        break;
      case PhPixelFormat::BC3_RGBA:
      case PhPixelFormat::BC3_YCoCg:
        decodeColorBlock(block + 8, true, texels);
        decodeAlphaBlock(block, texels);
        break;
      case PhPixelFormat::BC5_RG: {
        uint8_t pairs[16][2];
        bcdec_bc5(block, pairs, 4 * 2);
        for (int t = 0; t < 16; ++t)
          texels[t] = {pairs[t][0], pairs[t][1], 0, 255};
        break;
      }
      case PhPixelFormat::BC7_RGBA:
        static_assert(sizeof(Rgba) == 4);
        bcdec_bc7(block, texels, 4 * 4);
        break;
      case PhPixelFormat::BC4_R:
        // One channel, which BC4 stores the way BC3 stores alpha. Spread it
        // across RGB so a standalone BC4 image reads as greyscale.
        decodeAlphaBlock(block, texels);
        for (Rgba &texel : texels) {
          texel.r = texel.g = texel.b = texel.a;
          texel.a = 255;
        }
        break;
      default:
        return false;
      }

      if (colorFormat == PhPixelFormat::BC3_YCoCg)
        ycocgToRgb(texels);

      // Hap Q Alpha's alpha lives in a plane of its own, decoded after the
      // colour so it overwrites the opaque alpha the resolve just wrote.
      if (alphaPlane) {
        Rgba alphaTexels[16];
        decodeAlphaBlock(alphaPlane + (static_cast<size_t>(by) * blocksX + bx) *
                                          alphaBlockBytes,
                         alphaTexels);
        for (int t = 0; t < 16; ++t)
          texels[t].a = alphaTexels[t].a;
      }

      // The last block column/row of a non-multiple-of-4 image runs past the
      // edge; those texels exist in the block but not in the image.
      for (int y = 0; y < 4; ++y) {
        const int py = by * 4 + y;
        if (py >= height)
          break;
        for (int x = 0; x < 4; ++x) {
          const int px = bx * 4 + x;
          if (px >= width)
            break;
          uint8_t *out = dst + py * dstStride + static_cast<size_t>(px) * 4;
          const Rgba &texel = texels[y * 4 + x];
          out[0] = texel.r;
          out[1] = texel.g;
          out[2] = texel.b;
          out[3] = texel.a;
        }
      }
    }
  }

  return true;
}

} // namespace

bool phDecompressBlockImage(const PhImage &source, PhImage &destination) {
  if (!decompress(source, destination))
    return false;
  destination.setColorSpace(source.colorSpace());
  std::vector<std::shared_ptr<const PhImage>> mipmaps;
  for (const auto &level : source.mipmaps()) {
    auto decompressed = std::make_shared<PhImage>();
    if (!decompress(*level, *decompressed))
      return false;
    decompressed->setColorSpace(source.colorSpace());
    mipmaps.push_back(std::move(decompressed));
  }
  destination.setMipmaps(std::move(mipmaps));
  return true;
}

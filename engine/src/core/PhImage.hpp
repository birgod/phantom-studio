#pragma once

#include "codec/image/PhImageCodec.hpp"
#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"

// CPU-side pixel format. Channel count and byte sizes are derived through the
// helper functions below rather than encoded in the enum value, so float and
// channel-swapped formats can coexist with the original 8-bit set. The leading
// values intentionally match the historical {Unknown,R8,RGB8,RGBA8} layout.
enum class PhPixelFormat : uint8_t {
  Unknown = 0,
  // 8-bit unorm
  R8 = 1,
  RG8 = 2,
  RGB8 = 3,
  RGBA8 = 4,
  // 8-bit, channel-swapped (OpenCV native ordering)
  BGR8,
  BGRA8,
  // 16-bit float
  R16F,
  RGBA16F,
  // 32-bit float (ML tensor interchange)
  R32F,
  RG32F, // two values a pixel: an optical flow's (dx, dy)
  RGBA32F,
  // Block-compressed, 4x4 blocks. Kept in their compressed form so a GPU that
  // samples them natively never pays a decompression. BC3_YCoCg carries scaled
  // YCoCg (Hap Q) rather than RGBA -- the bytes are BC3 either way, but what
  // the channels mean is not, so it is its own format.
  BC1_RGB,
  BC3_RGBA,
  BC3_YCoCg,
  BC4_R,
  // Two planes stored back to back: scaled YCoCg in BC3, then alpha in BC4
  // (Hap Q Alpha). No single block format carries both, and the two cannot be
  // merged -- BC3's alpha channel is already spent on luma.
  BC3_YCoCg_BC4_A,
  // 8-bit YUV 4:2:0, two planes: full-size luma (R8), then interleaved CbCr at
  // half size in each direction (RG8). What video decoders produce; kept as
  // is so the conversion to RGB runs on the GPU, with the matrix and range the
  // image carries (PhImage::yuvEncoding).
  NV12,
  // 8-bit YUV 4:2:2, one plane: each pair of pixels is Cb Y0 Cr Y1 in four
  // bytes, chroma sited with the first. What SDI capture cards hand over;
  // uploaded as is (an RGBA8 texture of half the width, one texel a pair) and
  // turned into RGB on the GPU, like NV12.
  UYVY,
};

// How a YUV image's samples map to RGB. Ignored for every other format.
enum class PhYuvMatrix : uint8_t { BT601, BT709, BT2020 };
struct PhYuvEncoding {
  PhYuvMatrix matrix = PhYuvMatrix::BT709;
  // Full range (0-255) rather than video range (16-235 luma, 16-240 chroma).
  bool fullRange = false;
};

PH_API bool phIsYuvFormat(PhPixelFormat format);

PH_API int phChannelCount(PhPixelFormat format);
PH_API int phBytesPerChannel(PhPixelFormat format);
PH_API int phBytesPerPixel(PhPixelFormat format);
PH_API bool phIsFloatFormat(PhPixelFormat format);
PH_API bool phHasAlpha(PhPixelFormat format);

// Block-compressed formats have no meaningful bytes-per-pixel: a 4x4 block is
// the addressable unit. phImageByteSize() is the one place either kind is
// sized, so callers never branch on which they hold.
PH_API bool phIsBlockCompressed(PhPixelFormat format);
PH_API int phBlockBytes(PhPixelFormat format);
PH_API size_t phImageByteSize(int width, int height, PhPixelFormat format);
// Bytes for one row of blocks (compressed) or one row of pixels (uncompressed).
// A single-plane question: for a multi-plane format, ask per plane.
PH_API size_t phImageRowBytes(int width, PhPixelFormat format);

// A format may carry more than one plane, stored back to back. Most cover the
// image's width and height; a subsampled plane (NV12's chroma) is smaller, and
// phImagePlaneWidth/Height say by how much -- so is a packed one, counted in
// the texels it is uploaded as (UYVY: one RGBA8 texel a pair of pixels).
// Single-plane formats answer 1 /
// themselves / 0 / the image's size, so a caller that walks planes needs no
// special case for them.
PH_API int phImagePlaneCount(PhPixelFormat format);
PH_API PhPixelFormat phImagePlaneFormat(PhPixelFormat format, int plane);
PH_API int phImagePlaneWidth(int width, PhPixelFormat format, int plane);
PH_API int phImagePlaneHeight(int height, PhPixelFormat format, int plane);
PH_API size_t phImagePlaneOffset(int width, int height, PhPixelFormat format,
                                 int plane);

// CPU image: a shared, format-tagged pixel buffer. Passed between graph nodes
// and plugins as shared_ptr<const PhImage>; immutability there is by
// convention.
class PH_API PhImage {
public:
  // Alias kept for existing call sites; the canonical name is PhPixelFormat.
  using Format = PhPixelFormat;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImage();
  PhImage(int width, int height, PhPixelFormat format);
  explicit PhImage(const char *filepath);
  PhImage(const uint8_t *data, size_t size);
  ~PhImage();

  PhImage(PhImage &&) noexcept;
  PhImage &operator=(PhImage &&) noexcept;
  PhImage(const PhImage &) = delete;
  PhImage &operator=(const PhImage &) = delete;

  // Image properties
  int width() const;
  int height() const;
  PhPixelFormat format() const;
  int channels() const;
  int bytesPerPixel() const;
  size_t totalBytes() const;

  // Data access
  uint8_t *data();
  const uint8_t *data() const;
  bool isValid() const;

  // How YUV samples are to be turned into RGB (phIsYuvFormat formats only).
  // Set by whoever fills the image; kept across resize and clear.
  PhYuvEncoding yuvEncoding() const;
  void setYuvEncoding(const PhYuvEncoding &encoding);

  // Loading
  bool load(const char *filepath, const PhImageDecodeParams &params = {});
  bool load(const uint8_t *data, size_t size,
            const PhImageDecodeParams &params = {});

  // Encoding (format inferred from extension, e.g. "png" / "jpg").
  bool encode(const char *ext, PhByteArray &out,
              const PhImageEncodeParams &params = {}) const;
  bool save(const char *filepath, const PhImageEncodeParams &params = {}) const;

  // Modification
  void resize(int width, int height, PhPixelFormat format);
  void fill(const PhColor &color);
  void fill(uint8_t r, uint8_t g = 0, uint8_t b = 0, uint8_t a = 255);
  void clear();

  // Pixel access (8-bit unorm formats; float formats return/ignore).
  PhColor getPixel(int x, int y) const;
  void setPixel(int x, int y, const PhColor &color);

  // Static factory
  static std::shared_ptr<PhImage> createSolid(int width, int height,
                                              const PhColor &color);

private:
  bool applyResult(PhImageDecodeResult &&result);
};

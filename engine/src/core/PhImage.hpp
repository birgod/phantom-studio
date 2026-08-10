#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhImageCodec.hpp"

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
};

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

// A format may carry more than one plane, stored back to back and covering the
// same width and height. Single-plane formats answer 1 / themselves / 0, so a
// caller that walks planes needs no special case for them.
PH_API int phImagePlaneCount(PhPixelFormat format);
PH_API PhPixelFormat phImagePlaneFormat(PhPixelFormat format, int plane);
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

#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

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
  // 10-bit YUV 4:2:0, NV12's layout in 16-bit samples, the ten bits at the
  // top: luma (R16), then interleaved CbCr at half size (RG16). What decoders
  // hand out for 10-bit (HDR) video.
  P010,
  // 10-bit YUV 4:2:2 as SDI cards pack it: six pixels to four little-endian
  // 32-bit words of three samples (bits 0-9, 10-19, 20-29), in UYVY's order.
  // A row is whole groups of six, (width + 5) / 6 * 16 bytes. Uploaded as is,
  // two 16-bit unorm RGBA texels a group (the GPU will not sample an integer
  // texture), and unpacked on the GPU.
  V210,
  // 16-bit unorm, P010's planes. Only as planes: PhImageOps does not take
  // them, and phIsFloatFormat says no.
  R16,
  RG16,
  // More blocks of 16 bytes, which a picture on a surface is compressed to
  // (phCompressPicture). BC5 is two channels; BC6H is light (RGB half floats,
  // none below 0); BC7 is RGB or RGBA with next to nothing lost.
  BC5_RG,
  BC6H_RGB,
  BC7_RGBA,
};

// How a YUV image's samples map to RGB. Ignored for every other format.
enum class PhYuvMatrix : uint8_t { BT601, BT709, BT2020 };
struct PhYuvEncoding {
  PhYuvMatrix matrix = PhYuvMatrix::BT709;
  // Full range (0-255) rather than video range (16-235 luma, 16-240 chroma).
  bool fullRange = false;
};

// The light a picture's RGB stands for (phColorSpace.hpp converts between
// them). What the engine has always assumed, and every format's default, is
// SDR on BT.709 primaries: display-referred, encoded with the 2.2 power curve
// the shaders decode with.
enum class PhColorTransfer : uint8_t {
  Sdr,
  // Linear light, 1.0 being reference white: graphics white and the white an
  // SDR picture shows at in HDR, 203 cd/m2 (ITU-R BT.2408). Values above 1 are
  // highlights; negative ones colours outside the primaries.
  Linear,
  Pq,  // SMPTE ST 2084 (BT.2100 PQ): absolute, 1.0 being 10000 cd/m2
  Hlg, // ARIB STD-B67 (BT.2100 HLG): scene-referred, relative to the display
};
enum class PhColorPrimaries : uint8_t { BT709, BT2020 };
struct PhColorSpace {
  PhColorPrimaries primaries = PhColorPrimaries::BT709;
  PhColorTransfer transfer = PhColorTransfer::Sdr;

  // A signal whose highlights go past SDR's white.
  bool isHdr() const {
    return transfer == PhColorTransfer::Pq || transfer == PhColorTransfer::Hlg;
  }
  bool operator==(const PhColorSpace &) const = default;
};

struct PhLightCurve;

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
// convention. Read from and written to files by codec/ (PhReadImage,
// PhWriteImage).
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
  // Takes `pixels`, laid out as phImageByteSize() counts them. Invalid when
  // there are too few.
  PhImage(PhByteArray &&pixels, int width, int height, PhPixelFormat format);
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

  // What light the RGB (for YUV, the RGB the matrix gives) stands for. Set by
  // whoever fills the image -- a decoder or a card that reads it off the
  // signal -- and kept across resize and clear, like yuvEncoding().
  PhColorSpace colorSpace() const;
  void setColorSpace(const PhColorSpace &space);

  // The same, in place of colorSpace(), for a signal that has no name there: a
  // camera's log. Null for every other picture. Kept like the others.
  const std::shared_ptr<const PhLightCurve> &lightCurve() const;
  void setLightCurve(std::shared_ptr<const PhLightCurve> curve);

  // The picture made smaller, for where it is seen small: the first half its
  // size, each half the one before, down to one pixel or not as far, in its
  // format. Empty for most pictures, which then shimmer from afar. Whoever
  // changes the picture sets them again, or none; resize and clear drop them.
  const std::vector<std::shared_ptr<const PhImage>> &mipmaps() const;
  void setMipmaps(std::vector<std::shared_ptr<const PhImage>> mipmaps);

  // The pixels of `image`, not copied, said to stand for something else: how a
  // person overrules what a file says of itself while others hold the picture
  // as it came. For reading only; `image` lives as long as this does.
  static std::shared_ptr<const PhImage>
  reread(std::shared_ptr<const PhImage> image, const PhYuvEncoding &encoding,
         std::shared_ptr<const PhLightCurve> curve);
  // The same, with mipmaps that `image` has not.
  static std::shared_ptr<const PhImage>
  withMipmaps(std::shared_ptr<const PhImage> image,
              std::vector<std::shared_ptr<const PhImage>> mipmaps);

  // Modification
  void resize(int width, int height, PhPixelFormat format);
  void fill(const PhColor &color);
  void fill(uint8_t r, uint8_t g = 0, uint8_t b = 0, uint8_t a = 255);
  void clear();

  // One pixel of R8, RGB(A)8, BGR(A)8 or RGBA floats; of others, nothing.
  PhColor getPixel(int x, int y) const;
  void setPixel(int x, int y, const PhColor &color);

  // Static factory
  static std::shared_ptr<PhImage> createSolid(int width, int height,
                                              const PhColor &color);
};

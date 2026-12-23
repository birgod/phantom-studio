#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Reusable CPU image operations shared by graph nodes, plugins and tooling.
// All functions return a new image (or null on unsupported input) and never
// mutate their arguments. They operate on 8-bit unorm formats (R8/RGB8/RGBA8
// and the BGR variants); of the float formats, convert() reads RGBA ones, and
// the others are out of scope for now and yield null.
namespace PhImageOps {

enum class ResizeFilter { Nearest, Bilinear };

enum class BlendMode { Normal, Add, Multiply, Screen };

// Scale to wxh. Bilinear is used for 8-bit formats; other formats fall back to
// nearest.
PH_API std::shared_ptr<PhImage>
resize(const PhImage &src, int width, int height,
       ResizeFilter filter = ResizeFilter::Bilinear);

// Extract the [x, x+width) x [y, y+height) region, clamped to the source.
PH_API std::shared_ptr<PhImage> crop(const PhImage &src, int x, int y,
                                     int width, int height);

// Convert pixel format. RGB->gray uses luminance; gray->RGB replicates.
// Block-compressed and YUV sources (frames meant for the GPU) are accepted
// too: they are expanded to RGBA8 first, as the GPU would read them. So are
// RGBA16F and RGBA32F: linear light, or an HDR signal, becomes the SDR picture
// every SDR output shows of it (phToneMapToSdr).
PH_API std::shared_ptr<PhImage> convert(const PhImage &src,
                                        PhPixelFormat target);

// Whether reading this format's pixels needs convert() first: true for the
// formats a decoder hands out for the GPU (block-compressed, YUV, the half
// floats of an HDR picture).
inline bool needsExpansion(PhPixelFormat format) {
  return phIsBlockCompressed(format) || phIsYuvFormat(format) ||
         format == PhPixelFormat::RGBA16F;
}

// Composite `over` onto `base` (alpha-over by default). Both are read as RGBA;
// output is RGBA8 sized to `base`. `over` is sampled at matching pixels (no
// scaling); pixels outside `over` keep `base`.
PH_API std::shared_ptr<PhImage> blend(const PhImage &base, const PhImage &over,
                                      BlendMode mode = BlendMode::Normal,
                                      float opacity = 1.0f);

} // namespace PhImageOps

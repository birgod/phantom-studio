#include "media/PhVideoReading.hpp"

#include "core/PhImageOps.hpp"
#include "os/PhParallel.hpp"

#include <atomic>

bool phLightCurveToSdr(PhImage &picture, const PhLightCurve &curve) {
  std::atomic<bool> done{true};
  phParallelRows(
      picture.width(), picture.height(), [&](int firstRow, int lastRow) {
        if (!PhImageOps::lightCurveToSdr(picture, curve, firstRow, lastRow))
          done = false;
      });
  return done;
}

std::shared_ptr<const PhImage>
phPixelsByLightCurve(const std::shared_ptr<const PhImage> &picture) {
  if (!picture || !picture->lightCurve())
    return nullptr;
  // Its signal first, as if it had no curve.
  auto rgba = PhImageOps::convert(
      *PhImage::reread(picture, picture->yuvEncoding(), nullptr),
      PhPixelFormat::RGBA8);
  if (!rgba || !phLightCurveToSdr(*rgba, *picture->lightCurve()))
    return nullptr;
  return rgba;
}

#include "render/PhPictureColorSpace.hpp"

#include "PhEngine.hpp"
#include "codec/PhCodecs.hpp"
#include "codec/image/impl/PhLightPixels.hpp"
#include "core/PhImage.hpp"
#include "core/PhProviderServer.hpp"
#include "math/PhHalf.hpp"
#include "os/PhParallel.hpp"

#include <algorithm>
#include <cstring>
#include <exception>
#include <format>
#include <utility>
#include <vector>

namespace {

PhProviderServer::Lease<PhColorTransformProvider> leaseManager() {
  auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>();
  return providers ? providers->lease<PhColorTransformProvider>()
                   : PhProviderServer::Lease<PhColorTransformProvider>();
}

float number(uint8_t value) { return static_cast<float>(value) / 255.0f; }
float number(uint16_t half) { return phHalfToFloat(half); }
float number(float value) { return value; }

// `count` pixels from the one at `first`, as four floats each: grey in all
// three colours, and covering all where there is no alpha.
template <typename T>
void loadAs(const PhImage &picture, size_t first, size_t count, float *rgba) {
  const auto channels = static_cast<size_t>(picture.channels());
  const uint8_t *from = picture.data() + first * channels * sizeof(T);
  for (size_t i = 0; i < count; ++i, rgba += 4, from += channels * sizeof(T)) {
    T values[4]{};
    std::memcpy(values, from, channels * sizeof(T));
    rgba[3] = channels == 4 ? number(values[3]) : 1.0f;
    for (size_t c = 0; c < 3; ++c)
      rgba[c] = number(values[channels == 1 ? 0 : c]);
  }
}

using Load = void (*)(const PhImage &, size_t, size_t, float *);

Load loaderOf(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::R8:
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
    return loadAs<uint8_t>;
  case PhPixelFormat::R16F:
  case PhPixelFormat::RGBA16F:
    return loadAs<uint16_t>;
  case PhPixelFormat::R32F:
  case PhPixelFormat::RGBA32F:
    return loadAs<float>;
  default:
    return nullptr;
  }
}

} // namespace

PhColorManagement phColorManagement() {
  const auto manager = leaseManager();
  return manager ? PhColorManagement{manager->name(), manager->revision()}
                 : PhColorManagement{};
}

std::shared_ptr<PhImage> phPictureToLight(const PhImage &picture,
                                          const PhColorConversion &toLight) {
  const Load load = loaderOf(picture.format());
  if (!load || !picture.isValid() || !toLight)
    return nullptr;
  const int width = picture.width(), height = picture.height();
  auto light = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA16F);
  auto *const halves = reinterpret_cast<uint16_t *>(light->data());
  phParallelRows(width, height, [&](int firstRow, int lastRow) {
    constexpr size_t kAtOnce = 4096; // that stay in the processor's cache
    std::vector<float> pixels(kAtOnce * 4);
    std::vector<float> alpha(kAtOnce);
    const size_t end = static_cast<size_t>(lastRow) * width;
    for (size_t at = static_cast<size_t>(firstRow) * width; at < end;
         at += kAtOnce) {
      const size_t count = std::min(kAtOnce, end - at);
      load(picture, at, count, pixels.data());
      for (size_t i = 0; i < count; ++i)
        alpha[i] = pixels[i * 4 + 3];
      toLight(pixels.data(), count);
      uint16_t *to = halves + at * 4;
      for (size_t i = 0; i < count; ++i, to += 4) {
        for (size_t c = 0; c < 3; ++c)
          to[c] = phFloatToHalf(pixels[i * 4 + c]);
        to[3] = phFloatToHalf(alpha[i]);
      }
    }
  });
  // Brighter than a half holds, or no number at all: as an EXR's are taken.
  PhLightPixels{}.finish(halves, width, height);
  light->setColorSpace({.transfer = PhColorTransfer::Linear});
  return light;
}

PhPictureRead phReadPicture(const std::string &path,
                            const std::string &colorSpace) {
  PhPictureRead read;
  if (!colorSpace.empty()) {
    // The conversion is the manager's code: declared after its lease, it is
    // gone before it.
    const auto manager = leaseManager();
    if (!manager) {
      read.problem = std::format("Nothing here knows the colour space {}. "
                                 "Turn on the OpenColorIO plugin.",
                                 colorSpace);
    } else {
      read.management = {manager->name(), manager->revision()};
      try {
        if (const PhColorConversion toLight =
                manager->toLight(colorSpace, read.problem)) {
          PhImage stored;
          if (!PhReadImage(path, stored, {{"asStored", PhVariant(true)}}))
            return read;
          read.image = phPictureToLight(stored, toLight);
          if (read.image)
            return read;
          read.problem = "Pixels of this kind cannot be converted.";
        }
      } catch (const std::exception &e) {
        read.problem = e.what();
      }
    }
  }
  auto image = std::make_shared<PhImage>();
  if (PhReadImage(path, *image) && image->isValid())
    read.image = std::move(image);
  return read;
}

#include "render/PhPictureColorSpace.hpp"

#include "PhEngine.hpp"
#include "codec/PhCodecs.hpp"
#include "codec/image/impl/PhLightPixels.hpp"
#include "core/PhImage.hpp"
#include "core/PhLightCurve.hpp"
#include "core/PhProviderServer.hpp"
#include "math/PhHalf.hpp"
#include "os/PhParallel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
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

std::string nobodyKnows(const std::string &colorSpace) {
  return std::format("Nothing here knows the colour space {}. "
                     "Turn on the OpenColorIO plugin.",
                     colorSpace);
}

} // namespace

PhColorManagement phColorManagement() {
  const auto manager = leaseManager();
  return manager ? PhColorManagement{manager->name(), manager->revision()}
                 : PhColorManagement{};
}

std::string phColorSpaceOptions(const std::string &none) {
  std::string options = "\t" + none;
  if (const auto manager = leaseManager())
    for (const auto &name : manager->colorSpaces())
      options += "\n" + name;
  return options;
}

std::shared_ptr<const PhLightCurve>
phLightCurveOf(const PhColorConversion &toLight, std::string &error) {
  // As fine as the signal of a 12-bit camera; between two of them a log is a
  // straight line to a millionth.
  constexpr size_t kEntries = 4096;
  constexpr size_t kLast = kEntries - 1;
  // The brightest a half holds: the GPU keeps the curve in them.
  constexpr float kBrightest = 65504.0f;
  const auto refuse = [&](const char *why) {
    error = why;
    return nullptr;
  };
  if (!toLight)
    return refuse("There is no conversion.");

  // One channel at a time up the signal, the others at 0; then all at 0.
  std::vector<float> pixels((3 * kEntries + 1) * 4, 0.0f);
  const auto pixel = [&](size_t channel, size_t entry) {
    return pixels.data() + (channel * kEntries + entry) * 4;
  };
  for (size_t c = 0; c < 3; ++c)
    for (size_t i = 0; i < kEntries; ++i)
      pixel(c, i)[c] = static_cast<float>(i) / static_cast<float>(kLast);
  toLight(pixels.data(), pixels.size() / 4);
  if (!std::ranges::all_of(pixels, [](float v) { return std::isfinite(v); }))
    return refuse("Some of its signals stand for no light at all.");

  auto curve = std::make_shared<PhLightCurve>();
  curve->entries.resize(kEntries);
  const float *none = pixel(3, 0);
  for (size_t row = 0; row < 3; ++row)
    curve->toLight[row][3] = none[row];
  constexpr std::array channels = {&PhRgbF::r, &PhRgbF::g, &PhRgbF::b};
  for (size_t c = 0; c < 3; ++c) {
    // What the channel adds, all the way up: in one direction if the curve
    // comes before the matrix. That is the matrix's column, and how far along
    // it an entry lies is the curve.
    std::array<double, 3> full{};
    double length = 0.0, most = 0.0;
    for (size_t row = 0; row < 3; ++row) {
      full[row] = static_cast<double>(pixel(c, kLast)[row]) - none[row];
      length += full[row] * full[row];
      most = std::max(most, std::abs(full[row]));
    }
    if (most <= 0.0)
      continue; // a channel that adds nothing
    for (size_t row = 0; row < 3; ++row)
      curve->toLight[row][c] = static_cast<float>(full[row] / most);
    for (size_t i = 0; i < kEntries; ++i) {
      double along = 0.0;
      for (size_t row = 0; row < 3; ++row)
        along +=
            (static_cast<double>(pixel(c, i)[row]) - none[row]) * full[row];
      curve->entries[i].*channels[c] = std::clamp(
          static_cast<float>(along / length * most), -kBrightest, kBrightest);
    }
  }

  // Whether that is all there is to it: colours of every kind, against the
  // conversion itself.
  constexpr int kSteps = 9;
  std::vector<PhRgbF> signals;
  std::vector<float> exact;
  for (int r = 0; r < kSteps; ++r)
    for (int g = 0; g < kSteps; ++g)
      for (int b = 0; b < kSteps; ++b) {
        const auto at = [](int step) { return step / float(kSteps - 1); };
        signals.push_back({at(r), at(g), at(b)});
        exact.insert(exact.end(), {at(r), at(g), at(b), 1.0f});
      }
  toLight(exact.data(), signals.size());
  for (size_t i = 0; i < signals.size(); ++i) {
    const float *wanted = &exact[i * 4];
    const PhRgbF got = (*curve)(signals[i]);
    const float off =
        std::max({std::abs(got.r - wanted[0]), std::abs(got.g - wanted[1]),
                  std::abs(got.b - wanted[2])});
    // Next to the colour's own brightness; a camera's log is off by a
    // thousandth of it, one of another shape by half or more.
    const float bright = std::max(
        {std::abs(wanted[0]), std::abs(wanted[1]), std::abs(wanted[2]), 0.01f});
    if (!(off <= 0.03f * bright))
      return refuse("It is not a curve for each channel and a matrix, which is "
                    "what a movie can be read by.");
  }
  return curve;
}

PhLightCurveRead phReadLightCurve(const std::string &colorSpace) {
  PhLightCurveRead read;
  if (colorSpace.empty())
    return read;
  // The conversion is the manager's code, as in phReadPicture.
  const auto manager = leaseManager();
  if (!manager) {
    read.problem = nobodyKnows(colorSpace);
    return read;
  }
  read.management = {manager->name(), manager->revision()};
  try {
    if (const PhColorConversion toLight =
            manager->toLight(colorSpace, read.problem))
      read.curve = phLightCurveOf(toLight, read.problem);
  } catch (const std::exception &e) {
    read.curve.reset();
    read.problem = e.what();
  }
  return read;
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
      read.problem = nobodyKnows(colorSpace);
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

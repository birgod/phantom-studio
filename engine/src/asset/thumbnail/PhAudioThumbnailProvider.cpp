#include "PhAudioThumbnailProvider.hpp"
#include "PhAudioClipResource.hpp"
#include "PhImage.hpp"
#include "PhMediaDecoder.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr uint8_t kWaveGray = 230;
// Decode cap so a very long file cannot stall the thumbnail worker.
constexpr double kMaxDecodeSeconds = 600.0;

} // namespace

bool PhAudioThumbnailProvider::canHandle(const std::string &typeName) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getType<PhAudioClipResource>();
  return ti && base && ti->isDerivedFrom(base);
}

std::shared_ptr<PhImage>
PhAudioThumbnailProvider::generate(const PhAsset &asset,
                                   const std::string &sourcePath, int size) {
  PhMediaDecoder decoder;
  if (!decoder.open(sourcePath, false, true))
    return nullptr;
  const auto &info = decoder.info();
  if (!info.hasAudio || info.sampleRate <= 0 || info.channels <= 0)
    return nullptr;

  const double seconds = info.duration > 0.0
                             ? std::min(info.duration, kMaxDecodeSeconds)
                             : kMaxDecodeSeconds;
  const int64_t totalFrames =
      std::max<int64_t>(1, static_cast<int64_t>(seconds * info.sampleRate));

  std::vector<float> peaks(size, 0.0f);
  std::vector<float> buffer(4096 * info.channels);
  int64_t frameIndex = 0;
  while (frameIndex < totalFrames) {
    const int frames = decoder.readAudio(buffer.data(), 4096);
    if (frames <= 0)
      break;
    for (int i = 0; i < frames; ++i, ++frameIndex) {
      float amplitude = 0.0f;
      for (int c = 0; c < info.channels; ++c)
        amplitude =
            std::max(amplitude, std::abs(buffer[i * info.channels + c]));
      const int column =
          std::min<int64_t>(size - 1, frameIndex * size / totalFrames);
      peaks[column] = std::max(peaks[column], std::min(amplitude, 1.0f));
    }
  }
  if (frameIndex == 0)
    return nullptr;

  auto canvas = std::make_shared<PhImage>(size, size, PhPixelFormat::RGBA8);
  canvas->fill(0, 0, 0, 0);
  uint8_t *data = canvas->data();
  const float center = size / 2.0f;
  const float halfSpan = size * 0.35f;
  for (int x = 0; x < size; ++x) {
    // A hairline at zero keeps silent regions visible.
    const int extent =
        std::max(1, static_cast<int>(std::round(peaks[x] * halfSpan)));
    for (int y = static_cast<int>(center) - extent;
         y < static_cast<int>(center) + extent; ++y) {
      if (y < 0 || y >= size)
        continue;
      uint8_t *pixel = data + (y * size + x) * 4;
      pixel[0] = kWaveGray;
      pixel[1] = kWaveGray;
      pixel[2] = kWaveGray;
      pixel[3] = 255;
    }
  }
  return canvas;
}

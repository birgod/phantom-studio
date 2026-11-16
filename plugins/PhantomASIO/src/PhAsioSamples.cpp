#include "PhAsioSamples.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {

// Full scale of an integer layout: one past its largest sample.
double fullScale(PhAsioSampleType type) {
  switch (type) {
  case PhAsioSampleType::Int16:
  case PhAsioSampleType::Int32_16:
    return 32768.0;
  case PhAsioSampleType::Int32_18:
    return 131072.0;
  case PhAsioSampleType::Int32_20:
    return 524288.0;
  case PhAsioSampleType::Int24:
  case PhAsioSampleType::Int32_24:
    return 8388608.0;
  case PhAsioSampleType::Int32:
    return 2147483648.0;
  default:
    return 1.0;
  }
}

// Rounded, and held inside the layout: a mix that overshoots must clip, not
// wrap round to the other rail.
int32_t quantize(float sample, double scale) {
  const double scaled = std::nearbyint(static_cast<double>(sample) * scale);
  return static_cast<int32_t>(std::clamp(scaled, -scale, scale - 1.0));
}

template <typename T> T load(const uint8_t *at) {
  T value;
  std::memcpy(&value, at, sizeof(T));
  return value;
}

template <typename T> void store(uint8_t *at, T value) {
  std::memcpy(at, &value, sizeof(T));
}

} // namespace

int phAsioBytesPerSample(PhAsioSampleType type) {
  switch (type) {
  case PhAsioSampleType::Int16:
    return 2;
  case PhAsioSampleType::Int24:
    return 3;
  case PhAsioSampleType::Float64:
    return 8;
  case PhAsioSampleType::Unsupported:
    return 0;
  default:
    return 4;
  }
}

void phAsioToFloat(PhAsioSampleType type, const void *source, float *target,
                   int stride, int frames) {
  const auto *bytes = static_cast<const uint8_t *>(source);
  const double scale = 1.0 / fullScale(type);
  for (int f = 0; f < frames; ++f) {
    float &out = target[static_cast<size_t>(f) * stride];
    switch (type) {
    case PhAsioSampleType::Int16:
      out = static_cast<float>(load<int16_t>(bytes + f * 2) * scale);
      break;
    case PhAsioSampleType::Int24: {
      const uint8_t *at = bytes + f * 3;
      // The top byte carries the sign.
      const int32_t sample =
          at[0] | (at[1] << 8) |
          (static_cast<int32_t>(static_cast<int8_t>(at[2])) << 16);
      out = static_cast<float>(sample * scale);
      break;
    }
    case PhAsioSampleType::Float32:
      out = load<float>(bytes + f * 4);
      break;
    case PhAsioSampleType::Float64:
      out = static_cast<float>(load<double>(bytes + f * 8));
      break;
    case PhAsioSampleType::Unsupported:
      out = 0.0f;
      break;
    default:
      out = static_cast<float>(load<int32_t>(bytes + f * 4) * scale);
      break;
    }
  }
}

void phAsioFromFloat(PhAsioSampleType type, const float *source, int stride,
                     void *target, int frames) {
  auto *bytes = static_cast<uint8_t *>(target);
  const double scale = fullScale(type);
  for (int f = 0; f < frames; ++f) {
    const float in = source[static_cast<size_t>(f) * stride];
    switch (type) {
    case PhAsioSampleType::Int16:
      store(bytes + f * 2, static_cast<int16_t>(quantize(in, scale)));
      break;
    case PhAsioSampleType::Int24: {
      const int32_t sample = quantize(in, scale);
      uint8_t *at = bytes + f * 3;
      at[0] = static_cast<uint8_t>(sample);
      at[1] = static_cast<uint8_t>(sample >> 8);
      at[2] = static_cast<uint8_t>(sample >> 16);
      break;
    }
    case PhAsioSampleType::Float32:
      store(bytes + f * 4, in);
      break;
    case PhAsioSampleType::Float64:
      store(bytes + f * 8, static_cast<double>(in));
      break;
    case PhAsioSampleType::Unsupported:
      break;
    default:
      store(bytes + f * 4, quantize(in, scale));
      break;
    }
  }
}

int phAsioPickBufferSize(int wanted, int minimum, int maximum, int preferred,
                         int granularity) {
  if (wanted <= 0 || minimum <= 0 || maximum < minimum)
    return preferred;
  wanted = std::clamp(wanted, minimum, maximum);

  if (granularity == -1) {
    int best = minimum;
    for (int size = minimum; size <= maximum; size *= 2)
      if (std::abs(size - wanted) < std::abs(best - wanted))
        best = size;
    return best;
  }
  if (granularity > 0) {
    const int steps = (wanted - minimum + granularity / 2) / granularity;
    const int most = (maximum - minimum) / granularity;
    return minimum + std::min(steps, most) * granularity;
  }
  return preferred;
}

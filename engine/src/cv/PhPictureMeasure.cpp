#include "cv/PhPictureMeasure.hpp"

#include "core/PhImageOps.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstring>
#include <numbers>
#include <utility>

#include <unsupported/Eigen/FFT>

namespace {

struct Texel {
  float red = 0.0f;
  float green = 0.0f;
  float blue = 0.0f;
  float alpha = 1.0f;

  float brightness() const {
    return 0.2126f * red + 0.7152f * green + 0.0722f * blue;
  }
};

// The pixels of any picture, one at a time.
class Texels {
private:
  std::shared_ptr<PhImage> _converted;
  const uint8_t *_data = nullptr;
  size_t _row = 0;
  size_t _pixel = 0;
  std::array<int, 4> _channels{}; // of red, green, blue and alpha; -1 is none
  bool _isFloat = false;

public:
  int width = 0;
  int height = 0;

  explicit Texels(const PhImage &given) {
    const PhImage *image = &given;
    const auto has = [&](std::array<int, 4> channels) {
      _channels = channels;
      return true;
    };
    const auto reads = [&](PhPixelFormat format) {
      switch (format) {
      case PhPixelFormat::R8:
      case PhPixelFormat::R32F:
        return has({0, 0, 0, -1});
      case PhPixelFormat::RG8:
      case PhPixelFormat::RG32F:
        return has({0, 1, -1, -1});
      case PhPixelFormat::RGB8:
        return has({0, 1, 2, -1});
      case PhPixelFormat::RGBA8:
        return has({0, 1, 2, 3});
      case PhPixelFormat::BGR8:
        return has({2, 1, 0, -1});
      case PhPixelFormat::BGRA8:
        return has({2, 1, 0, 3});
      default:
        return false;
      }
    };
    if (!image->isValid())
      return;
    if (!reads(image->format())) {
      _converted = PhImageOps::convert(given, PhPixelFormat::RGBA8);
      image = _converted.get();
      if (!image || !image->isValid() || !reads(image->format()))
        return;
    }
    _data = image->data();
    _pixel = static_cast<size_t>(image->bytesPerPixel());
    _row = _pixel * static_cast<size_t>(image->width());
    _isFloat = phIsFloatFormat(image->format());
    width = image->width();
    height = image->height();
  }

  bool isThere() const { return _data && width > 0 && height > 0; }

  Texel at(int x, int y) const {
    const uint8_t *pixel =
        _data + static_cast<size_t>(y) * _row + static_cast<size_t>(x) * _pixel;
    const auto read = [&](int channel, float otherwise) {
      if (channel < 0)
        return otherwise;
      if (!_isFloat)
        return static_cast<float>(pixel[channel]) / 255.0f;
      float value = 0.0f;
      std::memcpy(&value, pixel + static_cast<size_t>(channel) * sizeof(float),
                  sizeof(float));
      return value;
    };
    return {read(_channels[0], 0.0f), read(_channels[1], 0.0f),
            read(_channels[2], 0.0f), read(_channels[3], 1.0f)};
  }
};

constexpr int kMostPlaces = 512; // across and down, that a histogram reads
constexpr int kFineSteps = 1024; // that levels are looked for in

// The middle of the part `index` of `count` that `length` pixels are cut into.
int middleOf(int index, int count, int length) {
  return static_cast<int>((2LL * index + 1) * length / (2LL * count));
}

} // namespace

PhPictureHistogram
phPictureHistogram(const PhImage &image,
                   const PhPictureHistogramOptions &options) {
  PhPictureHistogram histogram;
  const int steps = std::max(options.steps, 1);
  for (auto &shares : histogram.shares)
    shares.assign(static_cast<size_t>(steps), 0.0);
  const Texels texels(image);
  if (!texels.isThere())
    return histogram;

  const double range = std::max(options.highest - options.lowest, 1e-9);
  const auto stepOf = [&](float level, int count) {
    const double step = (level - options.lowest) / range * count;
    return static_cast<size_t>(
        std::clamp(step, 0.0, static_cast<double>(count - 1)));
  };
  std::vector<double> fine(kFineSteps, 0.0);
  std::array<double, 3> sums{};
  double total = 0.0, sum = 0.0, squares = 0.0;
  double least = HUGE_VAL, most = -HUGE_VAL;
  const int across = std::min(texels.width, kMostPlaces);
  const int down = std::min(texels.height, kMostPlaces);
  for (int j = 0; j < down; ++j) {
    const int y = middleOf(j, down, texels.height);
    for (int i = 0; i < across; ++i) {
      const Texel texel = texels.at(middleOf(i, across, texels.width), y);
      const float level = texel.brightness();
      const double weight = texel.alpha;
      if (!std::isfinite(level) || weight <= 0.0)
        continue;
      const std::array<float, 4> levels = {level, texel.red, texel.green,
                                           texel.blue};
      for (size_t c = 0; c < levels.size(); ++c)
        histogram.shares[c][stepOf(levels[c], steps)] += weight;
      fine[stepOf(level, kFineSteps)] += weight;
      for (size_t c = 0; c < sums.size(); ++c)
        sums[c] += weight * levels[c + 1];
      total += weight;
      sum += weight * level;
      squares += weight * level * level;
      least = std::min<double>(least, level);
      most = std::max<double>(most, level);
    }
  }
  if (total <= 0.0)
    return histogram;

  for (auto &shares : histogram.shares)
    for (double &share : shares)
      share /= total;
  histogram.color = PhColor(static_cast<float>(sums[0] / total),
                            static_cast<float>(sums[1] / total),
                            static_cast<float>(sums[2] / total), 1.0f);
  histogram.mean = sum / total;
  histogram.contrast = std::sqrt(
      std::max(squares / total - histogram.mean * histogram.mean, 0.0));
  // The level that `share` of the picture is below. Never beyond what there is,
  // whatever steps that is found by.
  const auto levelAt = [&](double share) {
    double left = share * total;
    size_t step = 0;
    while (step + 1 < fine.size() && fine[step] < left)
      left -= fine[step++];
    const double part = fine[step] > 0.0 ? left / fine[step] : 0.0;
    return std::clamp(options.lowest + range * (step + part) / kFineSteps,
                      least, most);
  };
  const double ignored = std::clamp(options.ignored, 0.0, 0.5);
  histogram.median = levelAt(0.5);
  histogram.darkest = ignored > 0.0 ? levelAt(ignored) : least;
  histogram.brightest = ignored > 0.0 ? levelAt(1.0 - ignored) : most;
  histogram.isValid = true;
  return histogram;
}

std::shared_ptr<PhImage> phDrawHistogram(const PhPictureHistogram &histogram,
                                         int width, int height) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  double highest = 0.0;
  for (size_t c = 1; c < histogram.shares.size(); ++c)
    for (const double share : histogram.shares[c])
      highest = std::max(highest, share);
  const size_t steps = histogram.shares[0].size();
  uint8_t *pixel = image->data();
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x, pixel += 4) {
      const size_t step = static_cast<size_t>(x) * steps / width;
      for (size_t c = 0; c < 3; ++c) {
        const double bar =
            highest > 0.0 ? histogram.shares[c + 1][step] / highest : 0.0;
        pixel[c] = height - y <= std::lround(bar * height) ? 230 : 25;
      }
      pixel[3] = 255;
    }
  return image;
}

// ── Waves ───────────────────────────────────────────────────────────────────

struct PhPictureSpectrumMeter::Impl {
  using Number = std::complex<float>;
  Eigen::FFT<float> fft;
  std::vector<float> window; // for as many pixels as it is long
  std::vector<float> levels;
  std::vector<Number> waves;
  std::vector<Number> line;
  std::vector<Number> turned;

  // The picture's brightness, size x size. Each is the mean of what it stands
  // for, of up to 4 places across and down: a fine pattern that is left out
  // must not come back as a coarse one.
  void shrink(const Texels &texels, int size) {
    levels.resize(static_cast<size_t>(size) * size);
    const int across = std::clamp(texels.width / size, 1, 4);
    const int down = std::clamp(texels.height / size, 1, 4);
    std::vector<int> columns;
    for (int i = 0; i < size * across; ++i)
      columns.push_back(middleOf(i, size * across, texels.width));
    for (int y = 0; y < size; ++y)
      for (int x = 0; x < size; ++x) {
        float sum = 0.0f;
        for (int j = 0; j < down; ++j) {
          const int row = middleOf(y * down + j, size * down, texels.height);
          for (int i = 0; i < across; ++i) {
            const Texel texel =
                texels.at(columns[static_cast<size_t>(x * across + i)], row);
            const float level = texel.brightness() * texel.alpha;
            sum += std::isfinite(level) ? level : 0.0f;
          }
        }
        levels[static_cast<size_t>(y) * size + x] =
            sum / static_cast<float>(across * down);
      }
  }

  // Fades out at its edges: the transform has the picture go on from one edge
  // at the other, and that step would be a cross of waves over everything.
  void transform(int size) {
    const auto n = static_cast<size_t>(size);
    if (window.size() != n) {
      window.resize(n);
      for (size_t i = 0; i < n; ++i)
        window[i] = static_cast<float>(
            0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / size));
    }
    double sum = 0.0, weight = 0.0;
    for (size_t y = 0; y < n; ++y)
      for (size_t x = 0; x < n; ++x) {
        sum += static_cast<double>(window[y] * window[x]) * levels[y * n + x];
        weight += static_cast<double>(window[y] * window[x]);
      }
    const auto mean = static_cast<float>(sum / weight);
    waves.resize(n * n);
    line.resize(n);
    turned.resize(n);
    for (size_t y = 0; y < n; ++y) {
      for (size_t x = 0; x < n; ++x)
        line[x] = (levels[y * n + x] - mean) * window[y] * window[x];
      fft.fwd(turned.data(), line.data(), size);
      std::ranges::copy(turned, waves.begin() + static_cast<ptrdiff_t>(y * n));
    }
    for (size_t x = 0; x < n; ++x) {
      for (size_t y = 0; y < n; ++y)
        line[y] = waves[y * n + x];
      fft.fwd(turned.data(), line.data(), size);
      for (size_t y = 0; y < n; ++y)
        waves[y * n + x] = turned[y];
    }
  }
};

PhPictureSpectrumMeter::PhPictureSpectrumMeter()
    : _impl(std::make_unique<Impl>()) {}
PhPictureSpectrumMeter::~PhPictureSpectrumMeter() = default;

int PhPictureSpectrumMeter::bandsOf(int size) {
  return std::bit_width(static_cast<unsigned>(std::max(size, 4))) - 2;
}

PhPictureSpectrum PhPictureSpectrumMeter::measure(const PhImage &image,
                                                  int size, bool draws) {
  size = static_cast<int>(std::bit_floor(
      static_cast<unsigned>(std::clamp(size, kSmallest, kLargest))));
  PhPictureSpectrum spectrum;
  const int bands = bandsOf(size);
  spectrum.bands.assign(static_cast<size_t>(bands), 0.0);
  const Texels texels(image);
  if (!texels.isThere())
    return spectrum;
  size = std::min(size, static_cast<int>(std::bit_floor(static_cast<unsigned>(
                            std::min(texels.width, texels.height)))));
  if (size < 4)
    return spectrum;
  _impl->shrink(texels, size);
  _impl->transform(size);

  // A wave across the shorter side is a longer one along the longer side.
  const double longer = std::max(texels.width, texels.height);
  const double perColumn = longer / texels.width;
  const double perRow = longer / texels.height;
  // The window lets three eighths of the power through each way.
  const double scale = 1.0 / (std::pow(size, 4.0) * 0.375 * 0.375);
  const auto n = static_cast<size_t>(size);
  const auto signedOf = [&](size_t i) {
    const int wave = static_cast<int>(i);
    return wave < size / 2 ? wave : wave - size;
  };
  double total = 0.0, along = 0.0, across = 0.0;
  for (size_t j = 0; j < n; ++j)
    for (size_t i = 0; i < n; ++i) {
      if (i == 0 && j == 0)
        continue;
      const double x = signedOf(i) * perColumn;
      const double y = -signedOf(j) * perRow; // up
      const double power = std::norm(_impl->waves[j * n + i]) * scale;
      const double squared = x * x + y * y;
      const int band = std::clamp(
          static_cast<int>(std::floor(0.5 * std::log2(squared))), 0, bands - 1);
      spectrum.bands[static_cast<size_t>(band)] += power;
      total += power;
      // By twice the angle: a wave goes both ways.
      along += power * (x * x - y * y) / squared;
      across += power * 2.0 * x * y / squared;
    }
  spectrum.isValid = true;
  // Of a flat picture there is what rounding leaves, which goes no way.
  if (total > 1e-8) {
    double sum = 0.0;
    for (size_t band = 0; band < spectrum.bands.size(); ++band)
      sum += spectrum.bands[band] * static_cast<double>(band);
    spectrum.fineness = sum / total / (bands - 1);
    spectrum.directed = std::min(std::hypot(along, across) / total, 1.0);
    // Lines run across the way their waves go.
    const double degrees =
        std::atan2(across, along) * 90.0 / std::numbers::pi + 90.0;
    spectrum.angle = degrees >= 180.0 ? degrees - 180.0 : degrees;
  }
  for (double &band : spectrum.bands)
    band = std::sqrt(band);

  if (draws) {
    spectrum.image =
        std::make_shared<PhImage>(size, size, PhPixelFormat::RGBA8);
    uint8_t *pixel = spectrum.image->data();
    // A wave from black to white is white. The window leaves a quarter of its
    // height, and half of that goes each way.
    const double full = 256.0 / std::pow(size, 4.0);
    for (size_t j = 0; j < n; ++j)
      for (size_t i = 0; i < n; ++i, pixel += 4) {
        const size_t from = ((j + n / 2) % n) * n + (i + n / 2) % n;
        const double strength = std::norm(_impl->waves[from]) * full;
        const double shade =
            strength > 0.0 ? 1.0 + std::log10(strength) / 8.0 : 0.0;
        const auto grey = static_cast<uint8_t>(
            std::lround(std::clamp(shade, 0.0, 1.0) * 255));
        pixel[0] = pixel[1] = pixel[2] = grey;
        pixel[3] = 255;
      }
  }
  return spectrum;
}

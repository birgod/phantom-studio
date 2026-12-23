#include "audio/dsp/PhAudioWavetable.hpp"

#include "audio/PhAudioClip.hpp"
#include "audio/dsp/PhAudioFft.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <map>
#include <utility>

namespace {

// A row longer than this is no waveform; and all of them together are not to
// take more than some tens of megabytes.
constexpr int kLongestWave = 8192;
constexpr int64_t kMostWaves = 1 << 20;

// Through four of them (Catmull-Rom), `t` on the way from b to c.
float through(float a, float b, float c, float d, float t) {
  return b + 0.5f * t *
                 (c - a +
                  t * (2.0f * a - 5.0f * b + 4.0f * c - d +
                       t * (3.0f * (b - c) + d - a)));
}

} // namespace

PhAudioWavetable::~PhAudioWavetable() = default;

PhAudioWavetable::Layout PhAudioWavetable::layoutOf(const PhAudioClip &clip,
                                                    const Cut &cut) {
  if (!clip.isValid())
    return {};
  const int64_t length = clip.frameCount();
  const auto frameAt = [&](double seconds) {
    const double frame = seconds * clip.sampleRate();
    return std::isfinite(frame)
               ? static_cast<int64_t>(
                     std::clamp(frame + 0.5, 0.0, static_cast<double>(length)))
               : int64_t{0};
  };
  Layout made;
  made.first = frameAt(cut.start);
  made.frames = (cut.end > 0.0 ? frameAt(cut.end) : length) - made.first;
  if (made.frames < 2)
    return {};
  int64_t rows = 1;
  if (cut.rowLength > 0) {
    // What is shorter than a row is one.
    made.isEven = true;
    made.rowLength = static_cast<int>(
        std::min<int64_t>(std::max(2, cut.rowLength), made.frames));
    rows = made.frames / made.rowLength;
  } else {
    rows = std::clamp<int64_t>(cut.rows, 1, made.frames / 2);
  }
  made.isCutShort = rows > kMostRows;
  made.rows = static_cast<int>(std::min<int64_t>(rows, kMostRows));
  if (!made.isEven)
    made.rowLength =
        static_cast<int>((made.frames + made.rows - 1) / made.rows);
  return made;
}

std::shared_ptr<const PhAudioWavetable>
PhAudioWavetable::make(std::shared_ptr<const PhAudioClip> clip,
                       const Cut &cut) {
  const Layout layout = clip ? layoutOf(*clip, cut) : Layout{};
  if (layout.rows == 0)
    return nullptr;
  std::shared_ptr<PhAudioWavetable> made(new PhAudioWavetable());
  made->_layout = layout;
  made->_channels = clip->channels();
  made->_clip = std::move(clip);
  if (layout.rowLength <= kLongestWave &&
      static_cast<int64_t>(layout.rowLength) * layout.rows <= kMostWaves)
    made->build();
  return made;
}

void PhAudioWavetable::build() {
  const int most = std::max(1, _layout.rowLength / 2);
  std::map<int, std::unique_ptr<PhAudioFft>> transforms;
  const auto transform = [&](int size) -> PhAudioFft & {
    auto &one = transforms[size];
    if (!one)
      one = std::make_unique<PhAudioFft>(size);
    return *one;
  };
  // Four samples for the shortest wave of each, which is enough for reading
  // between them to be exact to the ear.
  for (int k = 0;; ++k) {
    const int harmonics =
        std::max(1, static_cast<int>(most / std::exp2(k / 2.0)));
    const auto size = static_cast<int>(
        std::bit_ceil(static_cast<unsigned>(std::max(16, harmonics * 4))));
    _levels.push_back({_stride, size, harmonics});
    _stride += static_cast<size_t>(size);
    if (harmonics == 1)
      break;
  }
  _samples.assign(_stride * static_cast<size_t>(_layout.rows) *
                      static_cast<size_t>(_channels),
                  0.0f);

  const float *from = _clip->samples()->data();
  std::vector<float> wave;
  std::vector<std::complex<float>> spectrum;
  std::vector<std::complex<float>> part;
  for (int c = 0; c < _channels; ++c)
    for (int r = 0; r < _layout.rows; ++r) {
      const int64_t begin = _layout.begin(r);
      const int64_t length = _layout.end(r) - begin;
      const auto at = [&](int64_t frame) {
        const float value = from[static_cast<size_t>(
            (begin + (frame + length) % length) * _channels + c)];
        return std::isfinite(value) ? value : 0.0f;
      };
      // As long as a transform takes: as it is, or drawn between its samples.
      const bool isWhole =
          length >= 16 && std::has_single_bit(static_cast<uint64_t>(length));
      const auto size = static_cast<int>(std::bit_ceil(static_cast<uint64_t>(
          isWhole ? length : std::max<int64_t>(16, length * 4))));
      wave.resize(static_cast<size_t>(size));
      for (int i = 0; i < size; ++i) {
        const double place =
            static_cast<double>(i) * static_cast<double>(length) / size;
        const auto whole = static_cast<int64_t>(place);
        wave[static_cast<size_t>(i)] =
            isWhole
                ? at(i)
                : through(
                      at(whole - 1), at(whole), at(whole + 1), at(whole + 2),
                      static_cast<float>(place - static_cast<double>(whole)));
      }
      PhAudioFft &whole = transform(size);
      spectrum.resize(static_cast<size_t>(whole.bins()));
      whole.forward(wave.data(), spectrum.data());
      // Half the rate is in there once, and every other twice.
      spectrum.back() *= 0.5f;

      float *to =
          _samples.data() + _stride * static_cast<size_t>(c * _layout.rows + r);
      for (const Level &level : _levels) {
        PhAudioFft &back = transform(level.size);
        part.assign(static_cast<size_t>(back.bins()), {});
        const auto scale =
            static_cast<float>(level.size) / static_cast<float>(size);
        const int top = std::min(level.harmonics, whole.bins() - 1);
        for (int bin = 0; bin <= top; ++bin)
          part[static_cast<size_t>(bin)] =
              spectrum[static_cast<size_t>(bin)] * scale;
        back.inverse(part.data(), to + level.offset);
      }
    }
}

PhAudioWavetable::Detail PhAudioWavetable::detail(double step) const {
  step = std::abs(step);
  if (_levels.size() < 2 || !(step > 0.0))
    return {};
  // How many levels down the first is that holds nothing too high.
  const double wanted = 2.0 * std::log2(2.0 * step * _levels[0].harmonics);
  if (wanted <= -1.0)
    return {};
  const int last = static_cast<int>(_levels.size()) - 1;
  const int level = std::max(0, static_cast<int>(std::ceil(wanted)));
  if (level >= last)
    return {last, 0.0f};
  // Over into the next before it is needed, so that a glide has no steps.
  return {level, static_cast<float>(
                     std::clamp((wanted - (level - 1)) * 4.0 - 3.0, 0.0, 1.0))};
}

float PhAudioWavetable::readLevel(const float *row, const Level &level,
                                  double phase) const {
  const double place = phase * level.size;
  const auto whole = static_cast<int>(place);
  const auto t = static_cast<float>(place - whole);
  const float *from = row + level.offset;
  const int mask = level.size - 1;
  return through(from[(whole - 1) & mask], from[whole & mask],
                 from[(whole + 1) & mask], from[(whole + 2) & mask], t);
}

float PhAudioWavetable::readClip(int channel, int row, double phase) const {
  const int64_t begin = _layout.begin(row);
  const int64_t end = _layout.end(row);
  const double place =
      static_cast<double>(begin) + phase * static_cast<double>(end - begin);
  const auto whole = static_cast<int64_t>(place);
  const float *samples = _clip->samples()->data();
  const int64_t length = _clip->frameCount();
  // On into the next row: rows gone through in turn are the clip.
  const auto at = [&](int64_t frame) {
    return frame >= 0 && frame < length
               ? samples[static_cast<size_t>(frame * _channels + channel)]
               : 0.0f;
  };
  return through(at(whole - 1), at(whole), at(whole + 1), at(whole + 2),
                 static_cast<float>(place - static_cast<double>(whole)));
}

float PhAudioWavetable::read(int channel, int row, double phase,
                             const Detail &detail) const {
  if (_levels.empty())
    return readClip(channel, row, phase);
  const float *from =
      _samples.data() +
      _stride * static_cast<size_t>(channel * _layout.rows + row);
  const float value =
      readLevel(from, _levels[static_cast<size_t>(detail.level)], phase);
  if (detail.next <= 0.0f)
    return value;
  return value +
         (readLevel(from, _levels[static_cast<size_t>(detail.level) + 1],
                    phase) -
          value) *
             detail.next;
}

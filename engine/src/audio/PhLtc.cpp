#include "PhLtc.hpp"
#include "PhAudioServer.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace {

// Bits 64..79 as sent.
constexpr uint8_t kSync[16] = {0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1};

int field(uint64_t data, int first, int count) {
  return static_cast<int>((data >> first) & ((uint64_t{1} << count) - 1));
}
void put(uint64_t &data, int first, int count, uint64_t value) {
  data |= (value & ((uint64_t{1} << count) - 1)) << first;
}

// Where the polarity bit is: 59 at 25 frames, 27 at 24 and 30.
int polarityBit(int nominalFps) { return nominalFps == 25 ? 59 : 27; }

// The seconds of an edge that rise 10 to 90 % across `riseTime`, for a sine
// edge: 2 asin(0.8) / pi of its width.
constexpr double kRiseOfWidth = 0.5903345;

} // namespace

uint64_t phLtcPack(const PhTimecode &tc, bool colorFrame, bool clockFlag) {
  uint64_t data = 0;
  put(data, 0, 4, tc.frames() % 10);
  put(data, 8, 2, tc.frames() / 10);
  put(data, 10, 1, tc.isDropFrame() ? 1 : 0);
  put(data, 11, 1, colorFrame ? 1 : 0);
  put(data, 16, 4, tc.seconds() % 10);
  put(data, 24, 3, tc.seconds() / 10);
  put(data, 32, 4, tc.minutes() % 10);
  put(data, 40, 3, tc.minutes() / 10);
  put(data, 48, 4, tc.hours() % 10);
  put(data, 56, 2, tc.hours() / 10);
  put(data, 58, 1, clockFlag ? 1 : 0);
  // The user bits, a nibble in each gap between the digits.
  constexpr int kGroups[8] = {4, 12, 20, 28, 36, 44, 52, 60};
  for (int g = 0; g < 8; ++g)
    put(data, kGroups[g], 4, tc.userBits() >> (4 * g));
  // An even number of ones in the whole frame, so each begins on the same
  // edge. The sync word has thirteen.
  const int ones = std::popcount(data) + 13;
  if (ones % 2 != 0)
    data |= uint64_t{1} << polarityBit(tc.nominalFps());
  return data;
}

bool phLtcUnpack(uint64_t data, PhTimecode &tc, PhFrameRate rate,
                 bool *colorFrame, bool *clockFlag) {
  const int fu = field(data, 0, 4), ft = field(data, 8, 2);
  const int su = field(data, 16, 4), st = field(data, 24, 3);
  const int mu = field(data, 32, 4), mt = field(data, 40, 3);
  const int hu = field(data, 48, 4), ht = field(data, 56, 2);
  if (fu > 9 || su > 9 || st > 5 || mu > 9 || mt > 5 || hu > 9 ||
      ht * 10 + hu > 23)
    return false;
  tc = PhTimecode(ht * 10 + hu, mt * 10 + mu, st * 10 + su, ft * 10 + fu, rate,
                  field(data, 10, 1) != 0);
  uint32_t bits = 0;
  constexpr int kGroups[8] = {4, 12, 20, 28, 36, 44, 52, 60};
  for (int g = 0; g < 8; ++g)
    bits |= static_cast<uint32_t>(field(data, kGroups[g], 4)) << (4 * g);
  tc.setUserBits(bits);
  if (colorFrame)
    *colorFrame = field(data, 11, 1) != 0;
  if (clockFlag)
    *clockFlag = field(data, 58, 1) != 0;
  return true;
}

// ── Decoder ────────────────────────────────────────────────────────────────

PhLtcDecoder::PhLtcDecoder(double sampleRate) : _sampleRate(sampleRate) {
  reset();
}

void PhLtcDecoder::reset() {
  _sample = 0;
  _dc = _envelope = _previous = 0.0f;
  _high = false;
  _lastCrossing = 0.0;
  _armed = false;
  _lastTransition = 0.0;
  // A guess to start from: a bit at 30 frames a second.
  _period = _sampleRate / (30.0 * 80.0);
  _halfPending = false;
  _gap = false;
  _sameRun = 0;
  _lastBit = -1;
  _count = 0;
  _maxFrame = -1;
  _lastFrameLabel = -1;
  _lastSecond = -1;
  _nominal = 0;
  _rejected = 0;
  _head = _size = 0;
}

void PhLtcDecoder::write(const float *samples, int count, int stride) {
  // Slow enough to leave the code's DC-free signal alone at a tenth of its
  // speed, quick enough to follow a hum.
  const float dcRate =
      1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 5.0f /
                      static_cast<float>(_sampleRate));
  const float release =
      std::exp(-1.0f / (0.05f * static_cast<float>(_sampleRate)));
  for (int i = 0; i < count; ++i, ++_sample) {
    const float x = samples[static_cast<size_t>(i) * stride];
    _dc += (x - _dc) * dcRate;
    const float y = x - _dc;
    _envelope = std::max(std::abs(y), _envelope * release);
    if ((y >= 0.0f) != (_previous >= 0.0f) && _previous != y)
      _lastCrossing = static_cast<double>(_sample - 1) +
                      static_cast<double>(_previous / (_previous - y));
    _previous = y;
    // Hysteresis well above the noise floor, so hiss between frames or a
    // silent input never reads as edges.
    const float threshold = std::max(0.15f * _envelope, 0.001f);
    if (!_high && y > threshold) {
      _high = true;
      transition(_lastCrossing);
    } else if (_high && y < -threshold) {
      _high = false;
      transition(_lastCrossing);
    }
  }
}

void PhLtcDecoder::transition(double at) {
  if (!_armed) {
    _armed = true;
    _lastTransition = at;
    return;
  }
  const double interval = at - _lastTransition;
  const double from = _lastTransition;
  _lastTransition = at;
  if (interval <= 0.0)
    return;

  // Far longer than a bit: a gap in the signal -- unless the next is as long,
  // and then it has slowed down that much.
  if (interval > 1.6 * _period) {
    if (interval > 4.0 * _period && !_gap) {
      _gap = true;
      _count = 0;
      _halfPending = false;
      return;
    }
    _gap = false;
    _period = interval;
    _halfPending = false;
    bit(0, from, at);
    return;
  }
  _gap = false;

  if (interval > 0.75 * _period) {
    // A whole cell: 0. A half waiting for its pair was really the second half
    // of a 1 heard from its middle -- the phase is right from here.
    _halfPending = false;
    _period = 0.75 * _period + 0.25 * interval;
    bit(0, from, at);
  } else if (_halfPending) {
    _halfPending = false;
    _period = 0.75 * _period + 0.25 * (at - _halfStart);
    bit(1, _halfStart, at);
  } else {
    _halfPending = true;
    _halfStart = from;
  }
}

void PhLtcDecoder::bit(int value, double start, double end) {
  // A period followed to a multiple of the true one reads one value for ever:
  // twice too long, every pair of cells is a 1; half too short, every half is
  // a 0. The sync word has both, so a long run of either says so.
  if (value == _lastBit) {
    if (++_sameRun > 100) {
      _period *= value == 1 ? 0.5 : 2.0;
      _sameRun = 0;
      _count = 0;
    }
  } else {
    _sameRun = 0;
  }
  _lastBit = value;

  std::move(_bits.begin() + 1, _bits.end(), _bits.begin());
  std::move(_starts.begin() + 1, _starts.end(), _starts.begin());
  _bits.back() = static_cast<uint8_t>(value);
  _starts.back() = start;
  _count = std::min(_count + 1, 80);
  if (_count < 80)
    return;

  if (std::equal(_bits.begin() + 64, _bits.end(), kSync)) {
    frameEnded(false, end);
    return;
  }
  bool reversed = true;
  for (int i = 0; i < 16 && reversed; ++i)
    reversed = _bits[i] == kSync[15 - i];
  if (reversed)
    frameEnded(true, end);
}

void PhLtcDecoder::frameEnded(bool reverse, double end) {
  uint64_t data = 0;
  for (int i = 0; i < 64; ++i) {
    const int value = reverse ? _bits[79 - i] : _bits[i];
    data |= static_cast<uint64_t>(value) << i;
  }
  const double length = end - _starts[0];

  PhTimecode tc;
  bool colorFrame = false, clockFlag = false;
  if (!phLtcUnpack(data, tc, PhFrameRate::Fps_30, &colorFrame, &clockFlag) ||
      tc.frames() > 29) {
    ++_rejected;
    return;
  }

  // What the labels count to: the last label before a second rolls over.
  const int label = tc.frames();
  if (_lastSecond >= 0 && tc.seconds() != _lastSecond && _lastFrameLabel >= 0) {
    const int last = reverse ? label : _lastFrameLabel;
    const int first = reverse ? _lastFrameLabel : label;
    if (first == 0 && (last == 23 || last == 24 || last == 29))
      _nominal = last + 1;
  }
  _lastSecond = tc.seconds();
  _lastFrameLabel = label;
  _maxFrame = std::max(_maxFrame, label);

  int nominal = _nominal;
  if (tc.dropFrame()) {
    nominal = 30;
  } else if (nominal == 0) {
    // Until a second has rolled over: what the labels have reached, else the
    // standard rate nearest the speed heard.
    const double fps = length > 0.0 ? _sampleRate / length : 30.0;
    nominal = fps < 24.5 ? 24 : fps < 27.5 ? 25 : 30;
    if (_maxFrame >= 25)
      nominal = 30;
    else if (_maxFrame >= 24)
      nominal = std::max(nominal, 25);
  }
  tc.setRate(phGuessTimecodeRate(nominal, tc.dropFrame(), false));

  PhLtcFrame frame;
  frame.timecode = tc;
  frame.reverse = reverse;
  frame.colorFrame = colorFrame;
  frame.clockFlag = clockFlag;
  frame.startSample = reverse ? end : _starts[0];
  frame.lengthSamples = length;
  const int at = (_head + _size) % kQueue;
  _queue[at] = frame;
  if (_size < kQueue)
    ++_size;
  else
    _head = (_head + 1) % kQueue; // nobody is reading: the oldest goes
}

bool PhLtcDecoder::next(PhLtcFrame &frame) {
  if (_size == 0)
    return false;
  frame = _queue[_head];
  _head = (_head + 1) % kQueue;
  --_size;
  return true;
}

int PhLtcDecoder::nominalFps() const { return _nominal; }

// ── Encoder ────────────────────────────────────────────────────────────────

PhLtcEncoder::PhLtcEncoder(double sampleRate) : _sampleRate(sampleRate) {
  setRiseTime(40e-6);
}

void PhLtcEncoder::setRate(PhFrameRate rate, bool dropFrame, float customFps) {
  if (_rate == rate && _dropFrame == dropFrame && _customFps == customFps)
    return;
  _rate = rate;
  _dropFrame = dropFrame;
  _customFps = customFps;
  for (auto &c : _cells)
    c.frame = INT64_MIN;
}

void PhLtcEncoder::setRiseTime(double seconds) {
  _edgeWidth = std::max(0.0, seconds / kRiseOfWidth * _sampleRate);
}

double PhLtcEncoder::samplesPerFrame() const {
  const PhFrameRatio r = phFrameRateToRatio(_rate, _customFps);
  return r.numerator > 0 ? _sampleRate * r.denominator / r.numerator : 0.0;
}

const PhLtcEncoder::Cells &PhLtcEncoder::cellsOf(int64_t frame) {
  for (const auto &c : _cells)
    if (c.frame == frame)
      return c;
  Cells &c = _cells[_nextCells];
  _nextCells = (_nextCells + 1) % static_cast<int>(_cells.size());
  PhTimecode tc =
      PhTimecode::fromFrameNumber(frame, _rate, _dropFrame, _customFps);
  tc.setUserBits(_userBits);
  const uint64_t data = phLtcPack(tc);
  int8_t level = -1; // what the frame before ended on
  for (int i = 0; i < 80; ++i) {
    const int value = i < 64 ? static_cast<int>((data >> i) & 1) : kSync[i - 64];
    level = static_cast<int8_t>(-level);
    c.level[2 * i] = level;
    if (value)
      level = static_cast<int8_t>(-level);
    c.level[2 * i + 1] = level;
  }
  c.frame = frame;
  return c;
}

void PhLtcEncoder::render(float *out, int count, double position, double step,
                          int stride) {
  const double halfSamples =
      step != 0.0 ? 1.0 / (std::abs(step) * 160.0) : 0.0;
  const double w = _edgeWidth;
  auto edge = [w](double x) { // 0 .. 1 across [-w/2, w/2]
    return 0.5 + 0.5 * std::sin(std::numbers::pi * std::clamp(x / w, -0.5, 0.5));
  };
  for (int i = 0; i < count; ++i) {
    const double p = position + static_cast<double>(i) * step;
    const double whole = std::floor(p);
    const Cells &cells = cellsOf(static_cast<int64_t>(whole));
    const double cell = (p - whole) * 160.0;
    const int k = std::clamp(static_cast<int>(cell), 0, 159);
    const double cur = cells.level[k];
    double v = cur;
    if (w > 0.0 && halfSamples > 0.0) {
      const double prev = k > 0 ? cells.level[k - 1] : -1.0;
      const double next = k < 159 ? cells.level[k + 1] : 1.0;
      const double sincePrev = (cell - k) * halfSamples;
      const double toNext = (k + 1 - cell) * halfSamples;
      if (sincePrev < w * 0.5 && prev != cur)
        v = prev + (cur - prev) * edge(sincePrev);
      else if (toNext < w * 0.5 && next != cur)
        v = cur + (next - cur) * edge(-toNext);
    }
    out[static_cast<size_t>(i) * stride] = static_cast<float>(v) * _level;
  }
}

// ── Source ─────────────────────────────────────────────────────────────────

PhLtcSource::PhLtcSource(double sampleRate, const PhAudioServer *clock)
    : _clock(clock), _sampleRate(sampleRate), _encoder(sampleRate) {}

void PhLtcSource::store(const Anchor &anchor) {
  std::lock_guard lock(_mutex);
  _anchor = anchor;
}

void PhLtcSource::setRate(PhFrameRate rate, bool dropFrame, float customFps) {
  std::lock_guard lock(_mutex);
  _anchor.rate = rate;
  _anchor.dropFrame = dropFrame;
  _anchor.customFps = customFps;
}

void PhLtcSource::setLevel(float level) {
  std::lock_guard lock(_mutex);
  _anchor.level = level;
}

void PhLtcSource::setUserBits(uint32_t bits) {
  std::lock_guard lock(_mutex);
  _anchor.userBits = bits;
}

void PhLtcSource::follow(int64_t mixFrame, double position, double speed,
                         bool running) {
  std::lock_guard lock(_mutex);
  _anchor.mixFrame = mixFrame;
  _anchor.position = position;
  _anchor.speed = speed;
  _anchor.running = running;
}

double PhLtcSource::positionAt(int64_t mixFrame) const {
  std::lock_guard lock(_mutex);
  if (!_anchor.running)
    return _anchor.position;
  const PhFrameRatio r =
      phFrameRateToRatio(_anchor.rate, _anchor.customFps);
  const double perSample =
      r.denominator > 0 ? static_cast<double>(r.numerator) / r.denominator /
                              _sampleRate
                        : 0.0;
  return _anchor.position + static_cast<double>(mixFrame - _anchor.mixFrame) *
                                _anchor.speed * perSample;
}

bool PhLtcSource::running() const {
  std::lock_guard lock(_mutex);
  return _anchor.running;
}

int PhLtcSource::read(float *out, int frames, int channels) {
  if (_mutex.try_lock()) {
    _seen = _anchor;
    _mutex.unlock();
  }
  const int64_t now = _clock ? _clock->mixFrame() : _counted;
  _counted += frames;
  if (!_seen.running || _seen.speed == 0.0) {
    std::fill_n(out, static_cast<size_t>(frames) * channels, 0.0f);
    return frames;
  }
  _encoder.setRate(_seen.rate, _seen.dropFrame, _seen.customFps);
  _encoder.setLevel(_seen.level);
  _encoder.setUserBits(_seen.userBits);
  const double perFrame = _encoder.samplesPerFrame();
  const double step = perFrame > 0.0 ? _seen.speed / perFrame : 0.0;
  double position =
      _seen.position + static_cast<double>(now - _seen.mixFrame) * step;
  for (int done = 0; done < frames;) {
    const int n = std::min(frames - done, static_cast<int>(_mono.size()));
    _encoder.render(_mono.data(), n, position, step);
    phMapAudioChannels(_mono.data(), 1,
                       out + static_cast<size_t>(done) * channels, channels,
                       n);
    position += step * n;
    done += n;
  }
  return frames;
}

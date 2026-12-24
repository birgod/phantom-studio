#include "audio/dsp/PhAudioTuner.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <span>

namespace {

constexpr double kClear = 0.8;     // how like itself it has to be
constexpr float kQuiet = 0.0015f;  // -56 dB
constexpr double kFurthest = 12.0; // semitones
// How much a round may differ from the one that was heard.
constexpr double kStray = 0.125;
// What a piece needs to have come in after the frame it is laid on, in the
// longest rounds: half a round off, the next two marks, and the stray.
constexpr double kAhead = 3.5;
// It stays on a key until another is this much nearer, in semitones.
constexpr double kStick = 0.2;

double longestRound(int sampleRate, double lowest) {
  return sampleRate / lowest * (1.0 + kStray) + 1.0;
}

// Between the samples, the first two of four before the place.
float between(float a, float b, float c, float d, float x) {
  const float first = 0.5f * (c - a);
  const float second = a - 2.5f * b + 2.0f * c - 0.5f * d;
  const float third = 0.5f * (d - a) + 1.5f * (b - c);
  return ((third * x + second) * x + first) * x + b;
}

} // namespace

int PhAudioTuner::latencyFor(int sampleRate, double lowest) {
  return static_cast<int>(
             std::ceil(longestRound(sampleRate, lowest) * kAhead)) +
         8;
}

void PhAudioTuner::prepare(int channels, int sampleRate, double lowest,
                           double highest) {
  _channels = std::max(channels, 0);
  _sampleRate = std::max(sampleRate, 1);
  _lowest = lowest;
  _highest = std::max(highest, lowest * 1.5);
  _latency = latencyFor(_sampleRate, _lowest);
  // Often enough for what is heard of a piece to be there when it is laid.
  _hop = std::max(static_cast<int>(std::min(_sampleRate / 200.0,
                                            _sampleRate / _lowest * 0.4)),
                  16);
  _widest = longestRound(_sampleRate, _lowest);
  _plain = std::min(std::floor(_sampleRate / 200.0),
                    std::floor(_sampleRate / _lowest));
  // A high rate says no more about the note.
  _stride = std::max(1, _sampleRate / 44100);
  _heard.assign(PhAudioPitch::framesFor(_lowest, _sampleRate / _stride), 0.0f);

  const size_t room = std::bit_ceil(
      static_cast<size_t>(_latency + _hop + static_cast<int>(_widest * 5.0) +
                          static_cast<int>(_heard.size()) * _stride));
  _mask = room - 1;
  _came.assign(static_cast<size_t>(_channels), std::vector<float>(room));
  _laid = _came;
  _together.assign(room, 0.0f);
  _weight.assign(room, 0.0f);
  const double shortest =
      std::min(_plain, _sampleRate / _highest) * (1.0 - 2.0 * kStray);
  _marks.assign(
      static_cast<size_t>(static_cast<double>(room) / std::max(shortest, 2.0)) +
          8,
      {});
  // What it needs to hear with is there before it plays.
  _pitch.find(_heard, _sampleRate / _stride, _lowest, _highest);
  reset();
}

void PhAudioTuner::reset() {
  for (auto *rings : {&_came, &_laid})
    for (std::vector<float> &ring : *rings)
      std::ranges::fill(ring, 0.0f);
  std::ranges::fill(_together, 0.0f);
  std::ranges::fill(_weight, 0.0f);
  _written = 0;
  _untilHop = _hop;
  _noteCount = 0;
  _round = 0.0;
  _correction = 0.0;
  _history.fill({});
  _hops = 0;
  _target = -1;
  _first = 0;
  _count = 2;
  mark(0) = {-_plain};
  mark(1) = {0.0};
  _next = 0.0;
}

void PhAudioTuner::takeOver(PhAudioTuner &previous) {
  if (_channels == previous._channels && _sampleRate == previous._sampleRate &&
      _lowest == previous._lowest && _highest == previous._highest)
    std::swap(*this, previous);
}

int PhAudioTuner::targetFor(double note, const Settings &settings) const {
  const bool isHeld = settings.held.any();
  const auto may = [&](int key) {
    return key >= 0 && key < 128 &&
           (isHeld ? settings.held[static_cast<size_t>(key)]
                   : (settings.keys >> (key % 12) & 1) != 0);
  };
  const int here = static_cast<int>(std::lround(note));
  int best = -1;
  for (int off = 0; off < 128 && best < 0; ++off) {
    const bool below = may(here - off), above = may(here + off);
    if (below && above)
      best = std::abs(note - (here - off)) <= std::abs(note - (here + off))
                 ? here - off
                 : here + off;
    else if (below || above)
      best = below ? here - off : here + off;
  }
  if (best >= 0 && _target >= 0 && may(_target) &&
      std::abs(note - _target) < std::abs(note - best) + kStick)
    return _target;
  return best;
}

void PhAudioTuner::listen(const Settings &settings) {
  Heard &heard = _history[static_cast<size_t>(++_hops) % _history.size()];
  heard = {};
  const auto count = static_cast<int64_t>(_heard.size());
  float power = 0.0f;
  for (int64_t i = 0; i < count; ++i) {
    float sum = 0.0f;
    const int64_t at = _written - (count - i) * _stride;
    for (int k = 0; k < _stride; ++k)
      sum += _together[slot(at + k)];
    sum /= static_cast<float>(_stride);
    _heard[static_cast<size_t>(i)] = sum;
    power += sum * sum;
  }
  PhAudioPitch::Found found;
  if (power > kQuiet * kQuiet * static_cast<float>(count))
    found = _pitch.find(_heard, _sampleRate / _stride, _lowest, _highest);
  if (!(found.frequency > 0.0) || found.clarity < kClear) {
    _noteCount = 0;
    _round = 0.0;
    _target = -1;
    return;
  }
  // The middle one of three: one that was misheard is not sung.
  _notes[2] = _notes[1];
  _notes[1] = _notes[0];
  _notes[0] = 12.0 * std::log2(found.frequency / settings.concert) + 69.0;
  if (++_noteCount < 2)
    return;
  const bool isNew = _round == 0.0;
  const double note =
      _noteCount == 2
          ? _notes[0]
          : std::max(std::min(_notes[0], _notes[1]),
                     std::min(std::max(_notes[0], _notes[1]), _notes[2]));
  _noteCount = std::min(_noteCount, 3);
  _round = _sampleRate / (settings.concert * std::exp2((note - 69.0) / 12.0));
  _target = targetFor(note, settings);
  const double wanted =
      _target < 0 ? 0.0
                  : std::clamp((_target - note) * double(settings.amount),
                               -kFurthest, kFurthest);
  if (isNew)
    _correction = 0.0;
  _correction += (wanted - _correction) *
                 (settings.seconds > 0.0
                      ? 1.0 - std::exp(-_hop / (settings.seconds * _sampleRate))
                      : 1.0);
  heard = {_correction, true};
}

// By what a piece is to be moved, from what was heard of it before and after.
double PhAudioTuner::correctionAt(double frame) const {
  // What is compared is the first round and a half of the two that are listened
  // to, about, and the middle one of three is one listening late.
  const double middle = _sampleRate / _lowest * 1.5 - _round * 0.5;
  const double hop = (frame + middle) / _hop + 1.0;
  const auto first = static_cast<int64_t>(std::floor(hop));
  const auto at = [&](int64_t index) {
    const int64_t oldest =
        std::max<int64_t>(0, _hops + 1 - static_cast<int64_t>(_history.size()));
    return _history[static_cast<size_t>(std::clamp(index, oldest, _hops)) %
                    _history.size()];
  };
  const Heard before = at(first), after = at(first + 1);
  if (before.isVoiced && after.isVoiced)
    return std::lerp(before.correction, after.correction,
                     hop - static_cast<double>(first));
  // A note that begins or ends is moved as what there is of it.
  if (before.isVoiced || after.isVoiced)
    return before.isVoiced ? before.correction : after.correction;
  return at(_hops).correction;
}

// How far it is from a mark to the next: where the sound is most like it was.
double PhAudioTuner::nextRound(const Mark &from) const {
  const auto here = static_cast<int64_t>(std::llround(from.at));
  const auto length = static_cast<int64_t>(_round);
  const auto middle = static_cast<int64_t>(std::llround(_round));
  const auto aside = std::max<int64_t>(1, static_cast<int64_t>(_round * 0.1));
  const auto likeness = [&](int64_t round) {
    float product = 0.0f, power = 1e-12f;
    for (int64_t i = -length / 2; i < length - length / 2; ++i) {
      const float now = _together[slot(here + i)];
      const float then = _together[slot(here + round + i)];
      product += now * then;
      power += then * then;
    }
    return product / std::sqrt(power);
  };
  float best = likeness(middle);
  int64_t round = middle;
  for (int64_t off = 1; off <= aside; ++off)
    for (const int64_t at : {middle - off, middle + off})
      if (const float found = likeness(at); found > best) {
        best = found;
        round = at;
      }
  const double before = likeness(round - 1), after = likeness(round + 1);
  const double bend = before - 2.0 * best + after;
  return static_cast<double>(round) +
         (bend < 0.0 ? std::clamp(0.5 * (before - after) / bend, -0.5, 0.5)
                     : 0.0);
}

// How far from `at` the push of its round is: where most of the sound is. A
// piece has it in the middle, or it would be cut in two. `strength` is how much
// of a push there is, from 0 to 1.
double PhAudioTuner::pushIn(double at, double round, double &strength) const {
  const auto here = static_cast<int64_t>(std::llround(at));
  const auto length = static_cast<int64_t>(round);
  const double turn = 2.0 * std::numbers::pi / static_cast<double>(length);
  double along = 0.0, across = 0.0, all = 1e-12;
  for (int64_t i = 0; i < length; ++i) {
    const int64_t off = i - length / 2;
    const double x = _together[slot(here + off)];
    along += x * x * std::cos(turn * static_cast<double>(off));
    across += x * x * std::sin(turn * static_cast<double>(off));
    all += x * x;
  }
  strength = std::hypot(along, across) / all;
  return std::atan2(across, along) / turn;
}

void PhAudioTuner::findMarks() {
  while (_count < _marks.size()) {
    const Mark last = mark(_count - 1);
    const bool isVoiced = _round > 0.0;
    const double round = isVoiced ? _round : _plain;
    if (last.at + round * (1.5 + kStray) + 6.0 > static_cast<double>(_written))
      return;
    Mark next;
    next.isVoiced = isVoiced;
    double strength = 0.0;
    if (isVoiced && last.isVoiced) {
      next.at = last.at + nextRound(last);
      // Kept there by a little each time, as the sound changes.
      const double aside = pushIn(next.at, round, strength);
      next.at +=
          std::clamp(aside * strength * 0.2, -round * 0.02, round * 0.02);
    } else {
      next.at = last.at + round;
      if (isVoiced) {
        const double aside = pushIn(next.at, round, strength);
        if (strength > 0.05)
          next.at += aside > round * 0.1 ? aside - round : aside;
        next.at = std::max(next.at, last.at + round * 0.1);
      }
    }
    mark(_count++) = next;
  }
}

void PhAudioTuner::lay(int64_t from, int64_t until) {
  while (_next - _widest <= static_cast<double>(until)) {
    // The piece that is nearest to where one is wanted; it takes those on both
    // sides of it to know.
    while (_count > 2 &&
           std::abs(mark(2).at - _next) <= std::abs(mark(1).at - _next)) {
      _first = (_first + 1) % _marks.size();
      --_count;
    }
    if (_count < 3)
      return;
    const Mark &piece = mark(1);
    const double correction = piece.isVoiced ? correctionAt(piece.at) : 0.0;
    // Not onto what has been heard already.
    const auto earliest =
        std::max(from, static_cast<int64_t>(std::ceil(_next - _widest)));
    // Untouched it is, to the sample. What has no note goes back to when it
    // was, which nobody hears in it.
    if (!piece.isVoiced)
      _next = piece.at;
    else if (correction == 0.0)
      _next = piece.at + std::round(_next - piece.at);
    const double left = piece.at - mark(0).at, right = mark(2).at - piece.at;
    const double off = piece.at - _next;
    const double whole = std::floor(off);
    const auto shift = static_cast<int64_t>(whole);
    const auto part = static_cast<float>(off - whole);
    const auto begin =
        std::max(earliest, static_cast<int64_t>(std::ceil(_next - left)));
    const auto end = static_cast<int64_t>(std::floor(_next + right));
    for (int64_t t = begin; t <= end; ++t) {
      const double away = static_cast<double>(t) - _next;
      const auto window =
          static_cast<float>(0.5 + 0.5 * std::cos(std::numbers::pi * away /
                                                  (away < 0.0 ? left : right)));
      const size_t to = slot(t);
      _weight[to] += window;
      for (size_t c = 0; c < _came.size(); ++c) {
        const std::vector<float> &came = _came[c];
        const int64_t at = t + shift;
        _laid[c][to] +=
            window * (part == 0.0f ? came[slot(at)]
                                   : between(came[slot(at - 1)], came[slot(at)],
                                             came[slot(at + 1)],
                                             came[slot(at + 2)], part));
      }
    }
    _next += right / std::exp2(correction / 12.0);
  }
}

void PhAudioTuner::process(const float *const *in, float *const *out,
                           int frames, const Settings &settings) {
  for (int done = 0; done < frames;) {
    const int count = std::min(frames - done, _untilHop);
    for (int i = 0; i < count; ++i) {
      const size_t to = slot(_written + i);
      float sum = 0.0f;
      for (int c = 0; c < _channels; ++c) {
        const float x = in[c] ? in[c][done + i] : 0.0f;
        const float sample = std::isfinite(x) ? x : 0.0f;
        _came[static_cast<size_t>(c)][to] = sample;
        sum += sample;
      }
      _together[to] = sum;
    }
    _written += count;
    _untilHop -= count;
    findMarks();
    const int64_t begin = _written - count - _latency;
    lay(begin, begin + count);
    for (int i = 0; i < count; ++i) {
      const size_t from = slot(begin + i);
      // Closer together there is more of it; further apart there is less, as
      // there is between the pushes of a low voice.
      const float share = 1.0f / std::max(_weight[from], 1.0f);
      _weight[from] = 0.0f;
      for (int c = 0; c < _channels; ++c) {
        float &laid = _laid[static_cast<size_t>(c)][from];
        out[c][done + i] = laid * share;
        laid = 0.0f;
      }
    }
    done += count;
    // After all else, so that it is the same however long the blocks are.
    if (_untilHop == 0) {
      listen(settings);
      _untilHop = _hop;
    }
  }
}

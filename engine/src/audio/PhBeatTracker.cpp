#include "audio/PhBeatTracker.hpp"

#include "audio/PhAudioRise.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

namespace {

// ── What is heard ────────────────────────────────────────────────────────────

constexpr double kUsually = 1.0; // seconds, that what is usual is of
constexpr double kStrongest = 4.0;
constexpr double kFaintest = 0.02; // a rise that is one at all
// A sound begins this much before what shows it, in steps: it has to come into
// the window first.
constexpr double kLate = 0.8;

// ── How likely what is ───────────────────────────────────────────────────────

// How much more likely a beat gets with the strongest rise, as a power of e,
// and what a rise has to be for that at all. Half way between two beats there
// is often a sound as well, and a little less often one elsewhere.
constexpr double kTelling = 3.0;
constexpr double kEnough = 0.15;
constexpr double kHalfWay = 0.2;
// How much less a rise says where somebody said that it is the offbeat.
constexpr double kOffbeat = 0.6;
// The part of a beat that one may begin in and still be on it.
constexpr double kOnIt = 1.0 / 14.0;
// How little the tempo changes from a beat to the next.
constexpr double kSteady = 100.0;
// There is always this chance that it is something else altogether, or a new
// song would have to make up for all of the last one first.
constexpr double kElse = 1e-5;

// ── What is told of it ───────────────────────────────────────────────────────

constexpr int kLook = 8;            // steps from one look at it to the next
constexpr double kAlike = 0.04;     // tempos so close are one
constexpr double kSettles = 0.7;    // seconds
constexpr double kFound = 0.85;     // from this confidence on it has one,
constexpr double kLost = 0.5;       // and below this no longer
constexpr double kElsewhere = 0.12; // of a beat: it is not the same one
constexpr double kFaster = 0.06;
constexpr int kInsists = 3; // beats elsewhere, and it goes there

// How exact a beat is known, and how far the next may be from where it is due.
constexpr double kHeardWithin = 0.010; // seconds
constexpr double kReach = 0.045;
constexpr double kPlaysWithin = 0.001;
constexpr double kDrifts = 0.006; // of the tempo

// One tempo: how likely each place in its beat is, a step of the sound each. It
// goes round, for a step not to move them all.
struct Speed {
  std::vector<double> places;
  size_t begin = 0;

  size_t size() const { return places.size(); }
  double &at(size_t place) { return places[(begin + place) % size()]; }
  // Everything a step on. What was at the end is at the beginning again.
  void pass() { begin = (begin + size() - 1) % size(); }
};

double inBeats(double turn) { return turn - std::round(turn); }

} // namespace

struct PhBeatTracker::Impl {
  double slowest = 75.0;
  double fastest = 150.0;

  PhAudioRise rise;
  int sampleRate = 0;
  int64_t frames = 0;
  double step = 0.005; // seconds
  int64_t steps = 0;
  std::array<double, 512> rises{}; // the last
  double usual = 0.0;
  double strongest = 0.0;

  std::vector<Speed> speeds;
  std::vector<double> changes; // from each speed to each, one after the other
  std::vector<double> ends;

  double confidence = 0.0;
  bool found = false;
  // The last beat, which it was, and what there is to the next.
  int64_t beat = 0;
  double moment = 0.0;
  double period = 0.5;
  // How far off they may be, squared, and together (Kalman's filter).
  double momentOff = 0.0;
  double periodOff = 0.0;
  double bothOff = 0.0;
  int elsewhere = 0;   // beats in a row that were
  bool tapped = false; // it is where somebody said

  double now() const { return static_cast<double>(steps) * step; }

  void begin(int rate) {
    sampleRate = rate;
    frames = 0;
    steps = 0;
    rise.reset();
    rises.fill(0.0);
    usual = 0.0;
    strongest = 0.0;
    confidence = 0.0;
    found = false;
    tapped = false;
    beat = 0;
    if (rate <= 0)
      return;
    step = static_cast<double>(PhAudioRise::step(rate)) / rate;

    const auto stepsAt = [&](double tempo) {
      return std::max(4, static_cast<int>(std::lround(60.0 / tempo / step)));
    };
    const int shortest = stepsAt(fastest);
    const int longest = std::max(shortest, stepsAt(slowest));
    speeds.clear();
    for (int size = shortest; size <= longest; ++size)
      speeds.push_back({std::vector<double>(static_cast<size_t>(size), 1.0)});
    const size_t count = speeds.size();
    changes.assign(count * count, 0.0);
    for (size_t from = 0; from < count; ++from) {
      const std::span row(&changes[from * count], count);
      double sum = 0.0;
      for (size_t to = 0; to < count; ++to) {
        const double ratio = static_cast<double>(speeds[to].size()) /
                             static_cast<double>(speeds[from].size());
        sum += row[to] = std::exp(-kSteady * std::abs(ratio - 1.0));
      }
      for (double &chance : row)
        chance /= sum;
    }
    ends.assign(count, 0.0);
    share();
  }

  // Together they are 1.
  void share() {
    double sum = 0.0;
    size_t count = 0;
    for (const Speed &speed : speeds) {
      for (const double chance : speed.places)
        sum += chance;
      count += speed.size();
    }
    const double each = kElse / static_cast<double>(count);
    for (Speed &speed : speeds)
      for (double &chance : speed.places)
        chance = chance / sum + each;
  }

  void hear(double risen) {
    rises[static_cast<size_t>(steps) % rises.size()] = risen;
    ++steps;
    usual += (risen - usual) * std::max(1.0 - std::exp(-step / kUsually),
                                        1.0 / static_cast<double>(steps));
    strongest =
        std::max({strongest * std::exp(-step / kStrongest), risen, kFaintest});
    const double strength =
        std::clamp((risen - usual) / std::max(strongest - usual, 0.01), 0.0,
                   1.0) -
        kEnough;

    // A beat that ends goes on into one of about the same length.
    for (size_t i = 0; i < speeds.size(); ++i) {
      speeds[i].pass();
      ends[i] = std::exchange(speeds[i].at(0), 0.0);
    }
    for (size_t from = 0; from < speeds.size(); ++from)
      for (size_t to = 0; to < speeds.size(); ++to)
        speeds[to].at(0) += ends[from] * changes[from * speeds.size() + to];

    const bool offbeat =
        found && tapped && std::abs(inBeats((now() - moment) / period)) > 0.3;
    const double onBeat =
        std::exp(kTelling * (strength - (offbeat ? kOffbeat : 0.0)));
    const double halfWay = std::exp(kTelling * kHalfWay * strength);
    for (Speed &speed : speeds) {
      const auto wide = static_cast<size_t>(std::max<long>(
          1, std::lround(static_cast<double>(speed.size()) * kOnIt)));
      for (size_t place = 0; place < wide; ++place) {
        speed.at(place) *= onBeat;
        speed.at(speed.size() / 2 + place) *= halfWay;
      }
    }
    if (steps % kLook == 0)
      look();
  }

  // The likeliest of them, and how far into its beat that is.
  struct Guess {
    double period = 0.5;
    double phase = 0.0;
    double chance = 0.0;
  };
  Guess likeliest() {
    std::vector<double> chances;
    for (const Speed &speed : speeds) {
      double sum = 0.0;
      for (const double chance : speed.places)
        sum += chance;
      chances.push_back(sum);
    }
    size_t best = 0;
    double most = -1.0;
    for (size_t i = 0; i < chances.size(); ++i) {
      const double sum = chances[i] + (i > 0 ? chances[i - 1] : 0.0) +
                         (i + 1 < chances.size() ? chances[i + 1] : 0.0);
      if (sum > most) {
        most = sum;
        best = i;
      }
    }

    const auto usually = static_cast<double>(speeds[best].size());
    std::complex<double> turn = 0.0;
    double length = 0.0;
    double all = 0.0;
    for (size_t i = 0; i < speeds.size(); ++i) {
      const auto size = static_cast<double>(speeds[i].size());
      if (std::abs(size / usually - 1.0) > kAlike)
        continue;
      for (size_t place = 0; place < speeds[i].size(); ++place)
        turn += std::polar(speeds[i].at(place),
                           2.0 * std::numbers::pi *
                               (static_cast<double>(place) + 0.5) / size);
      length += chances[i] * size;
      all += chances[i];
    }
    const double phase = std::arg(turn) / (2.0 * std::numbers::pi);
    return {length / all * step, phase - std::floor(phase), std::abs(turn)};
  }

  // It is there, as far as can be told yet.
  void goTo(double when, double lasting) {
    moment = when;
    period = lasting;
    momentOff = 0.02 * 0.02;
    periodOff = 0.015 * 0.015 * lasting * lasting;
    bothOff = 0.0;
    elsewhere = 0;
  }

  void look() {
    share();
    const Guess guess = likeliest();
    confidence += (guess.chance - confidence) *
                  (1.0 - std::exp(-kLook * step / kSettles));
    const double last = now() - guess.phase * guess.period;
    if (!found) {
      if (confidence > kFound) {
        found = true;
        ++beat;
        goTo(last, guess.period);
      }
      return;
    }
    if (confidence < kLost) {
      found = false;
      tapped = false;
      return;
    }
    // The next one is looked at once all of it has been heard.
    if (now() < moment + 1.2 * period)
      return;
    ++beat;
    moment += period;
    momentOff += 2.0 * bothOff + periodOff + kPlaysWithin * kPlaysWithin;
    bothOff += periodOff;
    periodOff += kDrifts * kDrifts * period * period;

    const double off = inBeats((last - moment) / guess.period);
    if (std::abs(off) > kElsewhere ||
        std::abs(guess.period / period - 1.0) > kFaster) {
      if (++elsewhere < kInsists)
        return;
      tapped = false;
      goTo(moment + off * guess.period, guess.period);
      return;
    }
    elsewhere = 0;
    correct();
  }

  // By where around the beat the sound rose.
  void correct() {
    const int64_t middle = std::llround(moment / step);
    const int64_t reach = std::llround(kReach / step);
    double sum = 0.0;
    double when = 0.0;
    for (int64_t at = std::max<int64_t>(0, middle - reach);
         at <= std::min(middle + reach, steps - 1); ++at) {
      const double more =
          std::max(0.0, rises[static_cast<size_t>(at) % rises.size()] - usual);
      sum += more * more;
      when += more * more * (static_cast<double>(at) + 0.5) * step;
    }
    const double least = 0.25 * (strongest - usual);
    if (sum <= least * least)
      return;
    const double off = when / sum - moment;
    const double unsure = momentOff + kHeardWithin * kHeardWithin;
    const double toMoment = momentOff / unsure;
    const double toPeriod = bothOff / unsure;
    moment += toMoment * off;
    period += toPeriod * off;
    periodOff -= toPeriod * bothOff;
    momentOff -= toMoment * momentOff;
    bothOff -= toMoment * bothOff;
  }

  void tap(double seconds) {
    if (speeds.empty() || !std::isfinite(seconds))
      return;
    constexpr double kWithin = 0.08;   // of a beat
    constexpr double kMistaken = 1e-9; // it may be, too
    const double ago = now() - (seconds + kLate * step);
    for (Speed &speed : speeds) {
      const double lasting = static_cast<double>(speed.size()) * step;
      for (size_t place = 0; place < speed.size(); ++place) {
        const double since = (static_cast<double>(place) + 0.5) * step;
        const double off = inBeats((since - ago) / lasting) / kWithin;
        speed.at(place) *= std::exp(-0.5 * off * off) + kMistaken;
      }
    }
    share();
    if (!found)
      return;
    // It goes there at once.
    const Guess guess = likeliest();
    const double last = now() - guess.phase * guess.period;
    const double off = inBeats((last - moment) / guess.period);
    if (std::abs(off) > kElsewhere)
      goTo(moment + off * guess.period, guess.period);
    tapped = true;
  }
};

PhBeatTracker::PhBeatTracker() : _impl(std::make_unique<Impl>()) {}
PhBeatTracker::~PhBeatTracker() = default;

void PhBeatTracker::setRange(double slowest, double fastest) {
  if (!std::isfinite(slowest) || !std::isfinite(fastest))
    return;
  slowest = std::clamp(slowest, kSlowest, kFastest);
  fastest = std::clamp(fastest, slowest, kFastest);
  if (_impl->slowest == slowest && _impl->fastest == fastest)
    return;
  _impl->slowest = slowest;
  _impl->fastest = fastest;
  reset();
}

void PhBeatTracker::reset() { _impl->begin(0); }

void PhBeatTracker::listen(std::span<const float> mono, int sampleRate) {
  if (sampleRate <= 0)
    return;
  if (_impl->sampleRate != sampleRate)
    _impl->begin(sampleRate);
  _impl->rise.listen(mono, sampleRate,
                     [&](double risen) { _impl->hear(risen); });
  _impl->frames += static_cast<int64_t>(mono.size());
}

void PhBeatTracker::tap(double seconds) { _impl->tap(seconds); }

double PhBeatTracker::seconds() const {
  return _impl->sampleRate > 0
             ? static_cast<double>(_impl->frames) / _impl->sampleRate
             : 0.0;
}
bool PhBeatTracker::found() const { return _impl->found; }
double PhBeatTracker::tempo() const { return 60.0 / _impl->period; }
double PhBeatTracker::confidence() const { return _impl->confidence; }

double PhBeatTracker::beatAt(double seconds) const {
  if (_impl->beat == 0)
    return 0.0;
  return static_cast<double>(_impl->beat) +
         (seconds + kLate * _impl->step - _impl->moment) / _impl->period;
}

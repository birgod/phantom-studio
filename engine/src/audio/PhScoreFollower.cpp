#include "audio/PhScoreFollower.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <limits>

namespace {

// What fits badly, against a note that is right, which is 1.
constexpr double kPassed = 0.5;      // a place nothing was played of
constexpr double kUnfinished = 0.25; // one some of the notes were left out of
// One somewhere else altogether: that many notes have to be right there, and
// wrong here, before it is believed.
constexpr double kElsewhere = 4.0;

// Of one place, in quarters: a chord somebody played is never quite together.
constexpr double kTogether = 0.05;
// And of one that is played, at any tempo, in seconds.
constexpr double kRolled = 0.08;
// The tempo is that of so much of the music, and of no less than this.
constexpr double kRemembered = 4.0;
constexpr double kLeast = 0.5;
// Gone past more than this, it is no longer the same phrase.
constexpr size_t kMostPassed = 4;

} // namespace

PhScoreFollower::PhScoreFollower() { setNotes({}, _firstTempo); }

void PhScoreFollower::setNotes(const std::vector<PhNoteClip::Note> &notes,
                               double tempo) {
  std::vector<PhNoteClip::Note> sorted = notes;
  std::ranges::stable_sort(sorted, {}, &PhNoteClip::Note::quarter);
  _places.assign(1, {});
  for (const PhNoteClip::Note &note : sorted) {
    if (_places.size() == 1 ||
        note.quarter - _places.back().quarter > kTogether)
      _places.push_back({note.quarter, {}});
    std::vector<int> &numbers = _places.back().numbers;
    if (numbers.size() < 64 &&
        std::ranges::find(numbers, note.number) == numbers.end())
      numbers.push_back(note.number);
  }
  _firstTempo = tempo > 0.0 && std::isfinite(tempo) ? tempo : 120.0;
  restart();
}

void PhScoreFollower::restart() {
  _fits.assign(_places.size(), {-kElsewhere, 0, 0.0});
  _fits.front().value = 0.0;
  _at = 0;
  _heard.clear();
  _tempo = _firstTempo;
}

// Whether a note is still of the chord that began at `since`: halfway to the
// next it is more likely that one's.
bool PhScoreFollower::isTogether(size_t place, double since,
                                 double seconds) const {
  if (place + 1 >= _places.size())
    return true;
  const double until =
      (_places[place + 1].quarter - _places[place].quarter) * 60.0 / _tempo;
  return seconds - since < std::max(kRolled, until * 0.5);
}

std::optional<double> PhScoreFollower::hear(int number, double seconds) {
  if (isEmpty())
    return std::nullopt;
  _before = _fits;
  // The best of those that come to a place from one before it.
  double along = -std::numeric_limits<double>::infinity();
  for (size_t i = 1; i < _places.size(); ++i) {
    const Fit &last = _before[i - 1];
    const auto had = static_cast<size_t>(std::popcount(last.played));
    along = std::max(
        along - kPassed,
        last.value - (had < _places[i - 1].numbers.size() ? kUnfinished : 0.0));
    const std::vector<int> &numbers = _places[i].numbers;
    const auto found = std::ranges::find(numbers, number);
    if (found == numbers.end())
      continue;
    const uint64_t bit = uint64_t{1} << std::distance(numbers.begin(), found);
    Fit &fit = _fits[i];
    const bool fills = fit.played != 0 && !(fit.played & bit) &&
                       isTogether(i, fit.since, seconds);
    const double stays = fit.value + (fills ? 1.0 : 0.0);
    const double comes = std::max(along, -kElsewhere) + 1.0;
    if (comes > stays)
      fit = {comes, bit, seconds};
    else if (fills)
      fit = {stays, fit.played | bit, fit.since};
  }

  // Of two as good, the one it is at, and then the nearer.
  const auto distance = [&](size_t i) { return i > _at ? i - _at : _at - i; };
  size_t best = _at;
  for (size_t i = 0; i < _fits.size(); ++i)
    if (_fits[i].value > _fits[best].value ||
        (_fits[i].value == _fits[best].value && distance(i) < distance(best)))
      best = i;
  const double most = _fits[best].value;
  for (Fit &fit : _fits)
    fit.value = std::max(fit.value - most, -kElsewhere);
  if (best == _at)
    return std::nullopt;
  const bool goesOn = _at > 0 && best > _at && best - _at <= kMostPassed;
  _at = best;
  keepTime(quarter(), seconds, goesOn);
  return quarter();
}

void PhScoreFollower::keepTime(double quarter, double seconds, bool goesOn) {
  if (!goesOn)
    _heard.clear();
  if (!_heard.empty()) {
    const double took = seconds - _heard.back().seconds;
    const double expected = (quarter - _heard.back().quarter) * 60.0 / _tempo;
    // Somebody who waited is not slower for it. Once they have kept a time at
    // all: the first two notes are how fast it is.
    if (took <= 0.0 || (_heard.size() > 1 && took > expected * 2.0))
      _heard.clear();
  }
  _heard.push_back({quarter, seconds});
  while (_heard.size() > 2 && _heard[1].quarter <= quarter - kRemembered)
    _heard.erase(_heard.begin());
  if (quarter - _heard.front().quarter < kLeast)
    return;

  // The line that is nearest to all of them.
  double q = 0.0;
  double s = 0.0;
  for (const Heard &one : _heard) {
    q += one.quarter;
    s += one.seconds;
  }
  q /= static_cast<double>(_heard.size());
  s /= static_cast<double>(_heard.size());
  double across = 0.0;
  double up = 0.0;
  for (const Heard &one : _heard) {
    across += (one.quarter - q) * (one.quarter - q);
    up += (one.quarter - q) * (one.seconds - s);
  }
  if (up > 0.0)
    _tempo = std::clamp(60.0 * across / up, _tempo * 0.5, _tempo * 2.0);
}

std::optional<double> PhScoreFollower::next() const {
  if (_at + 1 >= _places.size())
    return std::nullopt;
  return _places[_at + 1].quarter;
}

double PhScoreFollower::quarterAt(double seconds) const {
  if (_heard.empty())
    return quarter();
  return quarter() + (seconds - _heard.back().seconds) * _tempo / 60.0;
}

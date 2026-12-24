#include "audio/PhBeatWait.hpp"

#include "audio/PhMusicalClock.hpp"

namespace {
// By how much a line may have gone by, in a step that took long or as the
// tempo rose, and still be the one.
constexpr double kLate = 0.05;
} // namespace

void PhBeatWait::begin(const PhMusicalLength &every) {
  _every = every;
  _line.reset();
  _waiting = true;
}

std::optional<double> PhBeatWait::due(const PhMusicalClock &clock, double now,
                                      double reach, double ahead) {
  if (!_waiting)
    return std::nullopt;
  const auto choose = [&] { _line = clock.nextLine(_every, now + reach); };
  if (!_line) {
    choose();
  } else if (_moment <= now) {
    // It has been, wherever the music went on from there.
    _waiting = false;
    return _moment;
  } else if (const auto moment = clock.momentOf(*_line)) {
    // The music went on from elsewhere when it is past the line by now, or
    // has another before it.
    const auto nearer = clock.nextLine(_every, now + reach);
    if (*moment < now - kLate || (nearer && *nearer < *_line - 1e-6))
      choose();
  }
  const auto moment = _line ? clock.momentOf(*_line) : std::nullopt;
  if (moment && *moment > now + ahead) {
    _moment = *moment;
    return std::nullopt;
  }
  _waiting = false;
  return moment ? *moment : now;
}

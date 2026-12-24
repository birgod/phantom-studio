#pragma once

#include "audio/PhMusicalText.hpp"
#include "reflection/PhApi.hpp"

#include <optional>

class PhMusicalClock;

// Waits for the next line of the music's grid. Which line that is stays as it
// was chosen while the tempo changes; when the music jumps, it is the next one
// from there. Where the music stands there is nothing to wait for.
class PH_API PhBeatWait {
private:
  PhMusicalLength _every;
  std::optional<double> _line; // in quarters
  double _moment = 0.0;        // of it, as last asked
  bool _waiting = false;

public:
  // For what is to be ready on its line: a player in another scene has to hear
  // of it, and a movie to find its place.
  static constexpr double kReach = 0.05;

  void begin(const PhMusicalLength &every);
  void end() { _waiting = false; }
  bool isWaiting() const { return _waiting; }

  // Asked every step. The moment of the line on the mix clock, once `now` is
  // within `ahead` of it; that ends the wait. A line is chosen no nearer than
  // `reach`. `now` when the music stands.
  std::optional<double> due(const PhMusicalClock &clock, double now,
                            double reach, double ahead);
};

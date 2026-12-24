#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <deque>

// Another machine's clock, told by this one's: how far it is ahead, and how
// much faster it runs.
//
// It is found out by asking the time and timing the answer. An answer that took
// long says little: it may have been held up on the way there or on the way
// back. So the quick ones of the last while count for the most, and a line
// through them gives the difference and the drift of the two crystals (some
// ten millionths) at once.
//
// What it says never runs backwards and never jumps by a little: a correction
// is worked in, half a percent faster or slower than time goes. Only what is
// too far off for that -- the first answers, a machine started anew or woken
// from sleep -- is set at once.
//
// All times are nanoseconds. Not safe for several threads at once.
class PH_API PhClockFollower {
public:
  // One question and its answer: sent at `askedNs` and answered to at
  // `heardNs` by this machine's clock, received at `gotNs` and answered at
  // `saidNs` by the other's.
  void note(int64_t askedNs, int64_t gotNs, int64_t saidNs, int64_t heardNs);
  void reset();

  bool isKnown() const { return _known; }
  // The other's clock at `hereNs` of this one's, which must not fall back
  // behind the last note() by more than a moment.
  int64_t there(int64_t hereNs) const;

  // How much faster the other's crystal is, in millionths.
  double driftPpm() const { return _estimate.rate * 1e6; }
  // The quickest round trip of the last while.
  int64_t roundTripNs() const { return _roundTripNs; }
  // No further off than this: what is still being worked in, and half the
  // round trip, for all that is known of which way took how much of it.
  int64_t uncertaintyNs(int64_t hereNs) const;

private:
  struct Sample {
    double hereNs;  // since _origin, half way between question and answer
    double aheadNs; // since _aheadOrigin
    double roundTripNs;
  };
  // Ahead by `ahead` at `at`, and by `rate` more each nanosecond after.
  struct Line {
    double at = 0.0;
    double ahead = 0.0;
    double rate = 0.0;
    double operator()(double hereNs) const {
      return ahead + (hereNs - at) * rate;
    }
  };
  double shown(double hereNs) const;
  void fit();

  bool _known = false;
  int64_t _origin = 0;
  int64_t _aheadOrigin = 0;
  std::deque<Sample> _samples;
  Line _estimate;
  // What it says: this much more than the estimate at `_shownAt`, less and
  // less from there.
  double _shownAt = 0.0;
  double _shownError = 0.0;
  int64_t _roundTripNs = 0;
  int _strays = 0;
};

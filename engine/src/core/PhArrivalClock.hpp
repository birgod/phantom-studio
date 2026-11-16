#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>

// When samples of a steady stream that carries no time of its own were sent,
// from when they arrived. A camera tracker sends at its video field rate but
// says nothing of when; a network or a busy machine delivers each a few
// milliseconds early or late, and at a fast pan that is a visibly shaking
// position if it is read as the time.
//
// So this follows the stream's rhythm: a period taken over the whole run and a
// phase that gives way slowly, the same whether samples are lost or bunched.
// The answers rise steadily and stay on the clock of what they were given, late
// by about the average delay. A gap too long to count across starts over.
class PH_API PhArrivalClock {
public:
  // A sample arrived at `arrivalNs`: when it is taken to be from.
  int64_t note(int64_t arrivalNs);
  // Samples per second, 0 until there is a rhythm to speak of.
  double rateHz() const;
  void reset();

private:
  double _timeNs = 0.0;
  double _periodNs = 0.0;
  double _startNs = 0.0;
  double _ticks = 0.0; // samples since the start, the lost ones too
};

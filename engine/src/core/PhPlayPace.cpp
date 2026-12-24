#include "core/PhPlayPace.hpp"

#include "core/PhTransport.hpp"

#include <algorithm>
#include <cmath>

namespace {
double positive(double value, double none = 0.0) {
  return std::isfinite(value) ? std::max(0.0, value) : none;
}
} // namespace

void PhPlayPace::applyTo(PhTransport &transport) const {
  transport.setKeepPitch(keepPitch);
  transport.setLoopRange(loopStart, loopEnd);
  transport.setTempo(tempo);
  transport.setRate(rate);
}

template <typename Value>
void PhPaced::set(Value PhPlayPace::*member, Value value,
                  const char *property) {
  if (_pace.*member == value)
    return;
  _pace.*member = value;
  onPaceChanged(_pace, property);
}

void PhPaced::setRate(double rate) {
  set(&PhPlayPace::rate, std::min(positive(rate, 1.0), 8.0), "rate");
}
void PhPaced::setKeepPitch(bool keepPitch) {
  set(&PhPlayPace::keepPitch, keepPitch, "keepPitch");
}
void PhPaced::setTempo(double tempo) {
  set(&PhPlayPace::tempo, positive(tempo), "tempo");
}
void PhPaced::setLoopStart(double seconds) {
  set(&PhPlayPace::loopStart, positive(seconds), "loopStart");
}
void PhPaced::setLoopEnd(double seconds) {
  set(&PhPlayPace::loopEnd, positive(seconds), "loopEnd");
}

double PhPaced::loopLength() const {
  const PhTransport *player = pacedPlayer();
  if (!player)
    return 0.0;
  const PhPlayRange range = player->range();
  return std::max(0.0, range.end - range.start);
}

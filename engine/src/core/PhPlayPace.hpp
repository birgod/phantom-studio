#pragma once

#include "reflection/PhApi.hpp"

class PhTransport;

// How fast a player goes and what it goes round, as it is saved with whatever
// owns the player: that outlives it (PhTransport says what each is).
struct PH_API PhPlayPace {
  double rate = 1.0;
  bool keepPitch = true;
  double tempo = 0.0;
  double loopStart = 0.0;
  double loopEnd = 0.0;

  void applyTo(PhTransport &transport) const;
  bool operator==(const PhPlayPace &) const = default;
};

/**
 * @brief The properties every owner of a player has for its pace
 *
 * Registered by phRegisterPace() (PhPlayPaceRegistration.hpp).
 */
class PH_API PhPaced {
private:
  PhPlayPace _pace;

  template <typename Value>
  void set(Value PhPlayPace::*member, Value value, const char *property);

protected:
  // It is another now: for the player, and to be told of.
  virtual void onPaceChanged(const PhPlayPace &pace, const char *property) = 0;
  // Its player, null while there is none.
  virtual const PhTransport *pacedPlayer() const = 0;

public:
  virtual ~PhPaced() = default;

  const PhPlayPace &pace() const { return _pace; }

  void setRate(double rate);
  double rate() const { return _pace.rate; }
  void setKeepPitch(bool keepPitch);
  bool keepPitch() const { return _pace.keepPitch; }
  void setTempo(double tempo);
  double tempo() const { return _pace.tempo; }
  void setLoopStart(double seconds);
  double loopStart() const { return _pace.loopStart; }
  void setLoopEnd(double seconds);
  double loopEnd() const { return _pace.loopEnd; }
  // How long one lap is, in seconds; 0 while that is not known.
  double loopLength() const;
};

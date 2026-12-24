#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <span>

// The beat of music as it is heard: how fast it goes and where in the beat it
// is, as somebody has it who taps along, and with it when the next one comes.
//
// It takes every tempo in a range, at every place in the beat, to be more or
// less likely, and each sound that begins makes some of them more so. So it
// goes on through a pause or an offbeat, and has another tempo once that
// explains better what is heard. Which beat is the first of a bar it does not
// know.
//
// Moments are in seconds of what it has listened to since reset().
class PH_API PhBeatTracker {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhBeatTracker();
  ~PhBeatTracker();

  // Beats a minute. Music has a beat at half and at twice its tempo, too: the
  // range says which is meant, best with the fastest twice the slowest. Another
  // one begins anew.
  static constexpr double kSlowest = 30.0;
  static constexpr double kFastest = 300.0;
  void setRange(double slowest, double fastest);

  void reset();
  void listen(std::span<const float> mono, int sampleRate);
  // Somebody says that there is a beat at a moment: where the offbeat is as
  // loud, only they know which is which. They may be a little off.
  void tap(double seconds);

  // How much it has listened to.
  double seconds() const;
  // Whether it has a beat. What follows is of the last, once it has none.
  bool found() const;
  double tempo() const;
  // How likely it is, among all it may be: 0 to 1.
  double confidence() const;
  // Which beat it is at a moment, and how far into it: 3.5 is half way from the
  // third to the fourth. It may be a moment to come. 0 before the first is
  // found.
  double beatAt(double seconds) const;
};

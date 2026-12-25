#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>

enum class PhMusicalScale {
  Chromatic,
  Major,
  Minor,
  HarmonicMinor,
  Dorian,
  Mixolydian,
  MajorPentatonic,
  MinorPentatonic,
  Blues,
  WholeTone,
  // The one the music is in (PhMusicalClock::setKey), and its root.
  Music,
};

// The keys of it from its root, a bit each. From the audio thread too.
PH_API uint16_t phMusicalScaleKeys(PhMusicalScale scale);

// The same from C on, with `root` 0 for C to 11 for B; `music` is what the
// music is in, said the same way (PhAudioTransport::keys).
PH_API uint16_t phMusicalKeys(PhMusicalScale scale, int root, uint16_t music);

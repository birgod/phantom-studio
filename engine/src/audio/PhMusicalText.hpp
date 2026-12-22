#pragma once

#include "audio/dsp/PhAudioEvents.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// How long, as a musician says it: "1/8", "1/8t" for a triplet, "1/4." for a
// dotted one, "2 bars", or as a clock does: "250 ms", "0.5 s".
struct PH_API PhMusicalLength {
  enum class Unit : uint8_t { Quarters, Bars, Seconds };
  double amount = 1.0;
  Unit unit = Unit::Quarters;

  // Nothing when it is none, or is no length.
  static std::optional<PhMusicalLength> parse(std::string_view text);
  // The usual ones, a line each (PhMeta::OptionsMethod).
  static std::string options();

  double quarters(const PhAudioTransport &transport, int sampleRate) const {
    switch (unit) {
    case Unit::Bars:
      return amount * transport.bar;
    case Unit::Seconds:
      return amount * sampleRate * transport.perFrame;
    case Unit::Quarters:
      break;
    }
    return amount;
  }
};

// "C4", "F#3", "Bb2" or a number; 60 is C4, middle C.
PH_API std::optional<int> phParseNote(std::string_view text);
PH_API std::string phNoteName(int note);

// A pattern as it is written: "C4 . E4:0.5 G4+B4 _ C5?0.3".
//   C4 60    a note, by its name or its number
//   C4+E4    a chord
//   .        nothing
//   _        the note before goes on
//   :0.5     how hard, 0 to 1
//   ?0.3     how likely, 0 to 1
//   |        means nothing, and is there to read by
struct PH_API PhMusicalStep {
  std::vector<int> notes; // none: a rest
  float velocity = 0.8f;
  float chance = 1.0f;
  int steps = 1; // how many it is long
};
// One entry a step, those that a note goes on through being rests. With why
// when it cannot be read.
PH_API std::optional<std::vector<PhMusicalStep>>
phParseSteps(std::string_view text, std::string *why = nullptr);

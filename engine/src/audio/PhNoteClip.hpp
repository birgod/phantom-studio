#pragma once

#include "audio/dsp/PhAudioEvents.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief A piece of music, as the notes it is
 *
 * What a MIDI file holds. Where things are is in quarter notes from its
 * beginning, so that it is played at any tempo.
 */
struct PH_API PhNoteClip {
  struct Note {
    double quarter = 0.0;
    double length = 1.0;
    int number = 60;
    float velocity = 0.8f;
    int channel = 1;
    int track = 0;
    // How likely it is played, each time round, and how much louder it may be,
    // or softer when it is less than 0. A MIDI file has neither.
    float chance = 1.0f;
    float velocityRange = 0.0f;
  };
  // Anything else that is played: a knob, a bend, another sound.
  struct Change {
    double quarter = 0.0;
    PhAudioEventType type = PhAudioEventType::Control;
    int number = 0;
    float value = 0.0f;
    int channel = 1;
    int track = 0;
  };
  struct Tempo {
    double quarter = 0.0;
    double tempo = 120.0;
  };

  std::vector<Note> notes; // both by where they are
  std::vector<Change> changes;
  std::vector<Tempo> tempos;
  int beatsPerBar = 4;
  int beatUnit = 4;
  std::vector<std::string> trackNames; // one a track
  double length = 0.0;

  bool isEmpty() const { return notes.empty() && changes.empty(); }
  double tempoAt(double quarter) const;
  // Its length in whole bars, which is how long it is when it goes round.
  double wholeBars() const;
};

// A Standard MIDI File, of any of its three formats. Nothing, with why, when it
// is none; one that is cut short is read as far as it goes.
PH_API std::optional<PhNoteClip>
phReadMidiFile(const std::vector<uint8_t> &bytes, std::string *why = nullptr);
PH_API std::vector<uint8_t> phWriteMidiFile(const PhNoteClip &clip);

// The same as text, which an asset keeps the notes in that were written in the
// editor: a line for each thing, what it is and its numbers. Unlike a MIDI file
// it has every place and velocity as it is.
//
//   time 4 4
//   length 16
//   tempo 0 120
//   track Bass
//   note 0 0.5 36 0.8 1 1        quarter, length, number, velocity, channel,
//   control 2 74 0.5 1 1         track; quarter, number, value, channel, track
//
// A note may have two more: its chance and its velocityRange.
//
// A line that says something else is passed over.
PH_API std::string phWriteNoteText(const PhNoteClip &clip);
PH_API PhNoteClip phReadNoteText(std::string_view text);

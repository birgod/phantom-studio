#pragma once

#include <core/PhTimecode.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

// MIDI timecode (MTC). While the code runs its label comes in eight pieces,
// four a frame, so a whole one takes two frames; the label is that of the
// moment its piece 0 was sent. The pieces come in reverse when the code runs
// backwards. A locate is one message with the whole label.
class PhMidiTimecodeReader {
public:
  struct Reading {
    PhTimecode timecode;
    int64_t timeNs = 0; // when the label was true
    bool reversed = false;
  };

  // The data byte of a quarter frame (F1) that is from `timeNs`. A reading
  // with every eighth.
  std::optional<Reading> quarterFrame(uint8_t data, int64_t timeNs);
  // Forgets the pieces it has: the code stopped or jumped.
  void reset() { _run = 0; }

  // The label in a full-frame message (F0 7F .. F7).
  static std::optional<PhTimecode> fullFrame(const uint8_t *bytes, size_t size);

private:
  std::array<uint8_t, 8> _pieces{};
  int64_t _zeroNs = 0; // when piece 0 came
  int _last = 0;
  int _direction = 0;
  int _run = 0; // pieces in a row, in order
};

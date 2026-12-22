#pragma once

#include <core/PhArrivalClock.hpp>
#include <core/PhTimecode.hpp>

#include <cstdint>
#include <optional>
#include <vector>

// MIDI clock: 24 ticks a quarter note, and a start, a stop and a place to go on
// from. It says nothing of the tempo, which is how fast the ticks come.
class PhMidiClockReader {
public:
  static constexpr int kTicks = 24; // a quarter note

  // What a message makes known of the music.
  struct Reading {
    enum class What { Beat, Stopped, Moved } what = What::Beat;
    double quarter = 0.0;
    double tempo = 0.0;
    int64_t timeNs = 0; // when it was there
  };
  // A message that arrived at `arrivalNs`. Nothing when it is none of these, or
  // there is no telling the tempo yet.
  std::optional<Reading> take(const uint8_t *bytes, size_t size,
                              int64_t arrivalNs);
  void reset();

private:
  PhArrivalClock _arrival;
  int64_t _tick = 0; // the next one
  bool _running = false;
};

// Says it to others.
class PhMidiClockWriter {
public:
  // What is to be sent now that the music is at `quarter`, playing or not. A
  // `jumped` one is somewhere it did not come to by itself.
  std::vector<std::vector<uint8_t>> update(bool playing, double quarter);
  void reset() { *this = {}; }

private:
  int64_t _tick = 0; // the next one
  double _last = 0.0;
  bool _playing = false;
};

// MIDI timecode, sent: eight pieces for every two frames while it runs, and a
// whole label where it goes to one.
class PhMidiTimecodeWriter {
public:
  // It is at `label`, running or not, at `timeNs`.
  void follow(const PhTimecode &label, bool running, int64_t timeNs);
  // What is to be sent by `timeNs`.
  std::vector<std::vector<uint8_t>> update(int64_t timeNs);
  bool isRunning() const { return _running; }

private:
  double piecesAt(int64_t timeNs) const;

  PhTimecode _label; // of `_anchorNs`
  int64_t _anchorNs = 0;
  int64_t _piece = 0; // the next one, four a frame from the start of the day
  bool _running = false;
  bool _told = false;
  bool _locate = false;
};

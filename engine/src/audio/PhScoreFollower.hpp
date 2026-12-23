#pragma once

#include "audio/PhNoteClip.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

/**
 * @brief Where in a piece somebody is who plays it
 *
 * Told every note that is played, it finds the one of the score that is meant.
 * Nobody plays a score as it is written: a wrong note is passed over, one that
 * was left out is gone past, the notes of a chord come in any order, and who
 * begins again somewhere else is found there after a few notes.
 *
 * For each place of the score it keeps how well what was played so far fits
 * somebody who is there now, and takes the best (after Dannenberg, "An On-Line
 * Algorithm for Real-Time Accompaniment", 1984).
 */
class PH_API PhScoreFollower {
private:
  // The notes that begin together.
  struct Place {
    double quarter = 0.0;
    std::vector<int> numbers; // 64 at most
  };
  struct Fit {
    double value = 0.0;  // 0 of the best, and less of the others
    uint64_t played = 0; // which of its notes, a bit each
    double since = 0.0;  // when the first of them was, in seconds
  };
  struct Heard {
    double quarter = 0.0;
    double seconds = 0.0;
  };
  // The first is before the beginning, and has no notes; of the fits too.
  std::vector<Place> _places;
  std::vector<Fit> _fits;
  std::vector<Fit> _before; // those of the note before, kept for their room
  size_t _at = 0;
  std::vector<Heard> _heard; // the last few quarters, for the tempo
  double _firstTempo = 120.0;
  double _tempo = 120.0;

  bool isTogether(size_t place, double since, double seconds) const;
  void keepTime(double quarter, double seconds, bool goesOn);

public:
  PhScoreFollower();

  // The score, and how fast it is until it is known how fast it is played.
  void setNotes(const std::vector<PhNoteClip::Note> &notes, double tempo);
  // From the beginning again.
  void restart();

  bool isEmpty() const { return _places.size() < 2; }
  // Whether anything of it was heard, and whether that was the last.
  bool hasBegun() const { return _at > 0; }
  bool isAtEnd() const { return hasBegun() && _at + 1 == _places.size(); }

  // A note was played, at a moment in seconds. Where in the score that is, in
  // quarters, when it is another place than before: the first note of a chord
  // says so, and the others say nothing.
  std::optional<double> hear(int number, double seconds);

  // The last place that was heard, and the one that is to come; nothing after
  // the last.
  double quarter() const { return _places[_at].quarter; }
  std::optional<double> next() const;
  // Where whoever plays will be at a moment, if they go on as they do.
  double quarterAt(double seconds) const;
  // How fast it is played, in quarters a minute.
  double tempo() const { return _tempo; }
};

#pragma once

#include "audio/PhMusicalScale.hpp"
#include "audio/dsp/PhAudioEvents.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>

class PhAudioServer;
struct PhMusicalLength;

/**
 * @brief Where the music is: its tempo, its bars and its beats
 *
 * One for everything that plays, as there is one mix. It counts on the mix
 * clock (PhAudioServer::mixTime), which is also what timelines and players
 * start on, so a beat and a picture that start together stay together.
 *
 * Nothing moves it: between two changes where it is follows from the frame, and
 * a change says where it was at which frame. The audio thread, a graph and a
 * window that shows it each work it out for the moment they ask about.
 *
 * Positions are in quarter notes from the beginning, and a tempo is how many
 * there are in a minute. A beat is the lower number of the time signature: in
 * 6/8 there are six beats in a bar, of half a quarter each.
 */
class PH_API PhMusicalClock {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhMusicalClock(const PhAudioServer &server);
  ~PhMusicalClock();

  static constexpr double kSlowest = 1.0;
  static constexpr double kFastest = 999.0;

  // ── Any thread ────────────────────────────────────────────────────────────

  // From where it is. `mixTime` is the moment it starts, on the mix clock;
  // negative is now. One it is playing already goes on as it was.
  void play(double mixTime = -1.0);
  // From `quarter`, at that moment. What it plays until then it goes on with,
  // so that a loop has no gap; told too late, it is where it would have been.
  void playAt(double quarter, double mixTime);
  // Stays where it is.
  void stop();
  // The same at that moment of the mix clock; until then it goes on.
  void stopAt(double mixTime);
  void seek(double quarter);

  bool isPlaying() const;
  double tempo() const;
  void setTempo(double tempo);
  int beatsPerBar() const;
  int beatUnit() const; // 4 is a quarter note, 8 an eighth
  void setTimeSignature(int beatsPerBar, int beatUnit);
  // What it is in, for whatever plays on its notes: `root` is 0 for C to 11 for
  // B. Chromatic is in none.
  int root() const;
  PhMusicalScale scale() const;
  void setKey(int root, PhMusicalScale scale);

  // What is heard now.
  double position() const;
  // And at a moment of the mix clock.
  double positionAt(double mixTime) const;
  // How many quarters the tempo has counted since the mix began, on through
  // whatever the music does: it only rises, and rises as fast as the tempo is.
  // What goes at the speed of the music is as far as this has gone since.
  double counted(double mixTime) const;
  // Counted from 1, as musicians do; `phase` is how far into the beat, 0 to 1.
  struct Place {
    int bar = 1;
    int beat = 1;
    double phase = 0.0;
  };
  Place place(double quarter) const;
  // The first line, not before that moment, of a grid of `every` laid from the
  // beginning of the music: where it is, in quarters. Nothing while the music
  // stands, which gets to no line.
  std::optional<double> nextLine(const PhMusicalLength &every,
                                 double mixTime) const;
  // When it is at `quarter`, on the mix clock, as fast as it goes now: another
  // tempo makes it another moment. Nothing while it stands.
  std::optional<double> momentOf(double quarter) const;

  // Keep up with another clock: it was at `quarter` at `mixTime`, and goes at
  // `tempo`. What is a little off is made up for over the next beat; what is
  // far off is gone to.
  void follow(double quarter, double mixTime, double tempo);

  // ── The mixer ─────────────────────────────────────────────────────────────

  // Audio thread: for the block of `frames` that begins at `frame`.
  PhAudioTransport transport(int64_t frame, int frames = 1);
  // The frames are of another length from `frame` on.
  void setSampleRate(int sampleRate, int64_t frame);
};

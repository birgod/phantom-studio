#pragma once

#include "audio/PhAudioPitch.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <vector>

/**
 * @brief A voice, or anything that sounds one note at a time, onto its notes
 *
 * It hears how long a round of the sound is, cuts the sound into pieces of two
 * rounds, a round apart, and lays them down again closer together or further
 * apart (TD-PSOLA). A piece is what the throat or the body of the instrument
 * makes of one push, and that stays as it is: a voice moved up is the same
 * person, not a smaller one. What has no note -- breath, an s, a drum -- goes
 * through untouched, and so does all of it while there is nothing to correct.
 *
 * All that comes out is latency() frames late, more for lower notes.
 *
 * Realtime-safe once prepared.
 */
class PH_API PhAudioTuner {
public:
  struct Settings {
    // Which keys it may be put on, a bit each from C.
    uint16_t keys = 0xfff;
    // Where there are any, one of these instead: MIDI's numbers.
    std::bitset<128> held;
    double concert = 440.0; // Hz, of the A
    float amount = 1.0f;    // of the way there
    double seconds = 0.04;  // it takes; 0 is at once
  };

  void prepare(int channels, int sampleRate, double lowest, double highest);
  static int latencyFor(int sampleRate, double lowest);
  int latency() const { return _latency; }

  void reset();
  // From one that was prepared as this was; otherwise it begins anew.
  void takeOver(PhAudioTuner &previous);

  // A channel that is null is silent. In place too.
  void process(const float *const *in, float *const *out, int frames,
               const Settings &settings);

private:
  // The middle of a piece, in frames of what came in.
  struct Mark {
    double at = 0.0;
    bool isVoiced = false;
  };
  // What one listening came to.
  struct Heard {
    double correction = 0.0; // semitones
    bool isVoiced = false;
  };

  int _channels = 0;
  int _sampleRate = 48000;
  double _lowest = 80.0;
  double _highest = 1000.0;
  int _latency = 0;
  int _hop = 240;    // from one listening to the next
  double _plain = 0; // a round of what has no note
  double _widest = 0;

  // Rings, by the frame: what came in, of each channel and of all together,
  // and what is laid of it with how much there is there.
  size_t _mask = 0;
  std::vector<std::vector<float>> _came;
  std::vector<float> _together;
  std::vector<std::vector<float>> _laid;
  std::vector<float> _weight;
  int64_t _written = 0;

  // Hearing.
  PhAudioPitch _pitch;
  std::vector<float> _heard;
  int _stride = 1;
  int _untilHop = 0;
  std::array<double, 3> _notes{}; // the last, the newest first
  int _noteCount = 0;
  double _round = 0.0; // frames; 0 while there is no note
  double _correction = 0.0;
  // The last of them. What is heard is of a while ago, and so is what is laid:
  // each piece is moved by what was heard of it, not of what came after.
  std::array<Heard, 64> _history;
  int64_t _hops = 0;
  int _target = -1;

  // Pieces: the marks that are still wanted, and where the next is laid.
  std::vector<Mark> _marks;
  size_t _first = 0;
  size_t _count = 0;
  double _next = 0.0;

  Mark &mark(size_t index) { return _marks[(_first + index) % _marks.size()]; }
  size_t slot(int64_t frame) const {
    return static_cast<size_t>(frame) & _mask;
  }
  void listen(const Settings &settings);
  int targetFor(double note, const Settings &settings) const;
  double nextRound(const Mark &from) const;
  double pushIn(double at, double round, double &strength) const;
  void findMarks();
  double correctionAt(double frame) const;
  // All that is heard of the frames from `from` up to `until`.
  void lay(int64_t from, int64_t until);
};

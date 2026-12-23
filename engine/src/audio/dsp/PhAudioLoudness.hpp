#pragma once

#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <vector>

/**
 * @brief How loud a programme is, as broadcasters and streaming services
 * measure it: ITU-R BS.1770, EBU R 128 and its Tech 3341 and 3342
 *
 * In LUFS, where silence is kSilence. Realtime-safe but for prepare().
 *
 * Six channels are taken to be left, right, centre, the low one, which does not
 * count, and the two behind, which count for more; any other number of them
 * counts alike.
 */
class PH_API PhAudioLoudness {
public:
  static constexpr double kSilence = -120.0;

  struct Reading {
    double momentary = kSilence;  // over the last 0.4 s
    double shortTerm = kSilence;  // over the last 3 s
    double integrated = kSilence; // of all since reset(), its pauses left out
    double range = 0.0;           // LU between its quiet parts and its loud
    double truePeak = kSilence;   // dBTP: between the samples, too
  };

private:
  struct Filter {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
  };
  struct Channel {
    std::array<double, 4> state{};
    double weight = 1.0;
    std::array<float, 32> last{}; // twice over, for the peaks
  };
  // How often each loudness came, in tenths of a LU from kQuietest up.
  static constexpr int kSteps = 800;
  using Histogram = std::array<uint32_t, kSteps>;

  Filter _shelf;
  Filter _pass;
  std::vector<Channel> _channels;
  std::array<std::array<float, 16>, 3> _between{};
  size_t _place = 0;
  int _tenth = 4800; // frames
  int _heard = 0;
  double _power = 0.0;
  // Of the last thirty tenths of a second.
  std::array<double, 30> _tenths{};
  uint64_t _count = 0;
  Histogram _blocks{};
  Histogram _shorts{};
  float _peak = 0.0f;
  Reading _reading;

  void endTenth();
  double powerOf(size_t tenths) const;

public:
  void prepare(int sampleRate, int channels);
  // From here on, as if nothing had been heard.
  void reset();
  // True when the reading is another: ten times a second.
  bool process(const float *const *input, int channels, int frames);
  const Reading &reading() const { return _reading; }
};

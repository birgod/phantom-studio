#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class PhAudioClip;

/**
 * @brief A stretch of a clip cut into rows, each of them a waveform
 *
 * Read across a row by a phase, and from one row to another: a wavetable. A row
 * that is played as a tone holds more overtones than the rate can carry at that
 * pitch, and what is too high is heard as other tones. So each is kept several
 * times over, with ever fewer of them, half an octave from one to the next, and
 * the reader says how fast it goes.
 *
 * Rows too long to be a waveform -- the beats of a loop -- are read from the
 * clip as they are.
 *
 * Made on the control thread; reading is realtime-safe.
 */
class PH_API PhAudioWavetable {
public:
  static constexpr int kMostRows = 256;

  // How a clip is cut.
  struct Cut {
    double start = 0.0;   // seconds
    double end = 0.0;     // 0: its own
    int rowLength = 2048; // samples; 0: as `rows` says
    int rows = 1;
    bool operator==(const Cut &) const = default;
  };

  // The rows that makes of a clip.
  struct Layout {
    int64_t first = 0; // the frame they begin on, and how many there are
    int64_t frames = 0;
    int rows = 0;            // 0: nothing to cut
    int rowLength = 0;       // of the longest: they differ by a sample at most
    bool isEven = false;     // of rowLength each, rather than sharing it all
    bool isCutShort = false; // there were more than kMostRows

    int64_t begin(int row) const {
      return first + (isEven ? static_cast<int64_t>(row) * rowLength
                             : frames * row / rows);
    }
    int64_t end(int row) const {
      return isEven ? begin(row) + rowLength
                    : first + frames * (row + 1) / rows;
    }
  };
  static Layout layoutOf(const PhAudioClip &clip, const Cut &cut);

  // Null when there is nothing to cut.
  static std::shared_ptr<const PhAudioWavetable>
  make(std::shared_ptr<const PhAudioClip> clip, const Cut &cut);

  ~PhAudioWavetable();
  PhAudioWavetable(const PhAudioWavetable &) = delete;
  PhAudioWavetable &operator=(const PhAudioWavetable &) = delete;

  int rows() const { return _layout.rows; }
  int channels() const { return _channels; }
  // Whether it is kept with fewer overtones too.
  bool isBanded() const { return !_levels.empty(); }

  // Which of those to read, for one that goes `step` of a row in a sample.
  struct Detail {
    int level = 0;
    float next = 0.0f; // how much of the one after it
  };
  Detail detail(double step) const;

  // `phase` from 0 up to 1, `row` and `channel` one there is.
  float read(int channel, int row, double phase, const Detail &detail) const;

private:
  PhAudioWavetable() = default;

  struct Level {
    size_t offset = 0; // in a row's
    int size = 0;      // a power of two
    int harmonics = 0;
  };
  float readLevel(const float *row, const Level &level, double phase) const;
  float readClip(int channel, int row, double phase) const;
  void build();

  std::shared_ptr<const PhAudioClip> _clip;
  Layout _layout;
  int _channels = 0;
  std::vector<Level> _levels;
  size_t _stride = 0; // samples of one row, with all its levels
  std::vector<float> _samples;
};

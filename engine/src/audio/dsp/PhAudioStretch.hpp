#pragma once

#include "audio/dsp/PhAudioFft.hpp"
#include "reflection/PhApi.hpp"

#include <complex>
#include <cstddef>
#include <memory>
#include <vector>

/**
 * @brief Recorded sound at another speed, or another pitch, each by itself
 *
 * It is laid down in pieces that overlap, each read from the recording where
 * that has got to by then. So that a piece goes on from the one before, every
 * tone in it is turned to the phase it would have reached: how far a tone goes
 * from one piece to the next is read off the recording itself, which can be
 * looked at anywhere, a hop earlier too. That holds at any speed: slowly,
 * standing still and backwards; and as it was recorded it comes out as it was.
 *
 * Where something is struck the pieces are not turned, for a blow is all
 * phases at one moment.
 *
 * Realtime-safe once prepared.
 */
class PH_API PhAudioStretch {
private:
  int _size = 0;
  int _hop = 0;
  int _channels = 0;
  std::unique_ptr<PhAudioFft> _fft;
  std::vector<float> _window;
  std::vector<float> _piece; // read from the recording
  std::vector<float> _made;  // size() for each channel, laid over one another
  std::vector<std::complex<float>> _now, _before, _last; // by channel
  std::vector<float> _loud;                              // by frequency
  int _at = 0; // of the hop, the next frame to give
  bool _begun = false;

  void take(bool earlier, int channel);
  void lay();
  void onward();

public:
  static constexpr int kSize = 2048;
  static constexpr int kOverlap = 4;

  void prepare(int channels, int size = kSize);
  int channels() const { return _channels; }
  int size() const { return _size; }

  // The next piece has nothing before it.
  void reset();
  void takeOver(PhAudioStretch &previous);

  // Before each frame. `place(ahead)` is where the recording will be so many
  // frames from this one, and below 0 was; `read(channel, place)` a sample of
  // it, and `step` how far apart those are that are played one after the other:
  // the pitch.
  template <typename Place, typename Read>
  void advance(const Place &place, const Read &read, double step) {
    if (_begun && _at < _hop)
      return;
    if (_begun)
      onward();
    // From nothing, all those that reach into the first hop.
    for (int ahead = _begun ? _size / 2 : _hop - _size / 2; ahead <= _size / 2;
         ahead += _hop) {
      const double middle = place(ahead);
      for (const bool earlier : {true, false})
        for (int channel = 0; channel < _channels; ++channel) {
          const double from =
              middle - step * (_size / 2 + (earlier ? _hop : 0));
          for (int i = 0; i < _size; ++i)
            _piece[static_cast<size_t>(i)] = read(channel, from + step * i);
          take(earlier, channel);
        }
      lay();
      _begun = true;
      if (ahead < _size / 2)
        onward();
    }
    _at = 0;
  }
  // Of the frame advance() was called for.
  float sample(int channel) const {
    return _made[static_cast<size_t>(channel * _size + _at)];
  }
  void next() { ++_at; }
};

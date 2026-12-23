#pragma once

#include "audio/dsp/PhAudioFft.hpp"
#include "reflection/PhApi.hpp"

#include <complex>
#include <memory>
#include <vector>

/**
 * @brief Sound taken apart into frequencies, worked on, and put back together
 *
 * Every `hop` frames the last size() frames of each input are turned into their
 * spectrum, the work makes spectra of its own of them, and those are laid over
 * one another as sound. A spectrum that is given back as it came is the sound
 * that went in, latency() frames later.
 *
 * A sine as high as 1 is 1 in the bin it is in.
 *
 * A spectrum is two planes, the real parts and the imaginary ones: what works
 * on a block of sound can work on that too.
 */
class PH_API PhAudioOverlap {
private:
  int _size = 0;
  int _hop = 0;
  int _at = 0;   // in the rings: where the next frame goes, the oldest there is
  int _left = 0; // frames until the next spectrum
  std::unique_ptr<PhAudioFft> _fft;
  std::vector<float> _window;
  float _scale = 1.0f;                    // of a spectrum
  float _layered = 1.0f;                  // of what is laid over one another
  std::vector<std::vector<float>> _heard; // by input, going round
  std::vector<std::vector<float>> _given; // by output, going round
  std::vector<std::vector<float>> _inPlanes;
  std::vector<std::vector<float>> _outPlanes;
  std::vector<const float *> _in;
  std::vector<float *> _out;
  std::vector<float> _sound;
  std::vector<std::complex<float>> _bins;

  void takeApart();
  void putTogether();

public:
  // `size` a power of two; `overlap` spectra, 2 or more, are there of every
  // frame.
  void prepare(int size, int overlap, int inputs, int outputs);
  void reset();
  // Goes on from where one of the same shape was.
  void takeOver(PhAudioOverlap &previous);

  int size() const { return _size; }
  int hop() const { return _hop; }
  int bins() const { return _size / 2 + 1; }
  int latency() const { return _size; }

  // `input` may have nulls in it, which are silent. `work` is called with the
  // planes, two for each input and output, real before imaginary; those of the
  // outputs come empty. Both sides may be the same memory.
  template <typename Work>
  void process(const float *const *input, float *const *output, int frames,
               Work &&work) {
    for (int done = 0; done < frames;) {
      const int count = step(input, output, done, frames - done);
      done += count;
      if (_left > 0)
        continue;
      takeApart();
      work(_in.data(), _out.data());
      putTogether();
      _left = _hop;
    }
  }

private:
  int step(const float *const *input, float *const *output, int from,
           int frames);
};

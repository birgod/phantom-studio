#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

/**
 * @brief What a sound becomes in a place: one that was recorded there, once for
 * each sample of the other
 *
 * The recording is cut in three. Its first moments are summed as they are, so
 * that nothing is late; what comes after is multiplied as spectra, in short
 * pieces and then in long ones, which is what makes seconds of it affordable.
 */
class PH_API PhAudioConvolver {
public:
  // The recording made ready, which takes a while: shared by all that use it,
  // and never changed.
  struct Kernel;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr double kLongest = 30.0; // seconds

  // `samples` interleaved, as many frames as there are; null for none.
  static std::shared_ptr<const Kernel> make(const std::vector<float> &samples,
                                            int channels);
  static int channelsOf(const Kernel &kernel);

  PhAudioConvolver();
  ~PhAudioConvolver();

  // Its output `c` is that of the recording's channel `c`, the last one going
  // on for those it does not have.
  void prepare(std::shared_ptr<const Kernel> kernel, int channels);
  void reset();
  // What still rings on goes on ringing, of the same recording.
  void takeOver(PhAudioConvolver &previous);

  // Realtime-safe. Puts in `output` what the frames of `input` come to; they
  // may be the same memory. Null is silence.
  void process(int channel, const float *input, float *output, int frames);
};

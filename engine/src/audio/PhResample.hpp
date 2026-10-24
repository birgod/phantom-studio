#pragma once

#include "PhApi.hpp"
#include <cstddef>
#include <vector>

// Mono PCM at another rate. A windowed-sinc low-pass at the lower of the two
// Nyquist frequencies, so going down (48 kHz to the 16 kHz a speech model
// takes) does not fold the top of the spectrum back into the band it hears.
// For whole recordings, not a live stream: it keeps no state between calls.
PH_API std::vector<float> phResampleMono(const float *samples, size_t frames,
                                         int fromRate, int toRate);

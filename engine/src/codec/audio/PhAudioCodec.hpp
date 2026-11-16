#pragma once

#include <core/PhByteArray.hpp>
#include <reflection/PhApi.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Interleaved float samples at the file's own rate and width. Converting to the
// mixer's format is the caller's business: a speech service wants the file as
// it is, a clip wants it at the mixer's rate.
struct PhAudioDecodeResult {
  std::vector<float> samples;
  int channels = 0;
  int sampleRate = 0;

  size_t frameCount() const {
    return channels > 0 ? samples.size() / channels : 0;
  }
};

struct PhAudioEncodeInput {
  const float *samples = nullptr; // interleaved
  size_t frames = 0;
  int channels = 1;
  int sampleRate = 0;
};

// Whole files decoded in one call, like images. The media backend still opens
// what no codec reads (compressed formats), so a codec here is a format the
// engine reads itself: sample-exact, and with no backend at all.
class PH_API PhAudioCodecInterface {
public:
  virtual ~PhAudioCodecInterface() = default;

  virtual const char *name() const = 0;

  // Lowercase extensions without the dot. The audio clip resource claims the
  // union of these on top of what the media backend opens.
  virtual const std::vector<std::string> &extensions() const = 0;

  // header: up to 16 leading bytes (nullable), ext: lowercase extension
  // without dot (nullable).
  virtual bool canDecode(const uint8_t *header, size_t headerSize,
                         const char *ext) const = 0;

  // False with the reason in `error`.
  virtual bool decode(const uint8_t *data, size_t size,
                      PhAudioDecodeResult &out,
                      std::string *error = nullptr) const = 0;

  // Encoding is optional; codecs that support it override both.
  virtual bool canEncode(const char *ext) const { return false; }

  virtual bool encode(const PhAudioEncodeInput &in, PhByteArray &out) const {
    return false;
  }
};

#pragma once

#include "core/PhColorSpace.hpp"
#include "core/PhFrameRate.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// What a movie is written as.
struct PhMovieFormat {
  int width = 1920;
  int height = 1080;
  PhFrameRatio frameRate;
  int sampleRate = 48000;
  int channels = 2;
  // Bits a second of the picture, where the format is compressed that way;
  // 0 for what suits the size and rate.
  int bitrate = 0;
  // What the pictures are given as (phMovieBytesPerPixel): an SDR signal, a PQ
  // or HLG one on BT.2020, or linear light.
  PhColorSpace color;
  PhHdrMetadata hdr;
  // Whether what shows nothing is see-through. The colour is then given scaled
  // by its coverage; without, the coverage given means nothing.
  bool alpha = false;
  // Whether the signal is given as half floats, for a format that keeps more
  // of it than 8 bits. accept() asks for it.
  bool halfFloats = false;
  // Whether PhMoviePasses come with each frame.
  bool passes = false;
  // The number of the first frame, where the format numbers them.
  int64_t firstFrame = 0;
};

// How its pictures are given: four channels of 8 bits for SDR, RGB10A2 words
// for PQ and HLG, half floats for light and for a signal that asks for them.
inline constexpr int phMovieBytesPerPixel(const PhMovieFormat &format) {
  return format.halfFloats || format.color.transfer == PhColorTransfer::Linear
             ? 8
             : 4;
}

// What files call a signal by (ITU-T H.273).
struct PhMovieColorCodes {
  int primaries = 1;
  int transfer = 1;
  int matrix = 1;
};
inline constexpr PhMovieColorCodes
phMovieColorCodes(const PhColorSpace &color) {
  const int wide = color.primaries == PhColorPrimaries::BT2020 ? 9 : 1;
  return {wide,
          color.transfer == PhColorTransfer::Pq    ? 16
          : color.transfer == PhColorTransfer::Hlg ? 18
                                                   : 1,
          wide};
}

// What a frame holds besides its colours: of the opaque things a 3D camera
// sees, as sharp as they are. Tightly packed, as large as the picture.
struct PhMoviePasses {
  // Metres along the view, far off (Far) where there is nothing; how many
  // pixels to the right and up it was the frame before; and one that means
  // nothing.
  const float *distances = nullptr;
  static constexpr float Far = 1e10f;
  // Half floats: which way it faces in the world, zero where there is nothing,
  // and one that means nothing.
  const uint16_t *normals = nullptr;
  // Which things are at each point, and for how many of the `samples` there are
  // of it, a picture or a part of one each: MostThings of them, the longest
  // there first. Thing 0 is none, else it is the one before in `names`.
  struct Share {
    uint16_t thing = 0;
    uint16_t samples = 0;
  };
  static constexpr int MostThings = 6;
  const Share *shares = nullptr;
  const std::vector<std::string> *names = nullptr;
  int samples = 1;
};

// A movie being written, on one thread. A frame's sound is given after it.
//
// ⚠️ Everything given is written, however long that takes: a writer that
// cannot keep up makes the caller wait. Leaving frames out is for what records
// in real time.
class PH_API PhMovieWriter {
public:
  virtual ~PhMovieWriter() = default;

  // The next frame, as the format's colour says, tightly packed. False when
  // writing has failed.
  virtual bool writeFrame(const uint8_t *pixels) = 0;
  // Before each frame, what it holds besides, where PhMovieFormat::passes was
  // asked for and the codec takes them.
  virtual void givePasses(const PhMoviePasses &) {}
  // Interleaved, in the format's channels.
  virtual bool writeSound(const float *samples, int frames) = 0;
  // The end: false when not all of it was written.
  virtual bool finish() = 0;
  virtual std::string error() const = 0;
};

// A format movies are written in, chosen by the file's extension.
class PH_API PhMovieCodecInterface {
public:
  virtual ~PhMovieCodecInterface() = default;

  virtual const char *name() const = 0;
  // Lowercase, without the dot.
  virtual const std::vector<std::string> &extensions() const = 0;
  // Whether it can write `format`, with the reason in `error` when not. Sets
  // what the format leaves it no choice in: one that holds light asks for it.
  virtual bool accept(const std::filesystem::path &path, PhMovieFormat &format,
                      std::string &error) const = 0;
  // Whether such a file holds more than the picture (PhMoviePasses).
  virtual bool takesPasses(const std::filesystem::path &) const {
    return false;
  }
  // The first file `path` has it write: another than `path` for a format that
  // is a file for each frame.
  virtual std::filesystem::path firstFile(const std::filesystem::path &path,
                                          const PhMovieFormat &) const {
    return path;
  }
  // Of a format it accepts. Null with the reason in `error`. A file already
  // there is written over.
  virtual std::unique_ptr<PhMovieWriter>
  create(const std::filesystem::path &path, const PhMovieFormat &format,
         std::string &error) const = 0;
};

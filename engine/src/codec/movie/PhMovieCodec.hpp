#pragma once

#include "core/PhFrameRate.hpp"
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
  // The number of the first frame, where the format numbers them.
  int64_t firstFrame = 0;
};

// A movie being written, on one thread. A frame's sound is given after it.
//
// ⚠️ Everything given is written, however long that takes: a writer that
// cannot keep up makes the caller wait. Leaving frames out is for what records
// in real time.
class PH_API PhMovieWriter {
public:
  virtual ~PhMovieWriter() = default;

  // The next frame: RGBA8, tightly packed. False when writing has failed.
  virtual bool writeFrame(const uint8_t *rgba) = 0;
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
  // Null with the reason in `error`. A file already there is written over.
  virtual std::unique_ptr<PhMovieWriter>
  create(const std::filesystem::path &path, const PhMovieFormat &format,
         std::string &error) const = 0;
};

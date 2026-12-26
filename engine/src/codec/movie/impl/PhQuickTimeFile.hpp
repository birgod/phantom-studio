#pragma once

#include "codec/movie/PhMovieCodec.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// A QuickTime movie (.mov) of pictures that each stand alone, with their sound
// as 24-bit samples. What is in it is listed at its end: a file that was not
// closed cannot be read.
class PH_API PhQuickTimeFile {
public:
  struct Pictures {
    std::string code; // of the codec, four letters
    std::string name; // of the codec, for people
  };

  bool open(const std::filesystem::path &path, const PhMovieFormat &format,
            Pictures pictures);
  bool writePicture(const std::vector<uint8_t> &bytes);
  // Interleaved. Past full scale it is clipped.
  bool writeSound(const float *samples, int frames);
  bool close();

private:
  struct Run {
    uint32_t firstChunk = 0; // counted from 1
    uint32_t frames = 0;
  };

  PhMovieFormat _format;
  Pictures _pictures;
  std::ofstream _file;
  uint64_t _at = 0;
  std::vector<uint32_t> _pictureSizes;
  std::vector<uint64_t> _pictureAt;
  std::vector<uint64_t> _soundAt;
  std::vector<Run> _soundRuns;
  uint64_t _soundFrames = 0;
  std::vector<uint8_t> _buffer;
};

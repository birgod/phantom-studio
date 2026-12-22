#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

// A WAV file written as the sound comes, in 32-bit float: what was louder than
// full scale is still there. PhEncodeAudio writes one that is all there
// already.
//
// The sizes in its header are brought up to date about once a second, so what
// was recorded opens even when the program ends without closing it.
class PH_API PhWavFile {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWavFile();
  ~PhWavFile(); // closes it

  PhWavFile(const PhWavFile &) = delete;
  PhWavFile &operator=(const PhWavFile &) = delete;

  // Replaces what is there; the folder is made. project:// paths work.
  bool open(const std::string &path, int channels, int sampleRate);
  bool isOpen() const;

  // Interleaved. False when it could not be written, the disk being full, or
  // the file being as large as a WAV can be (4 GB).
  bool write(const float *samples, size_t frames);
  uint64_t frames() const;

  // False when the end of it could not be written.
  bool close();
};

#pragma once

#include "codec/movie/PhMovieCodec.hpp"

#include <string>
#include <vector>

// A movie as numbered pictures, what editing and compositing programs take,
// with its sound beside them: "shot.####.png" writes shot.0000.png,
// shot.0001.png, ... and shot.wav. A name with no # gets ".####". .png is SDR
// of 8 bits, its colour not scaled by the alpha; .exr linear light in half
// floats, scaled by it, as each is by custom. An .exr holds PhMoviePasses as
// well: Z, the normal as N.X, N.Y and N.Z, the movement as backward.u and
// backward.v.
class PH_API PhImageSequenceCodec : public PhMovieCodecInterface {
public:
  const char *name() const override { return "Image Sequence"; }
  const std::vector<std::string> &extensions() const override;
  bool accept(const std::filesystem::path &path, PhMovieFormat &format,
              std::string &error) const override;
  bool takesPasses(const std::filesystem::path &path) const override;
  std::filesystem::path firstFile(const std::filesystem::path &path,
                                  const PhMovieFormat &format) const override {
    return framePath(path, format.firstFrame);
  }
  std::unique_ptr<PhMovieWriter> create(const std::filesystem::path &path,
                                        const PhMovieFormat &format,
                                        std::string &error) const override;

  // The file of frame `number`.
  static std::filesystem::path framePath(const std::filesystem::path &path,
                                         int64_t number);
  static std::filesystem::path soundPath(const std::filesystem::path &path);
};

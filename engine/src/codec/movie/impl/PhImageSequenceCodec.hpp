#pragma once

#include "codec/movie/PhMovieCodec.hpp"

#include <string>
#include <vector>

// A movie as numbered pictures, what editing and compositing programs take,
// with its sound beside them: "shot.####.png" writes shot.0000.png,
// shot.0001.png, ... and shot.wav. A name with no # gets ".####".
class PH_API PhImageSequenceCodec : public PhMovieCodecInterface {
public:
  const char *name() const override { return "Image Sequence"; }
  const std::vector<std::string> &extensions() const override;
  std::unique_ptr<PhMovieWriter> create(const std::filesystem::path &path,
                                        const PhMovieFormat &format,
                                        std::string &error) const override;

  // The file of frame `number`.
  static std::filesystem::path framePath(const std::filesystem::path &path,
                                         int64_t number);
  static std::filesystem::path soundPath(const std::filesystem::path &path);
};

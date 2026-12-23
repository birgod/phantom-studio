#pragma once

#include <codec/movie/PhMovieCodec.hpp>

#include <string>
#include <vector>

// A show rendered into an MP4 (H.264 and AAC): the file the Movie File output
// records, with every frame in it.
class PhMp4MovieCodec : public PhMovieCodecInterface {
public:
  const char *name() const override { return "MP4"; }
  const std::vector<std::string> &extensions() const override;
  bool accept(const std::filesystem::path &path, PhMovieFormat &format,
              std::string &error) const override;
  std::unique_ptr<PhMovieWriter> create(const std::filesystem::path &path,
                                        const PhMovieFormat &format,
                                        std::string &error) const override;
};

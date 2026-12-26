#pragma once

#include "codec/movie/PhMovieCodec.hpp"

#include <string>
#include <vector>

// ProRes in a QuickTime movie (.mov), what editing programs take: 4444 with
// its alpha for a see-through picture, the colour not scaled by it, and 422 HQ
// for any other. SDR, or PQ and HLG on BT.2020. The sound is 24-bit samples.
class PH_API PhProResCodec : public PhMovieCodecInterface {
public:
  const char *name() const override { return "ProRes"; }
  const std::vector<std::string> &extensions() const override;
  bool accept(const std::filesystem::path &path, PhMovieFormat &format,
              std::string &error) const override;
  std::unique_ptr<PhMovieWriter> create(const std::filesystem::path &path,
                                        const PhMovieFormat &format,
                                        std::string &error) const override;
};

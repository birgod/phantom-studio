#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for video files (PhMovieResource and derived): decode one
// frame near the start as the poster.
class PH_API PhMediaPreviewProvider : public PhPreviewProvider {
public:
  std::string surface() const override { return "video"; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;

  // Decode a representative frame (slightly in, to skip black lead-ins).
  // Shared with the video-texture provider, which resolves its media path
  // through resource refs first.
  static std::shared_ptr<PhImage>
  decodePosterFrame(const std::string &sourcePath);
};

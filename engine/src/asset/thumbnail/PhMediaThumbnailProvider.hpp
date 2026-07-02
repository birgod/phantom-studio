#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for video files (PhMediaSourceResource and derived): decode one
// frame near the start as the poster.
class PH_API PhMediaThumbnailProvider : public PhThumbnailProvider {
public:
  bool canHandle(const std::string &typeName) const override;
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;

  // Decode a representative frame (slightly in, to skip black lead-ins).
  // Shared with the video-texture provider, which resolves its media path
  // through resource refs first.
  static std::shared_ptr<PhImage>
  decodePosterFrame(const std::string &sourcePath);
};

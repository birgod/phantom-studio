#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for audio files (PhAudioClipResource and derived): render a
// min/max waveform strip.
class PH_API PhAudioThumbnailProvider : public PhThumbnailProvider {
public:
  bool canHandle(const std::string &typeName) const override;
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

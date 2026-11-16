#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for audio files (PhAudioClipResource and derived): render a
// min/max waveform strip.
class PH_API PhAudioPreviewProvider : public PhPreviewProvider {
public:
  std::string surface() const override { return "audio"; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

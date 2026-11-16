#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for image-file-backed textures (PhImageTextureResource and
// derived): decode via the engine image codecs.
class PH_API PhImagePreviewProvider : public PhPreviewProvider {
public:
  std::string surface() const override { return "image"; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for image-file-backed textures (PhImageTextureResource and
// derived): decode via the engine image codecs.
class PH_API PhImageThumbnailProvider : public PhThumbnailProvider {
public:
  bool canHandle(const std::string &typeName) const override;
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

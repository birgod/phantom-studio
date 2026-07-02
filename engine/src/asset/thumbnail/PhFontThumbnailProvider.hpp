#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for font files (PhFileFontResource and derived): rasterize an
// "Ag" specimen with a private face instance.
class PH_API PhFontThumbnailProvider : public PhThumbnailProvider {
public:
  bool canHandle(const std::string &typeName) const override;
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

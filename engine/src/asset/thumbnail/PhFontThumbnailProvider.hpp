#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for fonts (PhFontResource and derived): rasterize an "Ag"
// specimen. Runs on the main thread (needsMainThread) because it resolves the
// configured resource through the shared servers — system fonts store their
// face selection as instance data, so the raw source path is not a face file.
class PH_API PhFontThumbnailProvider : public PhThumbnailProvider {
public:
  bool canHandle(const PhAsset &asset) const override;
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

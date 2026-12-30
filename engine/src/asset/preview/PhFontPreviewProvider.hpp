#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for fonts (PhFontResource and derived): rasterize an "Ag"
// specimen, or "Aあ" where another font has the Japanese. Runs on the main
// thread (needsMainThread) because it resolves the configured resource through
// the shared servers — system fonts store their face selection as instance
// data, so the raw source path is not a face file.
class PH_API PhFontPreviewProvider : public PhPreviewProvider {
public:
  std::string surface() const override { return "font"; }
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails of SVG files (PhSvgResource), drawn from the file on the preview
// thread.
class PH_API PhSvgPreviewProvider : public PhPreviewProvider {
public:
  std::string surface() const override { return "image"; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

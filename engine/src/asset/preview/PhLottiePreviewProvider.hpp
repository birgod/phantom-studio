#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails of Lottie files (PhLottieResource): one moment of them, drawn
// from the file on the preview thread.
class PH_API PhLottiePreviewProvider : public PhPreviewProvider {
public:
  std::string surface() const override { return "image"; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

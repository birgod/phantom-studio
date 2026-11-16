#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// What a lens does, drawn: above, a square grid as it bends at the wide end;
// below, its field of view along the zoom, with what was measured marked. A
// point measured badly stands out as a kink, which a list of numbers hides.
class PH_API PhLensPreviewProvider : public PhPreviewProvider {
public:
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

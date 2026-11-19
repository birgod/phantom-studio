#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Animation clips, shown on the model they came with: the container a clip
// was published from (its tracks name that model's nodes). The still is the
// model posed at the clip's start, which is also where the editor's
// "animation" viewer starts before it plays. A clip of its own (.res) names no
// model, so it is not previewed.
class PH_API PhAnimationPreviewProvider : public PhPreviewProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAnimationPreviewProvider();
  ~PhAnimationPreviewProvider() override;
  std::string surface() const override { return "animation"; }
  uint32_t version() const override { return kPh3dPreviewVersion; }
  // The model is the container's published resources, owned by the main
  // thread.
  bool needsMainThread() const override { return true; }
  bool handles(const PhAsset &asset) const override;
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

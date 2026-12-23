#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Particles, as they are once the first are about to die
// (PhScene3dPreview::stillTime), which is also where the editor's "particles"
// viewer starts before it plays. Of a particle graph, what it makes of plain
// ones (PhScene3dPreview::openParticleGraph).
class PH_API PhParticlePreviewProvider : public PhPreviewProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhParticlePreviewProvider();
  ~PhParticlePreviewProvider() override;
  std::string surface() const override { return "particles"; }
  uint32_t version() const override { return kPh3dPreviewVersion; }
  // The asset is resolved through the shared servers.
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

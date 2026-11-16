#pragma once

#include "asset/preview/PhPreviewProvider.hpp"

// Thumbnails for media textures (PhMediaTextureResource): follow the texture's
// source ref to a movie file and decode a poster frame — no playback is
// started. A texture pointed at a live input has no still to show: a camera or
// a stream that nothing has opened is not showing anything yet, so there is no
// thumbnail rather than a wrong one. Runs on the main thread (needsMainThread)
// because the refs resolve through the shared servers.
class PH_API PhMediaTexturePreviewProvider : public PhPreviewProvider {
public:
  std::string surface() const override { return "texture"; }
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

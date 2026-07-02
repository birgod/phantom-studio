#pragma once

#include "PhThumbnailProvider.hpp"

// Thumbnails for video textures (PhVideoTextureResource and derived): follow
// the texture → player → media source refs to the video file and decode a
// poster frame — no playback is started. Runs on the main thread
// (needsMainThread) because the refs resolve through the shared servers.
class PH_API PhVideoTextureThumbnailProvider : public PhThumbnailProvider {
public:
  bool canHandle(const std::string &typeName) const override;
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &asset,
                                    const std::string &sourcePath,
                                    int size) override;
};

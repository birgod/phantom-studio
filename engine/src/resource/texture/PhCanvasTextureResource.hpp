#pragma once

#include "reflection/PhApi.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <atomic>
#include <cstdint>
#include <memory>

class PhGpuTexture;

/**
 * @brief A texture whose pixels are a canvas frame handed over from outside
 *
 * The renderer samples a PhTextureResource, and a canvas produces a GPU texture
 * — this is the adapter between them, so a layer can show another canvas.
 *
 * **Not an asset.** It has no reflected constructor and never appears in the
 * asset browser: it is created and owned by whoever publishes into it
 * (PhCanvasSourceLayerComponent), and it holds no reference of its own. That
 * matters because a resource is authored without a scene, so resource/ may not
 * look one up — the component does the looking and pushes the result here.
 *
 * Nothing is copied: what is published is the canvas's own texture, held by
 * shared_ptr so it stays alive while this shows it.
 */
class PH_API PhCanvasTextureResource : public PhTextureResource {
public:
  PhCanvasTextureResource();
  ~PhCanvasTextureResource() override;

  PhCanvasTextureResource(const PhCanvasTextureResource &) = delete;
  PhCanvasTextureResource &operator=(const PhCanvasTextureResource &) = delete;

  // Show this frame from now on. Null means the publisher went away, which
  // leaves nothing to show rather than the last frame frozen forever.
  //
  // `picture` tells it from the one before in the same texture
  // (PhPicturesShown::nextPicture), and a scene showing it is drawn again only
  // for another; 0 does not say, and then it is for every step.
  void publish(std::shared_ptr<PhGpuTexture> texture, uint64_t picture = 0);

  void prepareGpuResources() override;
  // A canvas draws whatever its scene draws, so it never stops changing.
  bool isLive() const override { return true; }
  bool isDrawnAnew() const override;
  bool isPremultiplied() const override { return true; }

private:
  std::atomic<uint64_t> _picture{0};
};

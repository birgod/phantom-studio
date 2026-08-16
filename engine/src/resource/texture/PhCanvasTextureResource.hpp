#pragma once

#include "PhApi.hpp"
#include "PhTextureResource.hpp"
#include <memory>

class PhGpuTexture;

/**
 * @brief A texture whose pixels are a canvas frame handed over from outside
 *
 * The renderer samples a PhTextureResource, and a canvas produces a GPU texture
 * — this is the adapter between them, so an output source can show one scene's
 * canvas in another scene.
 *
 * **Not an asset.** It has no reflected constructor and never appears in the
 * asset browser: it is created and owned by whoever publishes into it
 * (PhOutputSourceComponent2d), and it holds no reference of its own. That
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
  void publish(std::shared_ptr<PhGpuTexture> texture);

  void prepareGpuResources() override;
  // A canvas draws whatever its scene draws, so it never stops changing.
  bool isLive() const override { return true; }
};

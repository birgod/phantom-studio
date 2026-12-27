#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhGpuSampler;
class PhImage;
class PhRenderTextureResource;

// Marks its owning node as a 2D canvas (artboard). The node's size() is the
// canvas resolution and its transform places the canvas in scene space. The
// canvas owns a GPU texture (its "master frame"): the node's content subtree is
// rendered into it in canvas-local coordinates, independent of where the canvas
// sits in the scene. Consumers (editor viewport overview, external windows)
// present that texture.
class PH_API PhCanvasLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCanvasLayerComponent();
  ~PhCanvasLayerComponent() override;

  PhCanvasLayerComponent(const PhCanvasLayerComponent &) = delete;
  PhCanvasLayerComponent &operator=(const PhCanvasLayerComponent &) = delete;

  void setBackgroundColor(const PhColor &color);
  PhColor backgroundColor() const;

  // A new canvas is 1080p. Content has to be authored at some resolution, and
  // the one nobody has to explain is the one everything else already is.
  PhVector2f preferredLayerSize() const override;

  // A render texture this canvas's frame is copied into, so anything that
  // samples a texture -- a 3D material, another scene -- can show the canvas.
  // The copy is stretched to the texture's own size and converted to its
  // format; the canvas keeps rendering at its node size either way.
  void setTargetTexture(PhRef<PhRenderTextureResource> texture);
  PhRef<PhRenderTextureResource> targetTexture() const;

  // Copy the last rendered frame into the target texture, when the texture
  // does not hold it yet: a new frame since the last copy, another texture, or
  // the same texture rebuilt (resized, reformatted). render() calls this
  // itself; it is public so a frame left unchanged can still reach a target
  // rebuilt in the meantime without being drawn again. Must be called outside
  // a render pass, under the runtime GPU render lock.
  void writeTargetTexture(PhGpuCommandBuffer &cb);

  // Render the canvas content subtree into the owned GPU texture (transparent
  // clear, canvas-local ortho). Regenerates the mip chain. Recreates the
  // texture when the node size changes. Returns false when the GPU is
  // unavailable or the node has zero size.
  bool render(PhGpuCommandBuffer &cb);

  // Master frame texture/sampler (valid after a successful render()).
  PhGpuTexture *gpuTexture() const;
  PhGpuSampler *gpuSampler() const;
  // The same texture, shared. Whatever shows this canvas -- a device, another
  // canvas's layer -- holds one of these so the frame stays alive for as long
  // as it is being shown.
  std::shared_ptr<PhGpuTexture> sharedGpuTexture() const;

  // Render the canvas and return its master texture directly (zero-copy output
  // path: no readback). The texture is shared so it stays alive while a
  // main-thread sink presents it. Outputs the canvas size. Returns null on
  // failure. Must run under the runtime GPU render lock.
  std::shared_ptr<PhGpuTexture> renderToTexture(int &outWidth, int &outHeight);

  // The names of the layers drawn into it, each once.
  std::vector<std::string> coverNames() const;
  // How much of each point three of them are seen at, from the `first` of
  // coverNames() on: in red, green and blue, before what the canvas does to
  // all of its picture. Null when it could not be drawn. ⚠️ After render(), in
  // the same step; as large as the canvas, and until the next call.
  PhGpuTexture *renderCovers(PhGpuCommandBuffer &cb, size_t first);

  void onStop() override;

protected:
  void onLoad() override;
  void onUnload() override;
};

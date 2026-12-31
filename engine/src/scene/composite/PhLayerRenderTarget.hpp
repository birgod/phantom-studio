#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhLayer;
class PhScene;
namespace PhLayerPainter {
struct Covers;
}

// What a scene's 2D layers are drawn into (PhSceneColorMode): RGBA16F linear
// light for an HDR scene, RGBA8 for an SDR one of 8 bits, and what
// phSignalTargetFormat() says for any other SDR one and for no scene.
PH_API PhGpuTextureFormat phLayerTargetFormat(const PhScene *scene);

// An authored colour (a signal, as picked on screen) as a target of `format`
// holds it: decoded to linear light for a float one, as it is otherwise.
PH_API PhColor phColorForTarget(const PhColor &color,
                                PhGpuTextureFormat format);

// A texture that part of the 2D scene is drawn into, in the frame of one node
// whose rect covers the whole texture.
//
// What a canvas renders its content into, and what a switcher renders each
// branch into while it transitions. The two have to draw identically -- same
// order, same sample count, same pipelines -- or a branch would change the
// moment it went through a transition.
class PH_API PhLayerRenderTarget {
public:
  PhLayerRenderTarget();
  ~PhLayerRenderTarget();

  PhLayerRenderTarget(const PhLayerRenderTarget &) = delete;
  PhLayerRenderTarget &operator=(const PhLayerRenderTarget &) = delete;

  // (Re)create for this size, cleared to `clear` by every render. `mipmaps`
  // for a target that is shown minified (a canvas in a zoomed-out viewport);
  // regenerated after every render. The textures are built for the colour they
  // are cleared to, so a new one recreates them, like a new size does.
  // `clear` is authored (a straight signal) and converted for the format;
  // `format` is phLayerTargetFormat's, a new one recreating the textures too.
  bool ensure(int width, int height, bool mipmaps, const PhColor &clear,
              PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8);
  void reset();

  // Draw `nodes`, back to front, in `frame`'s space, over the colour given to
  // ensure(): each on its own, and a group (PhLayer::isDrawnAsOne) as one
  // picture. Runs the nodes' renderOffscreen2d first: a pass cannot be opened
  // inside another. With `covers`, how much there is of each instead
  // (PhLayerPainter::Covers).
  bool render(PhGpuCommandBuffer &cb, const PhLayer &frame,
              const std::vector<PhLayer *> &nodes,
              const PhLayerPainter::Covers *covers = nullptr);

  // What the textures were built as; RGBA8 before they are.
  PhGpuTextureFormat format() const;
  PhGpuTexture *texture() const;
  PhGpuSampler *sampler() const;
  std::shared_ptr<PhGpuTexture> sharedTexture() const;
  int width() const;
  int height() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// What drawing `parent`'s content means, back to front: a node before its
// children, later siblings over earlier ones (the bottom row in the outliner is
// in front). Stops at a node that is not shown, at a canvas (it has a frame of
// its own), at an editor-only node (see below), and below a node whose
// components draw its children themselves. What is open (a menu,
// PhLayerComponent::isOpen) is in front of all of it.
PH_API void phCollectDrawLayers(PhLayer *parent, std::vector<PhLayer *> &out);

// The same, starting with `node` itself.
PH_API void phCollectDrawLayerSubtree(PhLayer *node,
                                      std::vector<PhLayer *> &out);

// What a picture of `source` is made of, for another to work with. One that is
// hidden is drawn too: that is all there is to see of it.
PH_API void phCollectSourceLayers(PhLayer &source, std::vector<PhLayer *> &out);

// Whether a component of it is open (PhLayerComponent::isOpen).
PH_API bool phIsLayerOpen(const PhLayer &layer);

// What only the editor's view draws, under `root`: each shown EditorOnly node
// with its content, in tree order. Never drawn into a canvas -- and so never
// to an output -- an editor-only node (a drop preview, say) is drawn by the
// editor over the canvases, where it would land in them.
PH_API void phCollectEditorOnlyDrawLayers(PhLayer *root,
                                          std::vector<PhLayer *> &out);

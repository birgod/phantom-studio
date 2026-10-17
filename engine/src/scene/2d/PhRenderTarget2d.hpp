#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include <memory>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;
class PhNode2d;

// A texture that part of the 2D scene is drawn into, in the frame of one node
// whose rect covers the whole texture.
//
// What a canvas renders its content into, and what a switcher renders each
// branch into while it transitions. The two have to draw identically -- same
// order, same sample count, same pipelines -- or a branch would change the
// moment it went through a transition.
class PH_API PhRenderTarget2d {
public:
  PhRenderTarget2d();
  ~PhRenderTarget2d();

  PhRenderTarget2d(const PhRenderTarget2d &) = delete;
  PhRenderTarget2d &operator=(const PhRenderTarget2d &) = delete;

  // (Re)create for this size, cleared to `clear` by every render. `mipmaps`
  // for a target that is shown minified (a canvas in a zoomed-out viewport);
  // regenerated after every render. The textures are built for the colour they
  // are cleared to, so a new one recreates them, like a new size does.
  bool ensure(int width, int height, bool mipmaps, const PhColor &clear);
  void reset();

  // Draw `nodes`, back to front, in `frame`'s space, over the colour given to
  // ensure(). Runs the nodes' renderOffscreen2d first: a pass cannot be opened
  // inside this one.
  bool render(PhGpuCommandBuffer &cb, const PhNode2d &frame,
              const std::vector<PhNode2d *> &nodes);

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
// components draw its children themselves.
PH_API void phCollectDrawNodes2d(PhNode2d *parent,
                                 std::vector<PhNode2d *> &out);

// The same, starting with `node` itself.
PH_API void phCollectDrawSubtree2d(PhNode2d *node,
                                   std::vector<PhNode2d *> &out);

// What only the editor's view draws, under `root`: each shown EditorOnly node
// with its content, in tree order. Never drawn into a canvas -- and so never
// to an output -- an editor-only node (a drop preview, say) is drawn by the
// editor over the canvases, where it would land in them.
PH_API void phCollectEditorOnlyDrawNodes2d(PhNode2d *root,
                                           std::vector<PhNode2d *> &out);

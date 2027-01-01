#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVectorCanvas2d.hpp"

#include <cstdint>
#include <memory>
#include <span>

class PhGpuCommandBuffer;
class PhImage;
struct PhGpuColorTargetInfo;
struct PhGpuDepthStencilTargetInfo;

/**
 * @brief Draws a picture of paths (PhVectorCanvas2d) into a texture
 *
 * The stencil counts how often a path goes round a place, and what it is
 * filled with is then drawn wherever that says inside. So a path is never cut
 * into triangles that fit together, and may cross itself. MSAA smooths the
 * edges.
 *
 * The textures it draws layers on are shared by all of them in the process and
 * let go of when they have not been used for a while. The corners of what was
 * drawn last are this one's own.
 */
class PH_API PhVectorRenderer2d {
public:
  PhVectorRenderer2d();
  ~PhVectorRenderer2d();

  PhVectorRenderer2d(const PhVectorRenderer2d &) = delete;
  PhVectorRenderer2d &operator=(const PhVectorRenderer2d &) = delete;

  // Draws over all of `target`, a ColorTarget of the picture's size: RGBA8 for
  // one in Terms::Signal, RGBA16F for one in Terms::LinearLight. Its colours
  // become premultiplied, and transparent where nothing is drawn.
  // Outside of any pass. A sample count the GPU has not is the next lower one.
  // False when nothing was drawn: no device, another size or format.
  bool draw(PhGpuCommandBuffer &commands, const PhVectorCanvas2d &picture,
            PhGpuTexture &target,
            PhGpuSampleCount samples = PhGpuSampleCount::Count4);

  // Draws over what is there already, in a pass of its own on `onto`: a texture
  // of the picture's size and terms, drawn on with as many samples as it has.
  // Blends of layers see only what is in the picture. False when nothing was
  // done, and the pass was not begun.
  // With a `part` of the picture it is a texture of that size, for that alone.
  bool drawOver(PhGpuCommandBuffer &commands, const PhVectorCanvas2d &picture,
                const PhGpuColorTargetInfo &onto,
                const PhVectorCanvas2d::Box *part = nullptr);

  // As drawOver, but for several pictures in a pass that somebody else opens
  // and draws other things in between: a pass for each takes long. begin() is
  // outside of any pass, and gives the stencil to open it with
  // (stencilTarget), or none where nothing can be done. Then drawNext() for
  // each in turn, which leaves the scissor anywhere, and end() after the pass.
  // The pictures stay as they are until then.
  using Pictures = std::span<const PhVectorCanvas2d *const>;
  PhGpuTexture *begin(PhGpuCommandBuffer &commands, Pictures pictures,
                      PhGpuTexture &onto,
                      const PhVectorCanvas2d::Box *part = nullptr);
  void drawNext(PhGpuCommandBuffer &commands);
  void end();
  static PhGpuDepthStencilTargetInfo stencilTarget(PhGpuTexture *stencil);
  // The same stencil for a pass on `onto` without any pictures, where something
  // else needs one (PhShapeDraw2d::once). Null where there can be none.
  static PhGpuTexture *stencilFor(const PhGpuTexture &onto);
  // What is drawn in such a pass has to be made for. Unknown without a device.
  static PhGpuTextureFormat stencilFormat();

  // The picture read back from the GPU (RGBA8, straight), which waits for it.
  // Null when it was not drawn, as one in Terms::LinearLight is not. Under the
  // runtime GPU render lock.
  std::shared_ptr<PhImage> image(const PhVectorCanvas2d &picture);

  // Drops this one's GPU objects.
  void release();

  // Of the last draw: its render passes, and what the shared textures take up.
  struct Cost {
    uint32_t passes = 0;
    uint64_t sharedBytes = 0;
  };
  Cost lastCost() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

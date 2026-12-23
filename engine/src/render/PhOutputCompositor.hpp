#pragma once

#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEdgeBlend.hpp"
#include "render/PhOutputSignal.hpp"

#include <memory>
#include <optional>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;

// One source placed into a composited image. All rects are normalized (0..1):
// `src*` crops the source texture, `dst*` places it within the target.
struct PhOutputFeed {
  PhGpuTexture *texture = nullptr;
  float srcX = 0.0f, srcY = 0.0f, srcW = 1.0f, srcH = 1.0f;
  float dstX = 0.0f, dstY = 0.0f, dstW = 1.0f, dstH = 1.0f;
  PhEdgeBlend blend; // soft-edge blend, applied per layer
  PhOutputSignal signal = PhOutputSignal::Picture;
  // Whether the texture's colour is scaled by its coverage: a canvas's is, a
  // 3D camera's picture is not.
  bool premultiplied = true;
};

// Where a layer lands in a target, in target pixels: its dst cell, with the
// cropped source aspect-fit inside it.
struct PhOutputPlacement {
  float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

// Composites several cropped, placed, edge-blended layers into one colour
// target: clear once, then draw each layer aspect-fit into its dst cell.
//
// The technique knows nothing about where the image goes -- a window's
// swapchain, an offscreen texture bound for NDI / DeckLink, or a test's
// readback target are the same call. That is the whole reason it lives here and
// not in output/: an output picks a destination, it does not own how layers
// compose.
//
// Additive compositing over the clear, so overlapping edge-blended layers sum
// like overlapping projector light instead of the top one overwriting the seam.
class PH_API PhOutputCompositor {
public:
  PhOutputCompositor();
  ~PhOutputCompositor();

  PhOutputCompositor(const PhOutputCompositor &) = delete;
  PhOutputCompositor &operator=(const PhOutputCompositor &) = delete;

  // Composite `layers` into `target` (ColorTarget usage; a swapchain image
  // counts). Opens its own render pass, so call it outside one, and does not
  // submit -- the caller owns the command buffer's fate, which is what lets a
  // window present in the same submission.
  //
  // `output` is the signal the target carries (phOutputColorSpace), or linear
  // light for a float target. SDR is what a canvas holds, an HDR canvas toned
  // down to it. Light is that of a canvas as it is, an SDR one decoded. PQ and
  // HLG are encoded from light: an SDR canvas decoded so its white is reference
  // white, an HDR one as it is. For those the edge blend scales light rather
  // than signal, and the target wants 10 bits a channel (RGB10A2). Layers
  // add up as light where they overlap -- in a float accumulator the size of
  // the target, encoded once -- so edge-blended projectors meet at the light
  // either gives alone. The clear colour is an SDR one, decoded the same way.
  bool render(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &target,
              const std::vector<PhOutputFeed> &layers,
              const PhColor &clearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f),
              const PhColorSpace &output = {});

  // Where `layer`, whose source is sourceWidth x sourceHeight, is drawn in a
  // target of targetWidth x targetHeight. What render() draws into, and what
  // turns a point on the target back into a point of the source (a click on
  // an output window). Nothing when the layer would draw nothing.
  static std::optional<PhOutputPlacement>
  placement(const PhOutputFeed &layer, float sourceWidth, float sourceHeight,
            float targetWidth, float targetHeight);

  // Release GPU resources. Must run before the device (or a claimed window)
  // goes away.
  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

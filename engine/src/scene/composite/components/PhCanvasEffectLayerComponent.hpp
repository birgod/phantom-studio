#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhLayerShaderComponent.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;

/**
 * @brief Draws a whole canvas once more, through a layer shader
 *
 * On a canvas's node: the graph's Picture is all the canvas shows, its
 * background too -- text and shapes with it, which have no picture of their own
 * for a graph to work on. As many as one likes, each working on what the one
 * before it on the node came to; a glow (PhGlowLayerComponent) is of what the
 * last did.
 *
 * What an effect leaves see-through shows the background's colour again on a
 * canvas that cannot be seen through, and nothing on one that can: an effect
 * does not make holes in what an output shows.
 *
 * One whose graph has no shader changes nothing.
 */
class PH_API PhCanvasEffectLayerComponent : public PhLayerShaderComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCanvasEffectLayerComponent();
  ~PhCanvasEffectLayerComponent() override;

  PhCanvasEffectLayerComponent(const PhCanvasEffectLayerComponent &) = delete;
  PhCanvasEffectLayerComponent &
  operator=(const PhCanvasEffectLayerComponent &) = delete;

  // Draws `canvas` into `target`, both premultiplied and of one size and
  // format, over what target is cleared to. False when it did not: target is
  // nothing to go on with then. Opens render passes, so call it outside one.
  // `shown`: an output may still be reading what target held.
  bool render(PhGpuCommandBuffer &cb, PhGpuTexture &canvas,
              PhGpuTexture &target, bool shown);

protected:
  void onStop() override;
};

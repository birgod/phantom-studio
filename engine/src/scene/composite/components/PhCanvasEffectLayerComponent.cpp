#include "scene/composite/components/PhCanvasEffectLayerComponent.hpp"

#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhColorConvertBlit.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "scene/PhSceneMeta.hpp"

struct PhCanvasEffectLayerComponent::Impl {
  PhShape2d shape = PhShape2d::rect();
  PhShapeRenderer2d renderer;
  std::unique_ptr<PhGpuSampler> sampler;
};

PhCanvasEffectLayerComponent::PhCanvasEffectLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhCanvasEffectLayerComponent::~PhCanvasEffectLayerComponent() = default;

bool PhCanvasEffectLayerComponent::render(PhGpuCommandBuffer &cb,
                                          PhGpuTexture &canvas,
                                          PhGpuTexture &target, bool shown) {
  auto material = newMaterial();
  if (!material)
    return false;
  if (!_impl->sampler)
    _impl->sampler = PhColorConvertBlit::newSampler();
  if (!_impl->sampler)
    return false;
  drawFrame(cb, std::move(material),
            {.texture = &canvas,
             .sampler = _impl->sampler.get(),
             .premultiplied = true});

  PhGpuColorTargetInfo color;
  color.texture = &target;
  color.clear = true;
  color.clearColor = target.clearColor();
  color.store = true;
  // Another texture behind it then, as PhLayerRenderTarget::render has it. Not
  // otherwise: each frame on its way would take one more.
  color.cycle = shown;
  if (!cb.beginRenderPass(&color, 1, nullptr))
    return false;

  PhShapeDraw2d draw;
  draw.shape = &_impl->shape;
  draw.material = &*framed();
  // The unit square over all of it.
  draw.mvp(0, 0) = 2.0f;
  draw.mvp(1, 1) = 2.0f;
  draw.mvp(0, 3) = -1.0f;
  draw.mvp(1, 3) = -1.0f;
  draw.texture = &canvas;
  draw.sampler = _impl->sampler.get();
  draw.premultiplied = true;
  draw.colorFormat = target.format();
  // Its edges are the canvas's: nothing there to smooth.
  draw.sampleCount = PhGpuSampleCount::Count1;
  const bool drawn = _impl->renderer.draw(cb, draw);
  cb.endRenderPass();
  return drawn;
}

void PhCanvasEffectLayerComponent::onStop() {
  PhLayerShaderComponent::onStop();
  _impl->renderer.release();
  _impl->sampler.reset();
}

PH_REGISTRATION {
  PhType<PhCanvasEffectLayerComponent>("CanvasEffectLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerShaderComponent>()
      .typeMeta(PhMeta::RequiresComponents, "CanvasLayerComponent")
      .typeMeta(PhMeta::Description,
                "Draws this whole canvas, its text and shapes too, through a "
                "layer shader of the project: the graph's Picture is the "
                "canvas. Several work one after the other, in their order "
                "here, and a glow comes after them all.");
}

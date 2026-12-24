#include "scene/composite/PhCanvasFinish.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPictureMix.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/components/PhBlurLayerComponent.hpp"
#include "scene/composite/components/PhCanvasEffectLayerComponent.hpp"
#include "scene/composite/components/PhGlowLayerComponent.hpp"

#include <array>
#include <utility>
#include <vector>

struct PhCanvasFinish::Impl {
  // The canvas as its layers draw it.
  PhLayerRenderTarget drawn;
  // What an effect draws into while there is more to come: one is read while
  // the other is drawn into.
  std::array<std::unique_ptr<PhGpuTexture>, 2> between;

  PhGpuTexture *ensureBetween(size_t index, const PhGpuTexture &like,
                              const PhColor &clear);
};

// One texture as large as `like`, and of its format.
PhGpuTexture *PhCanvasFinish::Impl::ensureBetween(size_t index,
                                                  const PhGpuTexture &like,
                                                  const PhColor &clear) {
  auto &texture = between[index];
  if (texture && texture->isValid() && texture->width() == like.width() &&
      texture->height() == like.height() &&
      texture->format() == like.format() && texture->clearColor() == clear)
    return texture.get();
  texture.reset();
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gpu || !gpu->device())
    return nullptr;
  auto made = gpu->device()->newTexture();
  made->setType(PhGpuTextureType::Texture2D);
  made->setFormat(like.format());
  made->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  made->setSize(like.width(), like.height());
  made->setMipLevels(1);
  made->setClearColor(clear);
  if (!made->create())
    return nullptr;
  texture = std::move(made);
  return texture.get();
}

PhCanvasFinish::PhCanvasFinish() : _impl(std::make_unique<Impl>()) {}
PhCanvasFinish::~PhCanvasFinish() = default;

void PhCanvasFinish::reset() {
  _impl->drawn.reset();
  for (auto &texture : _impl->between)
    texture.reset();
}

bool PhCanvasFinish::render(PhGpuCommandBuffer &cb, const PhLayer &canvas,
                            const std::vector<PhLayer *> &nodes,
                            const PhColor &background,
                            PhLayerRenderTarget &target) {
  // One of the two.
  struct Work {
    PhCanvasEffectLayerComponent *effect = nullptr;
    const PhBlurLayerComponent *blur = nullptr;
  };
  std::vector<Work> effects;
  for (auto *component : canvas.allComponents()) {
    if (!component || !component->isEnabled())
      continue;
    if (auto *effect = dynamic_cast<PhCanvasEffectLayerComponent *>(component))
      effects.push_back({.effect = effect});
    else if (auto *blur = dynamic_cast<PhBlurLayerComponent *>(component);
             blur && blur->radius() > 0.0f)
      effects.push_back({.blur = blur});
  }
  auto *glow = canvas.getEnabledComponent<PhGlowLayerComponent>();
  if (glow && !glow->glows())
    glow = nullptr;
  if (effects.empty() && !glow) {
    reset();
    return target.render(cb, canvas, nodes);
  }

  PhGpuTexture *whole = target.texture();
  if (!whole ||
      !_impl->drawn.ensure(target.width(), target.height(), /*mipmaps=*/false,
                           background, target.format()) ||
      !_impl->drawn.render(cb, canvas, nodes))
    return false;

  // What an effect leaves see-through shows the background, if that covers
  // what is behind it. ⚠️ One that covers it by half is in the picture already,
  // and would be there twice.
  const PhColor under = background.a >= 1.0f ? whole->clearColor()
                                             : PhColor(0.0f, 0.0f, 0.0f, 0.0f);
  const bool straightInto = !glow && whole->clearColor() == under;
  PhGpuTexture *picture = _impl->drawn.texture();
  for (size_t i = 0; i < effects.size(); ++i) {
    PhGpuTexture *into =
        straightInto && i + 1 == effects.size()
            ? whole
            : _impl->ensureBetween(picture == _impl->between[0].get() ? 1 : 0,
                                   *whole, under);
    // One that cannot draw is left out.
    if (!into)
      continue;
    const auto &[effect, blur] = effects[i];
    if (effect ? effect->render(cb, *picture, *into, into == whole)
               : PhPictureMix::blur(cb, *picture, *into, blur->sigma()))
      picture = into;
  }

  if (glow) {
    if (!glow->render(cb, *picture, *whole))
      return false;
  } else if (picture != whole) {
    cb.blitTexture(*picture, *whole, 0, 0, target.width(), target.height(),
                   whole->clearColor());
  }
  if (whole->mipLevels() > 1)
    cb.generateMipmaps(*whole);
  return true;
}

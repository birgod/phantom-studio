#include "PhRendererLayerComponent.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuTexture.hpp"
#include "PhLayer.hpp"
#include "PhMaterial2d.hpp"
#include "PhMaterialProvider2d.hpp"
#include "PhReflection.hpp"
#include "PhSceneComposite.hpp"
#include "PhShape2d.hpp"
#include "PhShapeProvider2d.hpp"
#include "PhShapeRenderer2d.hpp"
#include "PhSpriteMaterial2d.hpp"
#include "PhTextureProvider2d.hpp"
#include "PhTextureResource.hpp"

struct PhRendererLayerComponent::Impl {
  PhSpriteMaterial2d defaultMaterial;   // used when no material provider
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f}; // universal colour modulation
  BlendMode blendMode = BlendMode::Normal;
  PhShape2d defaultShape = PhShape2d::rect();
  PhShapeRenderer2d renderer;
};

PhRendererLayerComponent::PhRendererLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhRendererLayerComponent::~PhRendererLayerComponent() = default;

void PhRendererLayerComponent::setTint(const PhColor &tint) {
  if (_impl->tint == tint)
    return;
  _impl->tint = tint;
  notifyPropertyChanged("tint");
}
PhColor PhRendererLayerComponent::getTint() const { return _impl->tint; }

void PhRendererLayerComponent::setBlendMode(BlendMode mode) {
  if (_impl->blendMode == mode)
    return;
  _impl->blendMode = mode;
  notifyPropertyChanged("blendMode");
}
PhRendererLayerComponent::BlendMode
PhRendererLayerComponent::getBlendMode() const {
  return _impl->blendMode;
}

PhVector2f PhRendererLayerComponent::preferredLayerSize() const {
  auto *node = getLayer();
  auto *parent = node ? node->getParent() : nullptr;
  return parent ? parent->size() : PhVector2f{0.0f, 0.0f};
}

bool PhRendererLayerComponent::hasLiveContent() const {
  auto *node = getLayer();
  if (!node)
    return false;
  auto *tp = node->getEnabledComponent<PhTextureProvider2d>();
  auto *tex = tp ? tp->texture() : nullptr;
  return tex && tex->isLive();
}

void PhRendererLayerComponent::onUpdateContent() {
  auto *node = getLayer();
  if (!node)
    return;
  auto *tp = node->getEnabledComponent<PhTextureProvider2d>();
  auto *tex = tp ? tp->texture() : nullptr;
  if (!tex)
    return;
  tex->update();

  // Take the content's size -- the first time it is known, and again whenever
  // it becomes something else (a different movie, a camera that renegotiated).
  //
  // Only while nobody has chosen a size. That is what stops it fighting a hand
  // resize, and what stops it overwriting a restored scene when the media
  // finally loads a second after the file opened.
  //
  // The cropped size, so a crop keeps the picture's scale: the whole frame at
  // that size would stretch what is left of it.
  auto *gpu = tex->getGpuTexture();
  if (!gpu || !gpu->isValid())
    return;
  const PhRectf source = tp->sourceRect();
  const PhVector2f content{static_cast<float>(gpu->width()) * source.width(),
                           static_cast<float>(gpu->height()) * source.height()};
  if (content.x() > 0.0f && content.y() > 0.0f)
    node->setSizeIfUnauthored(content);
}

void PhRendererLayerComponent::render2d(PhGpuCommandBuffer &cb,
                                        const PhMatrix4f &ortho) {
  auto *node = getLayer();
  if (!node)
    return;

  auto *tp = node->getEnabledComponent<PhTextureProvider2d>();

  // A shape provider with nothing to draw draws nothing -- a text with no font
  // yet, a vector shape with no points. Only a renderer with no provider at all
  // is the plain quad; filling it in for an empty shape put a solid block where
  // the text was going to be.
  auto *sp = node->getEnabledComponent<PhShapeProvider2d>();
  const PhShape2d *shape = sp ? sp->shape() : &_impl->defaultShape;
  if (!shape || shape->empty())
    return;

  auto *mp = node->getEnabledComponent<PhMaterialProvider2d>();
  PhMaterial2d *material =
      (mp && mp->material()) ? mp->material() : &_impl->defaultMaterial;
  PhTextureResource *tex = material->textureResource();
  const bool materialTexture = tex != nullptr;
  if (!tex)
    tex = tp ? tp->texture() : nullptr;

  // Flip belongs to an authored texture source. Generated material data has
  // its own UV convention and must not inherit a neighbouring source's flip.
  PhShapeDraw2d draw;
  draw.shape = shape;
  draw.material = material;
  draw.flipHorizontal = !materialTexture && tp && tp->flipHorizontal();
  draw.flipVertical = !materialTexture && tp && tp->flipVertical();
  draw.source = !materialTexture && tp ? tp->sourceRect()
                                       : PhRectf(0.0f, 0.0f, 1.0f, 1.0f);

  // A source with no picture yet draws nothing. Only a renderer with no source
  // at all falls back to its tint alone.
  if (tex && material->usesTexture()) {
    draw.texture = tex->getGpuTexture();
    draw.sampler = tex->getGpuSampler();
  }
  const bool hasTexture = draw.texture && draw.texture->isValid() &&
                          draw.sampler && draw.sampler->isValid();
  if (!hasTexture && tp && material->showsSourceTexture())
    return;

  draw.mvp = ortho * node->getRenderMatrix();
  // A letterboxed source fills only part of the default rect. A shape
  // provider's geometry is its own, as its UVs are (see the flips above).
  if (!sp && !materialTexture && tp) {
    const PhRectf content = tp->contentRect();
    PhMatrix4f place = PhMatrix4f::Identity();
    place(0, 0) = content.width();
    place(1, 1) = content.height();
    place(0, 3) = content.x();
    place(1, 3) = content.y();
    draw.mvp = draw.mvp * place;
  }
  draw.blend = _impl->blendMode;
  draw.tint = _impl->tint;
  draw.opacity = node->opacity();
  _impl->renderer.draw(cb, draw);
}

void PhRendererLayerComponent::onStop() { _impl->renderer.release(); }

PH_REGISTRATION {
  PhType<PhRendererLayerComponent>("RendererLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Renderer")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .type_meta(PhMeta::Unique, true)
      .property(
          "tint", [](const PhRendererLayerComponent &r) { return r.getTint(); },
          [](PhRendererLayerComponent &r, const PhColor &v) { r.setTint(v); })
      .begin_enum<PhRendererLayerComponent::BlendMode>("Renderer2dBlendMode")
      .value("Normal", PhRendererLayerComponent::BlendMode::Normal)
      .value("Additive", PhRendererLayerComponent::BlendMode::Additive)
      .value("Multiply", PhRendererLayerComponent::BlendMode::Multiply)
      .end_enum()
      .property(
          "blendMode",
          [](const PhRendererLayerComponent &r) {
            return static_cast<int>(r.getBlendMode());
          },
          [](PhRendererLayerComponent &r, int v) {
            r.setBlendMode(static_cast<PhRendererLayerComponent::BlendMode>(v));
          })
      .meta(PhMeta::Enum, "Renderer2dBlendMode");
}

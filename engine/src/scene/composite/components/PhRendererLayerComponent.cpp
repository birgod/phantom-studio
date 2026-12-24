#include "scene/composite/components/PhRendererLayerComponent.hpp"

#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhMaterial2d.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "render/PhSpriteMaterial2d.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

struct PhRendererLayerComponent::Impl {
  PhSpriteMaterial2d defaultMaterial;   // used when no material provider
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f}; // universal colour modulation
  BlendMode blendMode = BlendMode::Normal;
  PhShape2d defaultShape = PhShape2d::rect();
  PhShapeRenderer2d renderer;
  // Its own, so that the two shapes are not sent anew each frame.
  PhShapeRenderer2d overlayRenderer;

  void drawContent(const PhLayer &node, PhGpuCommandBuffer &cb,
                   const PhMatrix4f &ortho, PhGpuTextureFormat colorFormat);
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
PhColor PhRendererLayerComponent::tint() const { return _impl->tint; }

void PhRendererLayerComponent::setBlendMode(BlendMode mode) {
  if (_impl->blendMode == mode)
    return;
  _impl->blendMode = mode;
  notifyPropertyChanged("blendMode");
}
PhRendererLayerComponent::BlendMode
PhRendererLayerComponent::blendMode() const {
  return _impl->blendMode;
}

PhVector2f PhRendererLayerComponent::preferredLayerSize() const {
  auto *node = layer();
  auto *parent = node ? node->parent() : nullptr;
  return parent ? parent->size() : PhVector2f{0.0f, 0.0f};
}

bool PhRendererLayerComponent::hasLiveContent() const {
  auto *node = layer();
  if (!node)
    return false;
  auto *tp = node->getEnabledComponent<PhTextureProvider2d>();
  auto *tex = tp ? tp->providedTexture() : nullptr;
  return tex && tex->isLive();
}

void PhRendererLayerComponent::onUpdateContent() {
  auto *node = layer();
  if (!node)
    return;
  auto *tp = node->getEnabledComponent<PhTextureProvider2d>();
  auto *tex = tp ? tp->providedTexture() : nullptr;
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
  auto *gpu = tex->gpuTexture();
  if (!gpu || !gpu->isValid())
    return;
  const PhRectf whole = tp->wholeRect();
  const PhVector2f content{static_cast<float>(gpu->width()) * whole.width(),
                           static_cast<float>(gpu->height()) * whole.height()};
  if (content.x() > 0.0f && content.y() > 0.0f)
    node->setSizeIfUnauthored(content);
}

bool PhRendererLayerComponent::drawPaths2d(PhVectorCanvas2d &canvas,
                                           const PhMatrix4f &toPixels) {
  auto *node = layer();
  auto *shape = node ? node->getEnabledComponent<PhShapeProvider2d>() : nullptr;
  if (!shape)
    return false;
  // One in the material of another component is a mesh.
  if (auto *material = node->getEnabledComponent<PhMaterialProvider2d>();
      dynamic_cast<const void *>(material) != dynamic_cast<const void *>(shape))
    return false;
  const PhMatrix4f m = toPixels * node->renderMatrix();
  return shape->drawPaths(
      canvas, {m(0, 0), m(1, 0), m(0, 1), m(1, 1), m(0, 3), m(1, 3)},
      {_impl->tint, node->drawnOpacity(), _impl->blendMode});
}

void PhRendererLayerComponent::render2d(PhGpuCommandBuffer &cb,
                                        const PhMatrix4f &ortho,
                                        PhGpuTextureFormat colorFormat) {
  auto *node = layer();
  if (!node)
    return;
  _impl->drawContent(*node, cb, ortho, colorFormat);

  auto *sp = node->getEnabledComponent<PhShapeProvider2d>();
  const auto overlay = sp ? sp->overlay() : PhShapeProvider2d::Overlay{};
  if (!overlay.shape || !overlay.material)
    return;
  PhShapeDraw2d draw;
  draw.shape = overlay.shape;
  draw.material = overlay.material;
  draw.mvp = ortho * node->renderMatrix();
  draw.blend = _impl->blendMode;
  draw.tint = _impl->tint;
  draw.opacity = node->drawnOpacity();
  draw.colorFormat = colorFormat;
  _impl->overlayRenderer.draw(cb, draw);
}

void PhRendererLayerComponent::Impl::drawContent(
    const PhLayer &node, PhGpuCommandBuffer &cb, const PhMatrix4f &ortho,
    PhGpuTextureFormat colorFormat) {
  auto *tp = node.getEnabledComponent<PhTextureProvider2d>();

  // A shape provider with nothing to draw draws nothing -- a text with no font
  // yet, a vector shape with no points. Only a renderer with no provider at all
  // is the plain quad; filling it in for an empty shape put a solid block where
  // the text was going to be.
  auto *sp = node.getEnabledComponent<PhShapeProvider2d>();
  const PhShape2d *shape = sp ? sp->shape() : &defaultShape;
  if (!shape || shape->empty())
    return;

  auto *mp = node.getEnabledComponent<PhMaterialProvider2d>();
  PhMaterial2d *material =
      (mp && mp->material()) ? mp->material() : &defaultMaterial;
  PhTextureResource *tex = material->textureResource();
  const bool materialTexture = tex != nullptr;
  if (!tex)
    tex = tp ? tp->providedTexture() : nullptr;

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
  PhGpuTexture *picture = tex ? tex->gpuTexture() : nullptr;
  PhGpuSampler *sampler = tex ? tex->gpuSampler() : nullptr;
  const bool hasPicture =
      picture && picture->isValid() && sampler && sampler->isValid();
  if (!hasPicture && tp && material->showsSourceTexture())
    return;
  if (hasPicture && material->usesTexture()) {
    draw.texture = picture;
    draw.sampler = sampler;
    draw.premultiplied = tex->isPremultiplied();
  }

  draw.mvp = ortho * node.renderMatrix();
  // A letterboxed source fills only part of the default rect. A shape
  // provider's geometry is its own, as its UVs are (see the flips above).
  if (!sp && !materialTexture && tp) {
    const PhRectf content = tp->contentRect();
    PhMatrix4f place = PhMatrix4f::Identity();
    place(0, 0) = content.width();
    place(1, 1) = content.height();
    place(0, 3) = content.x();
    // Said from the top; the rect goes up from the bottom.
    place(1, 3) = 1.0f - content.y() - content.height();
    draw.mvp = draw.mvp * place;
  }
  draw.blend = blendMode;
  draw.tint = tint;
  draw.opacity = node.drawnOpacity();
  draw.colorFormat = colorFormat;
  renderer.draw(cb, draw);
}

void PhRendererLayerComponent::onStop() {
  _impl->renderer.release();
  _impl->overlayRenderer.release();
}

PH_REGISTRATION {
  PhType<PhRendererLayerComponent>("RendererLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Renderer")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::Unique)
      .property("tint", &PhRendererLayerComponent::tint,
                &PhRendererLayerComponent::setTint)
      .beginEnum<PhRendererLayerComponent::BlendMode>("Renderer2dBlendMode")
      .value("Normal", PhRendererLayerComponent::BlendMode::Normal)
      .value("Additive", PhRendererLayerComponent::BlendMode::Additive)
      .value("Multiply", PhRendererLayerComponent::BlendMode::Multiply)
      .endEnum()
      .property("blendMode", &PhRendererLayerComponent::blendMode,
                &PhRendererLayerComponent::setBlendMode);
}

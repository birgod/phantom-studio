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

#include <algorithm>
#include <cmath>
#include <memory>
#include <span>
#include <typeinfo>
#include <utility>
#include <vector>

namespace {

// The first enabled ones on a layer, and whose they are.
struct Beside {
  PhShapeProvider2d *shape = nullptr;
  PhMaterialProvider2d *material = nullptr;
  PhTextureProvider2d *texture = nullptr;
  const PhLayerComponent *shapeOn = nullptr, *materialOn = nullptr;

  // What is to be drawn as paths. One in the material of another component is
  // a mesh.
  const PhShapeProvider2d *paths() const {
    return shape && shapeOn == materialOn && shape->isPaths() ? shape : nullptr;
  }
};

// What each component of a layer provides. ⚠️ Remembered: every frame asks
// several times, and a dynamic_cast to what is not there takes the longest.
class Providers {
public:
  Beside of(const PhLayer &layer) {
    Beside found;
    size_t next = 0;
    for (PhLayerComponent *component : layer.eachComponent()) {
      if (next == _known.size())
        _known.emplace_back();
      Known &known = _known[next++];
      // Another one may be where one was that is gone.
      if (const std::type_info &type = typeid(*component);
          known.component != component || known.type != &type)
        known = {component, &type, dynamic_cast<PhShapeProvider2d *>(component),
                 dynamic_cast<PhMaterialProvider2d *>(component),
                 dynamic_cast<PhTextureProvider2d *>(component)};
      if (!component->isEnabled())
        continue;
      if (known.shape && !found.shape) {
        found.shape = known.shape;
        found.shapeOn = component;
      }
      if (known.material && !found.material) {
        found.material = known.material;
        found.materialOn = component;
      }
      if (known.texture && !found.texture)
        found.texture = known.texture;
    }
    _known.resize(next);
    return found;
  }

private:
  struct Known {
    const PhLayerComponent *component = nullptr;
    const std::type_info *type = nullptr;
    PhShapeProvider2d *shape = nullptr;
    PhMaterialProvider2d *material = nullptr;
    PhTextureProvider2d *texture = nullptr;
  };
  std::vector<Known> _known;
};

} // namespace

struct PhRendererLayerComponent::Impl {
  PhSpriteMaterial2d defaultMaterial;   // used when no material provider
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f}; // universal colour modulation
  BlendMode blendMode = BlendMode::Normal;
  PhShape2d defaultShape = PhShape2d::rect();
  PhShapeRenderer2d renderer;
  // One each, so that no shape is sent anew each frame.
  std::vector<std::unique_ptr<PhShapeRenderer2d>> overlayRenderers;
  Providers providers;

  // What there is to draw of a layer, but for where and into what. Without a
  // shape it is nothing.
  PhShapeDraw2d content(const PhLayer &node, const Beside &beside);
  PhShapeDraw2d overlay(const PhLayer &node,
                        const PhShapeProvider2d::Overlay &over) const;
  // Of one with that look.
  static bool isOnce(const PhShapeDraw2d &look,
                     const PhShapeProvider2d::Overlay &over) {
    using Overlaps = PhShapeProvider2d::Overlay::Overlaps;
    return over.overlaps == Overlaps::First ||
           (over.overlaps == Overlaps::FirstIfFaded &&
            (look.opacity < 1.0f || look.tint.a < 1.0f ||
             look.blend != PhBlendMode2d::Normal));
  }
  PhShapeRenderer2d &overlayRenderer(size_t index);
  PhShapeDraw2d look(const PhLayer &node) const;
  // All of it, back to front, each with what draws it.
  std::vector<std::pair<PhShapeRenderer2d *, PhShapeDraw2d>>
  all(const PhLayer &node);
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
  return tex && tex->isDrawnAnew();
}

void PhRendererLayerComponent::onUpdateContent() {
  auto *node = layer();
  if (!node)
    return;
  auto *tp = _impl->providers.of(*node).texture;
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

void PhRendererLayerComponent::upload2d(PhGpuUploads &uploads) {
  auto *node = layer();
  // The plain rect is sent once, whenever that is.
  const Beside beside = node ? _impl->providers.of(*node) : Beside{};
  auto *sp = beside.shape;
  if (!sp || beside.paths())
    return;
  // Asked first: most stay as they are.
  if (const auto *shape = sp->shape(); shape && !_impl->renderer.has(*shape))
    _impl->renderer.upload(uploads, _impl->content(*node, beside));
  const auto overlays = sp->overlays();
  for (size_t i = 0; i < overlays.size(); ++i)
    if (auto &renderer = _impl->overlayRenderer(i);
        !renderer.has(*overlays[i].shape))
      renderer.upload(uploads, _impl->overlay(*node, overlays[i]));
}
bool PhRendererLayerComponent::wantsStencil2d() {
  auto *node = layer();
  const auto *shape = node ? _impl->providers.of(*node).shape : nullptr;
  return shape &&
         std::ranges::any_of(shape->overlays(),
                             [look = _impl->look(*node)](const auto &over) {
                               return Impl::isOnce(look, over);
                             });
}
bool PhRendererLayerComponent::drawPaths2d(PhVectorCanvas2d &canvas,
                                           const PhMatrix4f &toPixels) {
  auto *node = layer();
  auto *shape = node ? _impl->providers.of(*node).paths() : nullptr;
  if (!shape)
    return false;
  const PhMatrix4f m = toPixels * node->renderMatrix();
  shape->drawPaths(canvas,
                   {m(0, 0), m(1, 0), m(0, 1), m(1, 1), m(0, 3), m(1, 3)},
                   {_impl->tint, node->drawnOpacity(), _impl->blendMode});
  return true;
}

void PhRendererLayerComponent::render2d(PhGpuCommandBuffer &cb,
                                        const PhMatrix4f &ortho,
                                        PhGpuTextureFormat colorFormat) {
  auto *node = layer();
  if (!node)
    return;
  for (auto &[renderer, what] : _impl->all(*node)) {
    what.mvp = ortho * what.mvp;
    what.colorFormat = colorFormat;
    renderer->draw(cb, what);
  }
}

// No material moves the corners of a shape but by its matrix.
std::optional<PhRectf>
PhRendererLayerComponent::drawnWithin2d(const PhMatrix4f &toPixels) {
  auto *node = layer();
  if (!node)
    return PhRectf();
  std::optional<PhRectf> within;
  for (const auto &[renderer, what] : _impl->all(*node)) {
    const PhMatrix4f m = toPixels * what.mvp;
    const PhRectf bounds = renderer->boundsOf(*what.shape);
    for (const float x : {bounds.min().x(), bounds.max().x()})
      for (const float y : {bounds.min().y(), bounds.max().y()}) {
        const PhVector2f at(m(0, 0) * x + m(0, 1) * y + m(0, 3),
                            m(1, 0) * x + m(1, 1) * y + m(1, 3));
        if (!std::isfinite(at.x()) || !std::isfinite(at.y()))
          return std::nullopt;
        if (!within) {
          within = PhRectf::fromMinMax(at, at);
          continue;
        }
        const PhVector2f least = within->min(), most = within->max();
        within = PhRectf::fromMinMax(
            {std::min(least.x(), at.x()), std::min(least.y(), at.y())},
            {std::max(most.x(), at.x()), std::max(most.y(), at.y())});
      }
  }
  return within ? within : PhRectf();
}

std::vector<std::pair<PhShapeRenderer2d *, PhShapeDraw2d>>
PhRendererLayerComponent::Impl::all(const PhLayer &node) {
  const Beside beside = providers.of(node);
  auto *sp = beside.shape;
  const auto overlays =
      sp ? sp->overlays() : std::span<const PhShapeProvider2d::Overlay>{};
  // What lies over what in one of them, and then the next over all of it.
  std::vector<std::pair<PhShapeRenderer2d *, PhShapeDraw2d>> once;
  once.reserve(overlays.size() + 1);
  const auto add = [&](PhShapeRenderer2d &by, PhShapeDraw2d what) {
    if (what.shape)
      once.emplace_back(&by, std::move(what));
  };
  size_t next = 0;
  for (; next < overlays.size() && overlays[next].under; ++next)
    add(overlayRenderer(next), overlay(node, overlays[next]));
  add(renderer, content(node, beside));
  for (; next < overlays.size(); ++next)
    add(overlayRenderer(next), overlay(node, overlays[next]));
  const auto copies =
      sp ? sp->copies() : std::span<const PhShapeProvider2d::Copy>{};
  if (copies.empty())
    return once;
  std::vector<std::pair<PhShapeRenderer2d *, PhShapeDraw2d>> made;
  made.reserve(once.size() * copies.size());
  for (const PhShapeProvider2d::Copy &copy : copies) {
    if (!(copy.opacity > 0.0f))
      continue;
    const PhVectorTransform &m = copy.places;
    PhMatrix4f places = PhMatrix4f::Identity();
    places(0, 0) = m[0];
    places(1, 0) = m[1];
    places(0, 1) = m[2];
    places(1, 1) = m[3];
    places(0, 3) = m[4];
    places(1, 3) = m[5];
    for (const auto &[by, what] : once) {
      auto &placed = made.emplace_back(by, what).second;
      placed.mvp = what.mvp * places;
      placed.opacity *= copy.opacity;
    }
  }
  return made;
}
PhShapeDraw2d PhRendererLayerComponent::Impl::look(const PhLayer &node) const {
  PhShapeDraw2d draw;
  draw.mvp = node.renderMatrix();
  draw.blend = blendMode;
  draw.tint = tint;
  draw.opacity = node.drawnOpacity();
  return draw;
}

PhShapeRenderer2d &
PhRendererLayerComponent::Impl::overlayRenderer(size_t index) {
  while (overlayRenderers.size() <= index)
    overlayRenderers.push_back(std::make_unique<PhShapeRenderer2d>());
  return *overlayRenderers[index];
}

PhShapeDraw2d PhRendererLayerComponent::Impl::overlay(
    const PhLayer &node, const PhShapeProvider2d::Overlay &over) const {
  PhShapeDraw2d draw = look(node);
  draw.shape = over.shape;
  draw.material = over.material;
  draw.once = isOnce(draw, over);
  PhTextureResource *texture = over.material->textureResource();
  PhGpuTexture *picture = texture ? texture->gpuTexture() : nullptr;
  PhGpuSampler *sampler = texture ? texture->gpuSampler() : nullptr;
  if (picture && picture->isValid() && sampler && sampler->isValid()) {
    draw.texture = picture;
    draw.sampler = sampler;
    draw.premultiplied = texture->isPremultiplied();
  }
  return draw;
}

PhShapeDraw2d PhRendererLayerComponent::Impl::content(const PhLayer &node,
                                                      const Beside &beside) {
  auto *tp = beside.texture;

  // A shape provider with nothing to draw draws nothing -- a text with no font
  // yet, a vector shape with no points. Only a renderer with no provider at all
  // is the plain quad; filling it in for an empty shape put a solid block where
  // the text was going to be.
  auto *sp = beside.shape;
  const PhShape2d *shape = sp ? sp->shape() : &defaultShape;
  if (!shape || shape->empty())
    return {};

  auto *mp = beside.material;
  PhMaterial2d *material =
      (mp && mp->material()) ? mp->material() : &defaultMaterial;
  PhTextureResource *tex = material->textureResource();
  const bool materialTexture = tex != nullptr;
  if (!tex)
    tex = tp ? tp->providedTexture() : nullptr;

  // Flip belongs to an authored texture source. Generated material data has
  // its own UV convention and must not inherit a neighbouring source's flip.
  PhShapeDraw2d draw = look(node);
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
    return {};
  if (hasPicture && material->usesTexture()) {
    draw.texture = picture;
    draw.sampler = sampler;
    draw.premultiplied = tex->isPremultiplied();
  }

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
  return draw;
}
void PhRendererLayerComponent::onStop() {
  _impl->renderer.release();
  _impl->overlayRenderers.clear();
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

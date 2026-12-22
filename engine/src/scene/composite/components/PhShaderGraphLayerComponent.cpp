#include "scene/composite/components/PhShaderGraphLayerComponent.hpp"

#include "graph/PhShaderGraphCompiler.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhSpriteMaterial2d.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <optional>
#include <utility>

namespace {

// What there is to see before the graph has a shader: the picture. The plain
// sprite would fill a node without one with its tint.
class PictureMaterial : public PhSpriteMaterial2d {
public:
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override {
    return PhSpriteMaterial2d::fragmentUniform(hasTexture ? opacity : 0.0f,
                                               hasTexture, tint);
  }
};

// The material, told what the layer shows of its picture: as
// PhRendererLayerComponent draws it.
std::optional<PhGraphMaterial2d>
placed(std::optional<PhGraphMaterial2d> material, const PhLayer *node) {
  const auto *source =
      node ? node->getEnabledComponent<PhTextureProvider2d>() : nullptr;
  if (!material || !source)
    return material;
  material->source = source->sourceRect();
  material->flipHorizontal = source->flipHorizontal();
  material->flipVertical = source->flipVertical();
  if (!node->getEnabledComponent<PhShapeProvider2d>()) {
    const PhRectf content = source->contentRect();
    material->size = PhVector2f(material->size.x() * content.width(),
                                material->size.y() * content.height());
  }
  return material;
}

} // namespace

struct PhShaderGraphLayerComponent::Impl {
  mutable PictureMaterial picture;
  // Of the draw being made: the graph may get another shader at any moment.
  mutable std::optional<PhGraphMaterial2d> drawn;
  // The step the passes were last drawn in.
  uint64_t framedEpoch = 0;
};

PhShaderGraphLayerComponent::PhShaderGraphLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhShaderGraphLayerComponent::~PhShaderGraphLayerComponent() = default;

PhMaterial2d *PhShaderGraphLayerComponent::material() const {
  _impl->drawn = placed(newMaterial(), layer());
  // Drawn already, before the pass this is drawn in was opened.
  if (_impl->drawn && !_impl->drawn->program()->passes.empty() && framed())
    _impl->drawn = framed();
  if (!_impl->drawn)
    return &_impl->picture;
  return &*_impl->drawn;
}

void PhShaderGraphLayerComponent::renderOffscreen2d(PhGpuCommandBuffer &cb) {
  auto *node = layer();
  const auto *scene =
      node ? dynamic_cast<const PhSceneComposite *>(node->scene()) : nullptr;
  auto material = placed(newMaterial(), node);
  // Once a step, like a canvas: every view of it shows the same.
  if (scene && framed() && material &&
      framed()->program() == material->program() &&
      _impl->framedEpoch == scene->renderEpoch())
    return;
  _impl->framedEpoch = scene ? scene->renderEpoch() : 0;

  PhGraphPasses::Picture picture;
  if (node && material && !material->program()->passes.empty()) {
    if (auto *source = node->getEnabledComponent<PhTextureProvider2d>()) {
      // One that has its picture ready only now, whichever of the two comes
      // first on the node.
      if (auto *component = dynamic_cast<PhLayerComponent *>(source))
        component->renderOffscreen2d(cb);
      if (auto *texture = source->providedTexture())
        picture = {.texture = texture->gpuTexture(),
                   .sampler = texture->gpuSampler(),
                   .premultiplied = texture->isPremultiplied()};
    }
  }
  drawFrame(cb, std::move(material), picture);
}

void PhShaderGraphLayerComponent::onStop() {
  PhLayerShaderComponent::onStop();
  _impl->drawn.reset();
}

PH_REGISTRATION {
  PhType<PhShaderGraphLayerComponent>("ShaderGraphLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerShaderComponent>()
      .typeMeta(PhMeta::NodePreset, "Shader Graph")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::ExclusiveRoles,
                phExclusiveRoles(PhMaterialProvider2d::Role))
      .typeMeta(PhMeta::Description,
                "Draws the layer with a layer shader of the project: the graph "
                "works on the layer's picture, or makes one where there is "
                "none, and this sets the values and textures it names.");
}

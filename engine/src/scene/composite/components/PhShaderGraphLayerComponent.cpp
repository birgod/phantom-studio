#include "scene/composite/components/PhShaderGraphLayerComponent.hpp"

#include "graph/PhShaderGraphCompiler.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhGraphMaterial2d.hpp"
#include "render/PhSpriteMaterial2d.hpp"
#include "resource/graph/PhLayerShaderResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <optional>
#include <utility>

namespace {

using Program = PhShaderGraphProgram;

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

} // namespace

struct PhShaderGraphLayerComponent::Impl {
  PhShaderGraphInputs inputs;

  mutable PictureMaterial picture;
  // Of the draw being made: the graph may get another shader at any moment.
  mutable std::optional<PhGraphMaterial2d> drawn;

  // The shader hasLiveContent last found, and the one a step was drawn for.
  // ⚠️ A step is for what was found, not for what there is by then: one that
  // comes between the question and the step would never be asked about.
  mutable std::shared_ptr<const Program> found;
  std::shared_ptr<const Program> shown;
};

PhShaderGraphLayerComponent::PhShaderGraphLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhShaderGraphLayerComponent::~PhShaderGraphLayerComponent() = default;

PhRef<PhLayerShaderResource> PhShaderGraphLayerComponent::graph() const {
  return std::dynamic_pointer_cast<PhLayerShaderResource>(
      _impl->inputs.graph());
}

void PhShaderGraphLayerComponent::setGraph(PhRef<PhLayerShaderResource> graph) {
  if (!_impl->inputs.setGraph(graph.shared()))
    return;
  notifyPropertyChanged("graph");
  // What there is to set comes from the graph.
  notifyPropertyChanged("parameters");
  notifyPropertyChanged("textures");
}

const PhVariant &PhShaderGraphLayerComponent::values() const {
  return _impl->inputs.values();
}

void PhShaderGraphLayerComponent::setValues(const PhVariant &values) {
  _impl->inputs.setValues(values);
  notifyPropertyChanged("values");
}

void PhShaderGraphLayerComponent::setValue(const std::string &name,
                                           const PhVariant &value) {
  _impl->inputs.setValue(name, value);
  notifyPropertyChanged("values");
}

PhShaderGraphLayerComponent::Textures
PhShaderGraphLayerComponent::textures() const {
  return _impl->inputs.textures();
}

void PhShaderGraphLayerComponent::setTextures(const Textures &textures) {
  _impl->inputs.setTextures(textures);
  notifyPropertyChanged("textures");
}

void PhShaderGraphLayerComponent::setTexture(
    const std::string &name, std::shared_ptr<PhTextureResource> texture) {
  _impl->inputs.setTexture(name, std::move(texture));
  notifyPropertyChanged("textures");
}

PhVariant PhShaderGraphLayerComponent::parameters() const {
  return _impl->inputs.parameters();
}

bool PhShaderGraphLayerComponent::hasLiveContent() const {
  const auto given = _impl->inputs.given();
  _impl->found = given->program();
  return _impl->found != _impl->shown || given->isLive();
}

void PhShaderGraphLayerComponent::onUpdateContent() {
  _impl->shown = _impl->found;
  _impl->inputs.given()->updateTextures();
}

PhMaterial2d *PhShaderGraphLayerComponent::material() const {
  auto given = _impl->inputs.given();
  auto program = given->program();
  if (!program || program->shading != Program::Shading::Layer)
    return &_impl->picture;

  auto &material = _impl->drawn.emplace(std::move(program), std::move(given));
  const auto *node = layer();
  if (!node)
    return &material;
  material.size = node->size();
  if (const auto *scene = node->scene())
    material.time = scene->contentTime();
  if (const auto *source = node->getEnabledComponent<PhTextureProvider2d>()) {
    // As PhRendererLayerComponent draws it.
    material.source = source->sourceRect();
    material.flipHorizontal = source->flipHorizontal();
    material.flipVertical = source->flipVertical();
    if (!node->getEnabledComponent<PhShapeProvider2d>()) {
      const PhRectf content = source->contentRect();
      material.size = PhVector2f(material.size.x() * content.width(),
                                 material.size.y() * content.height());
    }
  }
  return &material;
}

PH_REGISTRATION {
  PhType<PhShaderGraphLayerComponent>("ShaderGraphLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Shader Graph")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::ExclusiveRoles,
                phExclusiveRoles(PhMaterialProvider2d::Role))
      .typeMeta(PhMeta::Description,
                "Draws the layer with a layer shader of the project: the graph "
                "works on the layer's picture, or makes one where there is "
                "none, and this sets the values and textures it names.")
      .property("graph", &PhShaderGraphLayerComponent::graph,
                &PhShaderGraphLayerComponent::setGraph)
      .meta(PhMeta::Description, "The layer shader it is drawn with.")
      .property("values", &PhShaderGraphLayerComponent::values,
                &PhShaderGraphLayerComponent::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "An object by the names the graph gives its values: a number, or "
            "a list of them for a vector or a colour (as seen on screen, 0 to "
            "1). One left out has the graph's own default.")
      .property("textures", &PhShaderGraphLayerComponent::textures,
                &PhShaderGraphLayerComponent::setTextures)
      .meta(PhMeta::Description,
            "The textures the graph names, by those names.")
      .readOnlyProperty("parameters", &PhShaderGraphLayerComponent::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values the graph has: a list of {name, type, description, "
            "default}.")
      .method("setValue", &PhShaderGraphLayerComponent::setValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set one value; no value is the graph's own default again.")
      .method("setTexture", &PhShaderGraphLayerComponent::setTexture)
      .params({"name", "texture"});
}

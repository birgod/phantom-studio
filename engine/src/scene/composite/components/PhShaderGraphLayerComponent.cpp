#include "scene/composite/components/PhShaderGraphLayerComponent.hpp"

#include "gpu/PhGpuTexture.hpp"
#include "graph/PhShaderGraphCompiler.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhGraphMaterial2d.hpp"
#include "render/PhGraphPasses.hpp"
#include "render/PhSpriteMaterial2d.hpp"
#include "resource/graph/PhLayerShaderResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace {

using Program = PhShaderGraphProgram;

// The longest a frame is said to take, in seconds. After a pause, or a while
// out of sight, what moves by it goes on from where it was, not far from there.
constexpr double kLongestFrame = 0.1;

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

  // What the passes were last drawn for, and in which step. The layer is drawn
  // with this, not with what the graph has by then: that shader would read
  // passes that are another's.
  std::optional<PhGraphMaterial2d> framed;
  std::unique_ptr<PhGraphPasses> passes;
  uint64_t framedEpoch = 0;
  // The moment of the frame last drawn, and how long after the one before it
  // that was. ⚠️ A frame is a moment, not a draw: a capture draws one of them
  // again, and that is no step further for what goes on from frame to frame.
  std::optional<double> frame;
  double frameTime = 0.0;

  // Whether `moment` is another frame than the last.
  bool beginFrame(double moment) {
    if (frame == moment)
      return false;
    frameTime = frame ? std::clamp(moment - *frame, 0.0, kLongestFrame) : 0.0;
    frame = moment;
    return true;
  }
  void forgetFrames() {
    frame.reset();
    frameTime = 0.0;
    framed.reset();
    if (passes)
      passes->forget();
  }

  static std::optional<PhGraphMaterial2d>
  materialFor(const PhLayer *node, std::shared_ptr<const Program> program,
              std::shared_ptr<const PhShaderGraphInputs::Given> given);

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
  reset();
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

// None while the graph has no shader a layer can be drawn with.
std::optional<PhGraphMaterial2d> PhShaderGraphLayerComponent::Impl::materialFor(
    const PhLayer *node, std::shared_ptr<const Program> program,
    std::shared_ptr<const PhShaderGraphInputs::Given> given) {
  if (!program || program->shading != Program::Shading::Layer)
    return std::nullopt;
  PhGraphMaterial2d material(std::move(program), std::move(given));
  if (!node)
    return material;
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
  return material;
}

PhMaterial2d *PhShaderGraphLayerComponent::material() const {
  auto given = _impl->inputs.given();
  auto program = given->program();
  // Drawn already, before the pass this is drawn in was opened.
  if (program && !program->passes.empty() && _impl->framed) {
    _impl->drawn = _impl->framed;
  } else {
    _impl->drawn =
        Impl::materialFor(layer(), std::move(program), std::move(given));
    if (_impl->drawn)
      _impl->drawn->frameTime = _impl->frameTime;
  }
  if (!_impl->drawn)
    return &_impl->picture;
  return &*_impl->drawn;
}

void PhShaderGraphLayerComponent::renderOffscreen2d(PhGpuCommandBuffer &cb) {
  auto *node = layer();
  auto given = _impl->inputs.given();
  auto program = given->program();
  const auto *scene =
      node ? dynamic_cast<const PhSceneComposite *>(node->scene()) : nullptr;
  // Once a step, like a canvas: every view of it shows the same.
  if (scene && _impl->framed && _impl->framed->program() == program &&
      _impl->framedEpoch == scene->renderEpoch())
    return;
  _impl->framed = Impl::materialFor(node, std::move(program), std::move(given));
  _impl->framedEpoch = scene ? scene->renderEpoch() : 0;
  const bool nextFrame = _impl->beginFrame(scene ? scene->contentTime() : 0.0);
  if (!_impl->framed || _impl->framed->program()->passes.empty()) {
    _impl->passes.reset();
    return;
  }

  PhGraphPasses::Picture picture;
  if (auto *source = node->getEnabledComponent<PhTextureProvider2d>()) {
    // One that has its picture ready only now, whichever of the two comes first
    // on the node.
    if (auto *component = dynamic_cast<PhLayerComponent *>(source))
      component->renderOffscreen2d(cb);
    if (auto *texture = source->providedTexture())
      picture = {.texture = texture->gpuTexture(),
                 .sampler = texture->gpuSampler(),
                 .premultiplied = texture->isPremultiplied()};
  }
  _impl->framed->pictureLinear =
      picture.texture && phHoldsLinearLight(picture.texture->format());
  if (!_impl->passes)
    _impl->passes = std::make_unique<PhGraphPasses>();
  _impl->framed->passes = _impl->passes.get();
  _impl->framed->frameTime = _impl->frameTime;
  _impl->passes->render(cb, *_impl->framed, picture, nextFrame);
}

void PhShaderGraphLayerComponent::reset() { _impl->forgetFrames(); }

void PhShaderGraphLayerComponent::onStart() {
  PhLayerComponent::onStart();
  reset();
}

void PhShaderGraphLayerComponent::onStop() {
  PhLayerComponent::onStop();
  reset();
  _impl->drawn.reset();
  _impl->passes.reset();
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
      .params({"name", "texture"})
      .method("reset", &PhShaderGraphLayerComponent::reset)
      .meta(PhMeta::ComponentAction, "Reset")
      .meta(PhMeta::Description,
            "Forget the frames before: a graph with a Feedback node starts "
            "over from nothing.");
}

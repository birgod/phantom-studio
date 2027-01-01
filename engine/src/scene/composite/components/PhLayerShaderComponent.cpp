#include "scene/composite/components/PhLayerShaderComponent.hpp"

#include "asset/PhAssetMeta.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "graph/PhShaderGraphCompiler.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "resource/graph/PhLayerShaderResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"

#include <algorithm>
#include <utility>

namespace {

using Program = PhShaderGraphProgram;

// The longest a frame is said to take, in seconds. After a pause, or a while
// out of sight, what moves by it goes on from where it was, not far from there.
constexpr double kLongestFrame = 0.1;

} // namespace

struct PhLayerShaderComponent::Impl {
  PhShaderGraphInputs inputs;

  // What the passes were last drawn for.
  std::optional<PhGraphMaterial2d> framed;
  std::unique_ptr<PhGraphPasses> passes;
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

  // The shader hasLiveContent last found, and the one a step was drawn for.
  // ⚠️ A step is for what was found, not for what there is by then: one that
  // comes between the question and the step would never be asked about.
  mutable std::shared_ptr<const Program> found;
  std::shared_ptr<const Program> shown;
  // Likewise the lookup tables: one may be read anew at any moment, too.
  mutable PhShaderGraphInputs::Tables foundTables;
  PhShaderGraphInputs::Tables shownTables;
};

PhLayerShaderComponent::PhLayerShaderComponent()
    : _impl(std::make_unique<Impl>()) {}
PhLayerShaderComponent::~PhLayerShaderComponent() = default;

PhRef<PhLayerShaderResource> PhLayerShaderComponent::graph() const {
  return std::dynamic_pointer_cast<PhLayerShaderResource>(
      _impl->inputs.graph());
}

void PhLayerShaderComponent::setGraph(PhRef<PhLayerShaderResource> graph) {
  if (!_impl->inputs.setGraph(graph.shared()))
    return;
  reset();
  notifyPropertyChanged("graph");
  // What there is to set comes from the graph.
  notifyPropertyChanged("parameters");
  notifyPropertyChanged("textures");
  notifyPropertyChanged("luts");
}

const PhVariant &PhLayerShaderComponent::values() const {
  return _impl->inputs.values();
}

void PhLayerShaderComponent::setValues(const PhVariant &values) {
  _impl->inputs.setValues(values);
  notifyPropertyChanged("values");
}

void PhLayerShaderComponent::setValue(const std::string &name,
                                      const PhVariant &value) {
  _impl->inputs.setValue(name, value);
  notifyPropertyChanged("values");
}

PhLayerShaderComponent::Textures PhLayerShaderComponent::textures() const {
  return _impl->inputs.textures();
}

void PhLayerShaderComponent::setTextures(const Textures &textures) {
  _impl->inputs.setTextures(textures);
  notifyPropertyChanged("textures");
}

void PhLayerShaderComponent::setTexture(
    const std::string &name, std::shared_ptr<PhTextureResource> texture) {
  _impl->inputs.setTexture(name, std::move(texture));
  notifyPropertyChanged("textures");
}

PhLayerShaderComponent::Luts PhLayerShaderComponent::luts() const {
  return _impl->inputs.luts();
}

void PhLayerShaderComponent::setLuts(const Luts &luts) {
  _impl->inputs.setLuts(luts);
  notifyPropertyChanged("luts");
}

void PhLayerShaderComponent::setLut(const std::string &name,
                                    std::shared_ptr<PhColorLutResource> lut) {
  _impl->inputs.setLut(name, std::move(lut));
  notifyPropertyChanged("luts");
}

bool PhLayerShaderComponent::hasLuts() const { return _impl->inputs.hasLuts(); }

PhVariant PhLayerShaderComponent::parameters() const {
  return _impl->inputs.parameters();
}

bool PhLayerShaderComponent::hasLiveContent() const {
  const auto given = _impl->inputs.given();
  _impl->found = given->program();
  _impl->foundTables = given->tables;
  return _impl->found != _impl->shown ||
         _impl->foundTables != _impl->shownTables || given->isDrawnAnew();
}

void PhLayerShaderComponent::onUpdateContent() {
  _impl->shown = _impl->found;
  _impl->shownTables = _impl->foundTables;
  _impl->inputs.given()->updateTextures();
}

std::optional<PhGraphMaterial2d> PhLayerShaderComponent::newMaterial() const {
  auto given = _impl->inputs.given();
  auto program = given->program();
  if (!program || program->shading != Program::Shading::Layer)
    return std::nullopt;
  PhGraphMaterial2d material(std::move(program), std::move(given));
  material.frameTime = _impl->frameTime;
  if (const auto *node = layer()) {
    material.size = node->size();
    if (const auto *scene = node->scene())
      material.time = scene->contentTime();
  }
  return material;
}

void PhLayerShaderComponent::drawFrame(
    PhGpuCommandBuffer &cb, std::optional<PhGraphMaterial2d> material,
    const PhGraphPasses::Picture &picture) {
  const auto *node = layer();
  const auto *scene = node ? node->scene() : nullptr;
  const bool nextFrame = _impl->beginFrame(scene ? scene->contentTime() : 0.0);
  _impl->framed = std::move(material);
  if (!_impl->framed)
    return _impl->passes.reset();
  _impl->framed->frameTime = _impl->frameTime;
  if (_impl->framed->program()->passes.empty())
    return _impl->passes.reset();

  _impl->framed->pictureLinear =
      picture.texture && phHoldsLinearLight(picture.texture->format());
  if (!_impl->passes)
    _impl->passes = std::make_unique<PhGraphPasses>();
  _impl->framed->passes = _impl->passes.get();
  _impl->passes->render(cb, *_impl->framed, picture, nextFrame);
}

const std::optional<PhGraphMaterial2d> &PhLayerShaderComponent::framed() const {
  return _impl->framed;
}

double PhLayerShaderComponent::frameTime() const { return _impl->frameTime; }

void PhLayerShaderComponent::reset() { _impl->forgetFrames(); }

void PhLayerShaderComponent::onStart() {
  PhLayerComponent::onStart();
  reset();
}

void PhLayerShaderComponent::onStop() {
  PhLayerComponent::onStop();
  reset();
  _impl->passes.reset();
}

PH_REGISTRATION {
  PhType<PhLayerShaderComponent>("LayerShaderComponent")
      .module("SceneComposite")
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::Description,
                "What draws with a layer shader of the project, and sets the "
                "values and textures it names.")
      .property("graph", &PhLayerShaderComponent::graph,
                &PhLayerShaderComponent::setGraph)
      .meta(PhMeta::Description, "The layer shader it is drawn with.")
      .property("values", &PhLayerShaderComponent::values,
                &PhLayerShaderComponent::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "An object by the names the graph gives its values: a number, or "
            "a list of them for a vector or a colour (as seen on screen, 0 to "
            "1). One left out has the graph's own default.")
      .property("textures", &PhLayerShaderComponent::textures,
                &PhLayerShaderComponent::setTextures)
      .meta(PhMeta::PictureUse, "Any")
      .meta(PhMeta::Description,
            "The textures the graph names, by those names.")
      .property("luts", &PhLayerShaderComponent::luts,
                &PhLayerShaderComponent::setLuts)
      .meta(PhMeta::EditorVisibleWhen, "hasLuts")
      .meta(PhMeta::Description,
            "The colour lookup tables the graph names, by those names.")
      .readOnlyProperty("hasLuts", &PhLayerShaderComponent::hasLuts)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("parameters", &PhLayerShaderComponent::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values the graph has: a list of {name, type, description, "
            "default}.")
      .method("setValue", &PhLayerShaderComponent::setValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set one value; no value is the graph's own default again.")
      .method("setTexture", &PhLayerShaderComponent::setTexture)
      .params({"name", "texture"})
      .method("setLut", &PhLayerShaderComponent::setLut)
      .params({"name", "lut"})
      .method("reset", &PhLayerShaderComponent::reset)
      .meta(PhMeta::ComponentAction, "Reset")
      .meta(PhMeta::Description,
            "Forget the frames before: a graph with a Feedback node starts "
            "over from nothing.");
}

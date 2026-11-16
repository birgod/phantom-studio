#include "scene/composite/components/PhCanvasSourceLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/texture/PhCanvasTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"

#include <unordered_map>
#include <vector>

struct PhCanvasSourceLayerComponent::Impl {
  std::string sourceCanvas;

  // The canvas's frame arrives here. Not an asset: it exists only to give the
  // renderer something of the type it expects.
  std::shared_ptr<PhCanvasTextureResource> canvasTexture;
};

PhCanvasSourceLayerComponent::PhCanvasSourceLayerComponent()
    : _impl(std::make_unique<Impl>()) {}

PhCanvasSourceLayerComponent::~PhCanvasSourceLayerComponent() = default;

void PhCanvasSourceLayerComponent::setSourceCanvas(
    const std::string &canvasId) {
  if (_impl->sourceCanvas == canvasId)
    return;
  _impl->sourceCanvas = canvasId;
  if (_impl->canvasTexture)
    _impl->canvasTexture->publish(nullptr);
  notifyPropertyChanged("sourceCanvas");
}

const std::string &PhCanvasSourceLayerComponent::getSourceCanvas() const {
  return _impl->sourceCanvas;
}

PhLayer *PhCanvasSourceLayerComponent::sourceCanvasLayer() const {
  const std::string &ref = _impl->sourceCanvas;
  auto *node = getLayer();
  auto *scene =
      node ? dynamic_cast<PhSceneComposite *>(node->getScene()) : nullptr;
  if (ref.empty() || !scene)
    return nullptr;
  if (auto *canvas = scene->findCanvasById(ref))
    return canvas;

  // A name, from a scene saved before canvases were referred to by id. Never
  // the canvas this layer is drawn into: a layer cannot show that one, so of
  // two canvases sharing the name it is never the one that was meant -- and
  // being first in the hierarchy is exactly how it used to win.
  const PhLayer *own = PhSceneComposite::enclosingCanvas(node);
  for (auto *canvas : scene->getCanvases())
    if (canvas != own && canvas->getName() == ref)
      return canvas;
  return nullptr;
}

void PhCanvasSourceLayerComponent::adoptCanvasId() {
  auto *canvas = sourceCanvasLayer();
  if (!canvas || canvas->getId() == _impl->sourceCanvas)
    return;
  _impl->sourceCanvas = canvas->getId();
  notifyPropertyChanged("sourceCanvas");
}

std::string PhCanvasSourceLayerComponent::getSourceCanvasOptions() const {
  // The leading blank is the empty id, meaning "nothing selected".
  std::string options;
  auto *node = getLayer();
  auto *scene =
      node ? dynamic_cast<PhSceneComposite *>(node->getScene()) : nullptr;
  if (!scene)
    return options;
  const std::vector<PhLayer *> canvases = scene->getCanvases();
  std::unordered_map<std::string, int> nameCount;
  for (auto *canvas : canvases)
    ++nameCount[canvas->getName()];

  const PhLayer *own = PhSceneComposite::enclosingCanvas(node);
  for (auto *candidate : canvases) {
    if (own && (candidate == own || scene->canvasShows(candidate, own)))
      continue;
    // Counted over every canvas, the one this layer is in included: a name
    // shared with it is the case that has to be told apart.
    std::string label = candidate->getName();
    if (nameCount[label] > 1) {
      const PhVector2f size = candidate->size();
      label += " (" + std::to_string(static_cast<int>(size.x())) + "x" +
               std::to_string(static_cast<int>(size.y())) + ")";
    }
    options += "\n" + candidate->getId() + "\t" + label;
  }
  return options;
}

PhTextureResource *PhCanvasSourceLayerComponent::texture() const {
  return _impl->sourceCanvas.empty() ? nullptr : _impl->canvasTexture.get();
}

void PhCanvasSourceLayerComponent::onUpdateContent() {
  auto clear = [this] {
    if (_impl->canvasTexture)
      _impl->canvasTexture->publish(nullptr);
  };
  if (_impl->sourceCanvas.empty())
    return clear();

  // A canvas named before this step (an older scene, a script) gets its id
  // now that it can be found.
  adoptCanvasId();

  // Both ends are in this scene, so there is no runtime to cross and no render
  // request to place: find the node and take what it drew. SceneComposite
  // renders a canvas after the canvases it shows, so what is taken here is this
  // step's.
  auto *node = getLayer();
  auto *scene =
      node ? dynamic_cast<PhSceneComposite *>(node->getScene()) : nullptr;
  PhLayer *source = sourceCanvasLayer();
  auto *canvas =
      source ? source->getComponent<PhCanvasLayerComponent>() : nullptr;
  if (!canvas)
    return clear();
  if (const PhLayer *own = PhSceneComposite::enclosingCanvas(node);
      own && (source == own || scene->canvasShows(source, own)))
    return clear();

  if (!_impl->canvasTexture) {
    _impl->canvasTexture = std::make_shared<PhCanvasTextureResource>();
    _impl->canvasTexture->enable();
  }
  _impl->canvasTexture->publish(canvas->getSharedGpuTexture());
}

// The scene's nodes all exist by now, so a name saved by an older scene can be
// resolved and replaced on the spot.
void PhCanvasSourceLayerComponent::onLoad() { adoptCanvasId(); }

void PhCanvasSourceLayerComponent::onUnload() {
  if (_impl->canvasTexture)
    _impl->canvasTexture->publish(nullptr);
}

PH_REGISTRATION {
  PhType<PhCanvasSourceLayerComponent>("CanvasSourceLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Canvas Source")
      .type_meta(PhMeta::PresetCategory, "Output")
      .type_meta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .method("getSourceCanvasOptions",
              &PhCanvasSourceLayerComponent::getSourceCanvasOptions)
      .property("sourceCanvas", &PhCanvasSourceLayerComponent::getSourceCanvas,
                &PhCanvasSourceLayerComponent::setSourceCanvas)
      // An object reference, picked from (and dropped from) the canvases that
      // fit -- the options method says which.
      .meta(PhMeta::Ref, "object")
      .meta("options_method", "getSourceCanvasOptions");
}

#include "PhCanvasSourceComponent2d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhCanvasTextureResource.hpp"
#include "PhComponentRules.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhScene2d.hpp"
#include <unordered_map>
#include <vector>

struct PhCanvasSourceComponent2d::Impl {
  std::string sourceCanvas;

  // The canvas's frame arrives here. Not an asset: it exists only to give the
  // renderer something of the type it expects.
  std::shared_ptr<PhCanvasTextureResource> canvasTexture;
};

PhCanvasSourceComponent2d::PhCanvasSourceComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhCanvasSourceComponent2d::~PhCanvasSourceComponent2d() = default;

void PhCanvasSourceComponent2d::setSourceCanvas(const std::string &canvasId) {
  if (_impl->sourceCanvas == canvasId)
    return;
  _impl->sourceCanvas = canvasId;
  if (_impl->canvasTexture)
    _impl->canvasTexture->publish(nullptr);
  notifyPropertyChanged("sourceCanvas");
}

const std::string &PhCanvasSourceComponent2d::getSourceCanvas() const {
  return _impl->sourceCanvas;
}

PhNode2d *PhCanvasSourceComponent2d::sourceCanvasNode() const {
  const std::string &ref = _impl->sourceCanvas;
  auto *node = getNode();
  auto *scene = node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
  if (ref.empty() || !scene)
    return nullptr;
  if (auto *canvas = scene->findCanvasById(ref))
    return canvas;

  // A name, from a scene saved before canvases were referred to by id. Never
  // the canvas this layer is drawn into: a layer cannot show that one, so of
  // two canvases sharing the name it is never the one that was meant -- and
  // being first in the hierarchy is exactly how it used to win.
  const PhNode2d *own = PhScene2d::enclosingCanvas(node);
  for (auto *canvas : scene->getCanvases())
    if (canvas != own && canvas->getName() == ref)
      return canvas;
  return nullptr;
}

void PhCanvasSourceComponent2d::adoptCanvasId() {
  auto *canvas = sourceCanvasNode();
  if (!canvas || canvas->getId() == _impl->sourceCanvas)
    return;
  _impl->sourceCanvas = canvas->getId();
  notifyPropertyChanged("sourceCanvas");
}

std::string PhCanvasSourceComponent2d::getSourceCanvasOptions() const {
  // The leading blank is the empty id, meaning "nothing selected".
  std::string options;
  auto *node = getNode();
  auto *scene = node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
  if (!scene)
    return options;
  const std::vector<PhNode2d *> canvases = scene->getCanvases();
  std::unordered_map<std::string, int> nameCount;
  for (auto *canvas : canvases)
    ++nameCount[canvas->getName()];

  const PhNode2d *own = PhScene2d::enclosingCanvas(node);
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

PhTextureResource *PhCanvasSourceComponent2d::texture() const {
  return _impl->sourceCanvas.empty() ? nullptr : _impl->canvasTexture.get();
}

void PhCanvasSourceComponent2d::onUpdateContent() {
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
  // request to place: find the node and take what it drew. Scene2d renders a
  // canvas after the canvases it shows, so what is taken here is this step's.
  auto *node = getNode();
  auto *scene = node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
  PhNode2d *source = sourceCanvasNode();
  auto *canvas = source ? source->getComponent<PhCanvasComponent2d>() : nullptr;
  if (!canvas)
    return clear();
  if (const PhNode2d *own = PhScene2d::enclosingCanvas(node);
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
void PhCanvasSourceComponent2d::onLoad() { adoptCanvasId(); }

void PhCanvasSourceComponent2d::onUnload() {
  if (_impl->canvasTexture)
    _impl->canvasTexture->publish(nullptr);
}

PH_REGISTRATION {
  PhType<PhCanvasSourceComponent2d>("CanvasSourceComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Canvas Source")
      .type_meta(PhMeta::PresetCategory, "Output")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .method("getSourceCanvasOptions",
              &PhCanvasSourceComponent2d::getSourceCanvasOptions)
      .property("sourceCanvas", &PhCanvasSourceComponent2d::getSourceCanvas,
                &PhCanvasSourceComponent2d::setSourceCanvas)
      // An object reference, picked from (and dropped from) the canvases that
      // fit -- the options method says which.
      .meta(PhMeta::Ref, "object")
      .meta("options_method", "getSourceCanvasOptions");
}

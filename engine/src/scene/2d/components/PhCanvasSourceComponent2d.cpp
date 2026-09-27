#include "PhCanvasSourceComponent2d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhCanvasTextureResource.hpp"
#include "PhComponentRules.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhScene2d.hpp"

struct PhCanvasSourceComponent2d::Impl {
  std::string sourceCanvas;
  PhSharedRef<PhTextureResource> sourceTexture;

  // The canvas's frame arrives here. Not an asset: it exists only to give the
  // renderer something of the type it expects.
  std::shared_ptr<PhCanvasTextureResource> canvasTexture;
};

PhCanvasSourceComponent2d::PhCanvasSourceComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhCanvasSourceComponent2d::~PhCanvasSourceComponent2d() = default;

void PhCanvasSourceComponent2d::setSourceCanvas(const std::string &name) {
  if (_impl->sourceCanvas == name)
    return;
  _impl->sourceCanvas = name;
  if (_impl->canvasTexture)
    _impl->canvasTexture->publish(nullptr);
  notifyPropertyChanged("sourceCanvas");
}

const std::string &PhCanvasSourceComponent2d::getSourceCanvas() const {
  return _impl->sourceCanvas;
}

void PhCanvasSourceComponent2d::setSourceTexture(
    PhSharedRef<PhTextureResource> texture) {
  if (_impl->sourceTexture.get() == texture.get())
    return;
  if (_impl->sourceTexture)
    _impl->sourceTexture->disable();
  _impl->sourceTexture = std::move(texture);
  // The claim is what makes a media texture decode and a render target exist:
  // a layer showing one is a user of it like any other.
  if (_impl->sourceTexture)
    _impl->sourceTexture->enable();
  notifyPropertyChanged("sourceTexture");
}

PhSharedRef<PhTextureResource>
PhCanvasSourceComponent2d::getSourceTexture() const {
  return _impl->sourceTexture;
}

std::string PhCanvasSourceComponent2d::getSourceCanvasOptions() const {
  // The leading blank is the empty name, meaning "nothing selected".
  std::string options;
  auto *node = getNode();
  auto *scene = node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
  if (!scene)
    return options;
  const PhNode2d *own = PhScene2d::enclosingCanvas(node);
  for (auto *candidate : scene->getCanvases()) {
    if (own && (candidate == own || scene->canvasShows(candidate, own)))
      continue;
    options += "\n" + candidate->getName();
  }
  return options;
}

PhTextureResource *PhCanvasSourceComponent2d::texture() const {
  if (!_impl->sourceCanvas.empty())
    return _impl->canvasTexture.get();
  return _impl->sourceTexture.get();
}

void PhCanvasSourceComponent2d::onUpdateContent() {
  if (_impl->sourceTexture)
    _impl->sourceTexture->update();

  auto clear = [this] {
    if (_impl->canvasTexture)
      _impl->canvasTexture->publish(nullptr);
  };
  if (_impl->sourceCanvas.empty())
    return clear();

  // Both ends are in this scene, so there is no runtime to cross and no render
  // request to place: find the node and take what it drew. Scene2d renders a
  // canvas after the canvases it shows, so what is taken here is this step's.
  auto *node = getNode();
  auto *scene = node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
  PhNode2d *source = scene ? scene->findCanvas(_impl->sourceCanvas) : nullptr;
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

void PhCanvasSourceComponent2d::onUnload() {
  if (_impl->canvasTexture)
    _impl->canvasTexture->publish(nullptr);
  if (_impl->sourceTexture)
    _impl->sourceTexture->disable();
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
      .meta("options_method", "getSourceCanvasOptions")
      .property("sourceTexture", &PhCanvasSourceComponent2d::getSourceTexture,
                &PhCanvasSourceComponent2d::setSourceTexture);
}

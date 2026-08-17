#include "PhOutputSourceComponent2d.hpp"
#include "PhCanvasTextureResource.hpp"
#include "PhComponentRules.hpp"
#include "PhNode2d.hpp"
#include "PhOutputComponent2d.hpp"
#include "PhReflection.hpp"
#include "PhScene2d.hpp"

struct PhOutputSourceComponent2d::Impl {
  std::string sourceCanvas;
  PhSharedRef<PhTextureResource> sourceTexture;

  // The canvas's frame arrives here. Not an asset: it exists only to give the
  // renderer something of the type it expects.
  std::shared_ptr<PhCanvasTextureResource> canvasTexture;
};

PhOutputSourceComponent2d::PhOutputSourceComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhOutputSourceComponent2d::~PhOutputSourceComponent2d() = default;

void PhOutputSourceComponent2d::setSourceCanvas(const std::string &nodeId) {
  if (_impl->sourceCanvas == nodeId)
    return;
  _impl->sourceCanvas = nodeId;
  if (_impl->canvasTexture)
    _impl->canvasTexture->publish(nullptr);
  notifyPropertyChanged("sourceCanvas");
}

const std::string &PhOutputSourceComponent2d::getSourceCanvas() const {
  return _impl->sourceCanvas;
}

void PhOutputSourceComponent2d::setSourceTexture(
    PhSharedRef<PhTextureResource> texture) {
  if (_impl->sourceTexture.get() == texture.get())
    return;
  if (_impl->sourceTexture)
    _impl->sourceTexture->disable();
  _impl->sourceTexture = std::move(texture);
  // The claim is what makes a media texture decode and a render target exist:
  // an output showing one is a user of it like any other.
  if (_impl->sourceTexture)
    _impl->sourceTexture->enable();
  notifyPropertyChanged("sourceTexture");
}

PhSharedRef<PhTextureResource>
PhOutputSourceComponent2d::getSourceTexture() const {
  return _impl->sourceTexture;
}

std::string PhOutputSourceComponent2d::getSourceCanvasOptions() const {
  // The leading blank is the empty id, meaning "nothing selected".
  std::string options;
  auto *node = getNode();
  auto *scene = node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
  if (!scene)
    return options;
  for (auto *candidate : scene->getCanvases()) {
    if (!candidate || candidate->getComponent<PhOutputComponent2d>())
      continue;
    options += "\n" + candidate->getName();
  }
  return options;
}

PhTextureResource *PhOutputSourceComponent2d::texture() const {
  if (!_impl->sourceCanvas.empty())
    return _impl->canvasTexture.get();
  return _impl->sourceTexture.get();
}

void PhOutputSourceComponent2d::onUpdateContent() {
  if (_impl->sourceTexture)
    _impl->sourceTexture->update();

  if (_impl->sourceCanvas.empty()) {
    if (_impl->canvasTexture)
      _impl->canvasTexture->publish(nullptr);
    return;
  }

  // Both ends are in this scene, so there is no runtime to cross and no render
  // request to place: find the node and take what it drew. Scene2d renders the
  // plain canvases before the outputs, so what is taken here is this step's.
  auto *node = getNode();
  auto *scene = node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
  if (!scene)
    return;

  PhCanvasComponent2d *canvas = nullptr;
  for (auto *candidate : scene->getCanvases())
    if (candidate && candidate->getName() == _impl->sourceCanvas) {
      canvas = candidate->getComponent<PhCanvasComponent2d>();
      break;
    }
  if (!canvas) {
    if (_impl->canvasTexture)
      _impl->canvasTexture->publish(nullptr);
    return;
  }

  if (!_impl->canvasTexture) {
    _impl->canvasTexture = std::make_shared<PhCanvasTextureResource>();
    _impl->canvasTexture->enable();
  }
  _impl->canvasTexture->publish(canvas->getSharedGpuTexture());
}

void PhOutputSourceComponent2d::onUnload() {
  if (_impl->canvasTexture)
    _impl->canvasTexture->publish(nullptr);
  if (_impl->sourceTexture)
    _impl->sourceTexture->disable();
}

PH_REGISTRATION {
  PhType<PhOutputSourceComponent2d>("OutputSourceComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Output Source")
      .type_meta(PhMeta::PresetCategory, "Output")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .method("getSourceCanvasOptions",
              &PhOutputSourceComponent2d::getSourceCanvasOptions)
      .property("sourceCanvas", &PhOutputSourceComponent2d::getSourceCanvas,
                &PhOutputSourceComponent2d::setSourceCanvas)
      .meta("options_method", "getSourceCanvasOptions")
      .property("sourceTexture", &PhOutputSourceComponent2d::getSourceTexture,
                &PhOutputSourceComponent2d::setSourceTexture);
}

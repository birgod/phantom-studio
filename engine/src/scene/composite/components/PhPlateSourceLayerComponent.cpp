#include "scene/composite/components/PhPlateSourceLayerComponent.hpp"

#include "core/PhObjectRegistry.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCameraSourceLayerComponent.hpp"
#include "video/PhVideoFrame.hpp"

#include <atomic>
#include <format>
#include <mutex>

namespace {

PhCameraSourceLayerComponent *firstCameraLayer(const PhLayer *node) {
  if (!node)
    return nullptr;
  if (auto *layer = node->getEnabledComponent<PhCameraSourceLayerComponent>())
    return layer;
  for (const auto *child : node->getChildren())
    if (auto *layer = firstCameraLayer(child))
      return layer;
  return nullptr;
}

void collectLayerOptions(const PhLayer *node, std::string &options) {
  if (!node)
    return;
  if (node->getComponent<PhCameraSourceLayerComponent>())
    options += "\n" + node->getId() + "\t" + node->getName();
  for (const auto *child : node->getChildren())
    collectLayerOptions(child, options);
}

} // namespace

struct PhPlateSourceLayerComponent::Impl {
  std::string cameraLayer;
  std::shared_ptr<PhImageTextureResource> texture =
      std::make_shared<PhImageTextureResource>(PhTextureWrap::ClampToEdge);
  bool hasFrame = false;
  std::atomic<uint64_t> shown{0};
  std::atomic<uint64_t> skipped{0};
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }

  PhCameraSourceLayerComponent *layerFor(PhLayer *node) const {
    if (cameraLayer.empty())
      return firstCameraLayer(PhSceneComposite::enclosingCanvas(node));
    auto *object = PhObjectRegistry::resolve(cameraLayer);
    if (auto *layer = dynamic_cast<PhCameraSourceLayerComponent *>(object))
      return layer;
    auto *named = dynamic_cast<PhLayer *>(object);
    return named ? named->getEnabledComponent<PhCameraSourceLayerComponent>()
                 : nullptr;
  }
};

PhPlateSourceLayerComponent::PhPlateSourceLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("No picture yet.");
}

PhPlateSourceLayerComponent::~PhPlateSourceLayerComponent() = default;

const std::string &PhPlateSourceLayerComponent::getCameraLayer() const {
  return _impl->cameraLayer;
}

void PhPlateSourceLayerComponent::setCameraLayer(const std::string &id) {
  if (_impl->cameraLayer == id)
    return;
  _impl->cameraLayer = id;
  notifyPropertyChanged("cameraLayer");
}

std::string PhPlateSourceLayerComponent::getCameraLayerOptions() const {
  // The leading blank is the empty id: the first in this canvas.
  std::string options;
  if (auto *node = getLayer())
    collectLayerOptions(PhSceneComposite::enclosingCanvas(node), options);
  return options;
}

uint64_t PhPlateSourceLayerComponent::getShownSequence() const {
  return _impl->shown;
}

uint64_t PhPlateSourceLayerComponent::getSkippedFrames() const {
  return _impl->skipped;
}

PhDiagnostic PhPlateSourceLayerComponent::getStatus() const {
  return _impl->status.get();
}

PhTextureResource *PhPlateSourceLayerComponent::texture() const {
  return _impl->hasFrame ? _impl->texture.get() : nullptr;
}

void PhPlateSourceLayerComponent::renderOffscreen2d(PhGpuCommandBuffer &) {
  Impl &impl = *_impl;
  auto *layer = impl.layerFor(getLayer());
  if (!layer)
    return impl.report(
        PhDiagnostic::error("No Camera Source layer in this canvas."));
  auto *picture = layer->texture();
  auto *gpu = picture ? picture->getGpuTexture() : nullptr;
  if (!gpu)
    return impl.report(
        PhDiagnostic::error("The camera has drawn no picture yet."));
  const PhFrameStamp stamp = gpu->contentStamp();
  if (!stamp.plate)
    return impl.report(PhDiagnostic::error("The camera's scene has no Plate."));
  if (stamp.plateSequence == impl.shown)
    return;
  if (!stamp.plate->image)
    return impl.report(
        PhDiagnostic::error("The plate's frames are not in a form to show."));

  const uint64_t was = impl.shown;
  if (was != 0 && stamp.plateSequence > was + 1)
    impl.skipped += stamp.plateSequence - was - 1;
  impl.shown = stamp.plateSequence;
  impl.texture->pushImage(stamp.plate->image);
  impl.texture->update();
  impl.hasFrame = true;
  impl.report(
      PhDiagnostic::ok(std::format("Showing frame {}; {} never drawn for.",
                                   stamp.plateSequence, impl.skipped.load())));
}

PH_REGISTRATION {
  PhType<PhPlateSourceLayerComponent>("PlateSourceLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Plate")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .type_meta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .method("getCameraLayerOptions",
              &PhPlateSourceLayerComponent::getCameraLayerOptions)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "cameraLayer",
          [](const PhPlateSourceLayerComponent &c) {
            return c.getCameraLayer();
          },
          [](PhPlateSourceLayerComponent &c, const std::string &v) {
            c.setCameraLayer(v);
          })
      .meta(PhMeta::Ref, "object")
      .meta("options_method", "getCameraLayerOptions")
      .meta(
          PhMeta::Description,
          "The Camera Source layer whose picture this goes behind: this shows "
          "the very frame of the camera's scene's Plate that picture was "
          "drawn for. Empty is the first in this canvas.")
      .readonly_property("shownSequence",
                         &PhPlateSourceLayerComponent::getShownSequence)
      .meta(PhMeta::Transient, true)
      .readonly_property("skippedFrames",
                         &PhPlateSourceLayerComponent::getSkippedFrames)
      .meta(PhMeta::Transient, true)
      .readonly_property("status", &PhPlateSourceLayerComponent::getStatus)
      .meta(PhMeta::Transient, true);
}

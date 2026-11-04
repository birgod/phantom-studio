#include "PhPlateSourceComponent2d.hpp"
#include "PhCamera3dSourceComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhGpuTexture.hpp"
#include "PhImageTextureResource.hpp"
#include "PhNode2d.hpp"
#include "PhObjectRegistry.hpp"
#include "PhReflection.hpp"
#include "PhScene2d.hpp"
#include "PhVideoFrame.hpp"
#include <atomic>
#include <format>
#include <mutex>

namespace {

PhCamera3dSourceComponent2d *firstCameraLayer(const PhNode2d *node) {
  if (!node)
    return nullptr;
  if (auto *layer = node->getEnabledComponent<PhCamera3dSourceComponent2d>())
    return layer;
  for (const auto *child : node->getChildren())
    if (auto *layer = firstCameraLayer(child))
      return layer;
  return nullptr;
}

void collectLayerOptions(const PhNode2d *node, std::string &options) {
  if (!node)
    return;
  if (node->getComponent<PhCamera3dSourceComponent2d>())
    options += "\n" + node->getId() + "\t" + node->getName();
  for (const auto *child : node->getChildren())
    collectLayerOptions(child, options);
}

} // namespace

struct PhPlateSourceComponent2d::Impl {
  std::string cameraLayer;
  std::shared_ptr<PhImageTextureResource> texture =
      std::make_shared<PhImageTextureResource>(PhTextureWrap::ClampToEdge);
  bool hasFrame = false;
  std::atomic<uint64_t> shown{0};
  std::atomic<uint64_t> skipped{0};

  mutable std::mutex statusMutex;
  std::string status = "No picture yet.";
  void report(std::string text) {
    std::lock_guard lock(statusMutex);
    status = std::move(text);
  }

  PhCamera3dSourceComponent2d *layerFor(PhNode2d *node) const {
    if (cameraLayer.empty())
      return firstCameraLayer(PhScene2d::enclosingCanvas(node));
    auto *object = PhObjectRegistry::resolve(cameraLayer);
    if (auto *layer = dynamic_cast<PhCamera3dSourceComponent2d *>(object))
      return layer;
    auto *named = dynamic_cast<PhNode2d *>(object);
    return named ? named->getEnabledComponent<PhCamera3dSourceComponent2d>()
                 : nullptr;
  }
};

PhPlateSourceComponent2d::PhPlateSourceComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhPlateSourceComponent2d::~PhPlateSourceComponent2d() = default;

const std::string &PhPlateSourceComponent2d::getCameraLayer() const {
  return _impl->cameraLayer;
}

void PhPlateSourceComponent2d::setCameraLayer(const std::string &id) {
  if (_impl->cameraLayer == id)
    return;
  _impl->cameraLayer = id;
  notifyPropertyChanged("cameraLayer");
}

std::string PhPlateSourceComponent2d::getCameraLayerOptions() const {
  // The leading blank is the empty id: the first in this canvas.
  std::string options;
  if (auto *node = getNode())
    collectLayerOptions(PhScene2d::enclosingCanvas(node), options);
  return options;
}

uint64_t PhPlateSourceComponent2d::getShownSequence() const {
  return _impl->shown;
}

uint64_t PhPlateSourceComponent2d::getSkippedFrames() const {
  return _impl->skipped;
}

std::string PhPlateSourceComponent2d::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

PhTextureResource *PhPlateSourceComponent2d::texture() const {
  return _impl->hasFrame ? _impl->texture.get() : nullptr;
}

void PhPlateSourceComponent2d::renderOffscreen2d(PhGpuCommandBuffer &) {
  Impl &impl = *_impl;
  auto *layer = impl.layerFor(getNode());
  if (!layer)
    return impl.report("No Camera 3D layer in this canvas.");
  auto *picture = layer->texture();
  auto *gpu = picture ? picture->getGpuTexture() : nullptr;
  if (!gpu)
    return impl.report("The camera has drawn no picture yet.");
  const PhFrameStamp stamp = gpu->contentStamp();
  if (!stamp.plate)
    return impl.report("The camera's scene has no Plate.");
  if (stamp.plateSequence == impl.shown)
    return;
  if (!stamp.plate->image)
    return impl.report("The plate's frames are not in a form to show.");

  const uint64_t was = impl.shown;
  if (was != 0 && stamp.plateSequence > was + 1)
    impl.skipped += stamp.plateSequence - was - 1;
  impl.shown = stamp.plateSequence;
  impl.texture->pushImage(stamp.plate->image);
  impl.texture->update();
  impl.hasFrame = true;
  impl.report(std::format("Showing frame {}; {} never drawn for.",
                          stamp.plateSequence, impl.skipped.load()));
}

PH_REGISTRATION {
  PhType<PhPlateSourceComponent2d>("PlateSourceComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Plate")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .method("getCameraLayerOptions",
              &PhPlateSourceComponent2d::getCameraLayerOptions)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "cameraLayer",
          [](const PhPlateSourceComponent2d &c) { return c.getCameraLayer(); },
          [](PhPlateSourceComponent2d &c, const std::string &v) {
            c.setCameraLayer(v);
          })
      .meta(PhMeta::Ref, "object")
      .meta("options_method", "getCameraLayerOptions")
      .meta(PhMeta::Description,
            "The Camera 3D layer whose picture this goes behind: this shows "
            "the very frame of the camera's scene's Plate that picture was "
            "drawn for. Empty is the first in this canvas.")
      .readonly_property("shownSequence",
                         &PhPlateSourceComponent2d::getShownSequence)
      .meta(PhMeta::Transient, true)
      .readonly_property("skippedFrames",
                         &PhPlateSourceComponent2d::getSkippedFrames)
      .meta(PhMeta::Transient, true)
      .readonly_property("status", &PhPlateSourceComponent2d::getStatus)
      .meta(PhMeta::Transient, true);
}

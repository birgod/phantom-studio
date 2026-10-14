#include "PhCamera3dSourceComponent2d.hpp"
#include "PhCameraFeed.hpp"
#include "PhComponentRules.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhRenderTextureResource.hpp"
#include "PhScene2d.hpp"
#include <algorithm>
#include <cmath>

namespace {

// Large enough for any canvas worth showing a camera on, small enough that a
// layer scaled up by accident does not ask the GPU for the impossible.
constexpr int kMaxPictureSide = 8192;

int pictureSide(float pixels) {
  return std::clamp(static_cast<int>(std::lround(pixels)), 1, kMaxPictureSide);
}

bool feedMatches(const PhCameraFeed *feed, const std::string &sceneId,
                 const std::string &cameraId, int width, int height) {
  return feed && feed->sceneId() == sceneId && feed->cameraId() == cameraId &&
         feed->width() == width && feed->height() == height;
}

} // namespace

struct PhCamera3dSourceComponent2d::Impl {
  std::string sourceCamera;
  // What is shown, and -- while the layer changes size or camera -- the feed
  // that replaces it once it has a picture, so the layer never shows nothing
  // in between.
  std::shared_ptr<PhCameraFeed> feed;
  std::shared_ptr<PhCameraFeed> pending;
};

PhCamera3dSourceComponent2d::PhCamera3dSourceComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhCamera3dSourceComponent2d::~PhCamera3dSourceComponent2d() = default;

void PhCamera3dSourceComponent2d::setSourceCamera(const std::string &cameraId) {
  if (_impl->sourceCamera == cameraId)
    return;
  _impl->sourceCamera = cameraId;
  notifyPropertyChanged("sourceCamera");
}

const std::string &PhCamera3dSourceComponent2d::getSourceCamera() const {
  return _impl->sourceCamera;
}

std::string PhCamera3dSourceComponent2d::getSourceCameraOptions() const {
  // The leading blank is the empty id, meaning "nothing selected".
  std::string options;
  // As the 3D scenes last published them -- not asked of the scene server,
  // which this can be called under (see PhCameraFeed::publishCameras).
  for (const auto &camera : PhCameraFeed::availableCameras())
    options += "\n" + camera.cameraId + "\t" + camera.label;
  return options;
}

int PhCamera3dSourceComponent2d::pictureWidth() const {
  auto *node = getNode();
  if (!node)
    return 0;
  // Measured in the canvas's own pixels: the layer's size, scaled by whatever
  // lies between it and the canvas, and not by where the canvas sits.
  PhMatrix4f toCanvas = node->getWorldMatrix();
  if (auto *canvas = PhScene2d::enclosingCanvas(node); canvas && canvas != node)
    toCanvas = canvas->getWorldMatrix().inverse() * toCanvas;
  const float scale = std::hypot(toCanvas(0, 0), toCanvas(1, 0));
  return pictureSide(node->size().x() * scale);
}

int PhCamera3dSourceComponent2d::pictureHeight() const {
  auto *node = getNode();
  if (!node)
    return 0;
  PhMatrix4f toCanvas = node->getWorldMatrix();
  if (auto *canvas = PhScene2d::enclosingCanvas(node); canvas && canvas != node)
    toCanvas = canvas->getWorldMatrix().inverse() * toCanvas;
  const float scale = std::hypot(toCanvas(0, 1), toCanvas(1, 1));
  return pictureSide(node->size().y() * scale);
}

PhTextureResource *PhCamera3dSourceComponent2d::texture() const {
  const auto &feed = _impl->feed;
  return feed && feed->hasFrame() ? &feed->texture() : nullptr;
}

bool PhCamera3dSourceComponent2d::hasLiveContent() const {
  return !_impl->sourceCamera.empty();
}

void PhCamera3dSourceComponent2d::onUpdateContent() {
  // Asked every step: the scene may close, or open only now. The id is the
  // camera's or the node it is on -- a node dragged from an outliner.
  const auto camera = PhCameraFeed::findCamera(_impl->sourceCamera);
  const std::string sceneId = camera ? camera->sceneId : std::string{};
  const std::string cameraId = camera ? camera->cameraId : std::string{};
  if (sceneId.empty() || cameraId.empty()) {
    _impl->feed.reset();
    _impl->pending.reset();
    return;
  }

  const int width = pictureWidth();
  const int height = pictureHeight();
  if (feedMatches(_impl->feed.get(), sceneId, cameraId, width, height)) {
    _impl->pending.reset();
    return;
  }
  // Ask for the new picture and keep showing the old one until it arrives:
  // a resize drag would otherwise blink with every step.
  if (!feedMatches(_impl->pending.get(), sceneId, cameraId, width, height))
    _impl->pending = PhCameraFeed::acquire(sceneId, cameraId, width, height);
  if (_impl->pending && (_impl->pending->hasFrame() || !_impl->feed)) {
    _impl->feed = std::move(_impl->pending);
    _impl->pending.reset();
  }
}

void PhCamera3dSourceComponent2d::onUnload() {
  _impl->feed.reset();
  _impl->pending.reset();
}

PH_REGISTRATION {
  PhType<PhCamera3dSourceComponent2d>("Camera3dSourceComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Camera 3D")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .method("getSourceCameraOptions",
              &PhCamera3dSourceComponent2d::getSourceCameraOptions)
      .property("sourceCamera", &PhCamera3dSourceComponent2d::getSourceCamera,
                &PhCamera3dSourceComponent2d::setSourceCamera)
      // An object reference, picked from the cameras the options method
      // lists; a camera node dropped from another scene's outliner fits too.
      .meta(PhMeta::Ref, "object")
      .meta("options_method", "getSourceCameraOptions");
}

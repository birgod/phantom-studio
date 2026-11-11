#include "PhCamera3dSourceLayerComponent.hpp"
#include "PhCameraFeed.hpp"
#include "PhComponentRules.hpp"
#include "PhLayer.hpp"
#include "PhReflection.hpp"
#include "PhRenderTextureResource.hpp"
#include "PhSceneComposite.hpp"
#include <algorithm>
#include <cmath>

namespace {

// Large enough for any canvas worth showing a camera on, small enough that a
// layer scaled up by accident does not ask the GPU for the impossible.
constexpr int kMaxPictureSide = 8192;

int pictureSide(float pixels) {
  return std::clamp(static_cast<int>(std::lround(pixels)), 1, kMaxPictureSide);
}

// The pixels the layer covers on the canvas it is drawn into: its size, scaled
// by whatever lies between it and the canvas, and not by where the canvas
// sits.
PhVector2f layerPixels(PhLayer &node) {
  PhMatrix4f toCanvas = node.getWorldMatrix();
  if (auto *canvas = PhSceneComposite::enclosingCanvas(&node);
      canvas && canvas != &node)
    toCanvas = canvas->getWorldMatrix().inverse() * toCanvas;
  return {node.size().x() * std::hypot(toCanvas(0, 0), toCanvas(1, 0)),
          node.size().y() * std::hypot(toCanvas(0, 1), toCanvas(1, 1))};
}

// The picture to ask for, before rounding. Fill's is of the layer's shape --
// the 3D scene crops the frame to it -- and Fit's and Stretch's of the
// frame's, so that they are the whole frame.
PhVector2f
pictureSize(PhVector2f layer, PhVector2f camera,
            PhCamera3dSourceLayerComponent::FitMode fit,
            PhCamera3dSourceLayerComponent::ResolutionMode resolution) {
  using FitMode = PhCamera3dSourceLayerComponent::FitMode;
  using ResolutionMode = PhCamera3dSourceLayerComponent::ResolutionMode;
  if (!(layer.x() > 0.0f && layer.y() > 0.0f))
    return {0.0f, 0.0f};
  // A camera not published yet is taken to be the layer, until it is.
  if (!(camera.x() > 0.0f && camera.y() > 0.0f))
    camera = layer;
  const float layerAspect = layer.x() / layer.y();
  const float cameraAspect = camera.x() / camera.y();
  const bool wider = layerAspect > cameraAspect;

  if (resolution == ResolutionMode::Camera) {
    if (fit != FitMode::Fill)
      return camera;
    // The part of the camera's pixels the layer's shape keeps.
    return wider ? PhVector2f(camera.x(), camera.x() / layerAspect)
                 : PhVector2f(camera.y() * layerAspect, camera.y());
  }

  switch (fit) {
  case FitMode::Fill:
    return layer;
  case FitMode::Fit:
    // The letterbox the frame occupies.
    return wider ? PhVector2f(layer.y() * cameraAspect, layer.y())
                 : PhVector2f(layer.x(), layer.x() / cameraAspect);
  case FitMode::Stretch:
    // As many pixels as the layer covers, in the frame's shape.
    break;
  }
  const float area = layer.x() * layer.y();
  return {std::sqrt(area * cameraAspect), std::sqrt(area / cameraAspect)};
}

PhVector2f cameraResolution(const std::string &id) {
  const auto camera = PhCameraFeed::findCamera(id);
  return camera ? PhVector2f(static_cast<float>(camera->width),
                             static_cast<float>(camera->height))
                : PhVector2f(0.0f, 0.0f);
}

bool feedMatches(const PhCameraFeed *feed, const std::string &sceneId,
                 const std::string &cameraId, int width, int height) {
  return feed && feed->sceneId() == sceneId && feed->cameraId() == cameraId &&
         feed->width() == width && feed->height() == height;
}

} // namespace

struct PhCamera3dSourceLayerComponent::Impl {
  std::string sourceCamera;
  FitMode fitMode = FitMode::Fill;
  ResolutionMode resolutionMode = ResolutionMode::Camera;
  // What is shown, and -- while the layer changes size or camera -- the feed
  // that replaces it once it has a picture, so the layer never shows nothing
  // in between.
  std::shared_ptr<PhCameraFeed> feed;
  std::shared_ptr<PhCameraFeed> pending;
};

PhCamera3dSourceLayerComponent::PhCamera3dSourceLayerComponent()
    : _impl(std::make_unique<Impl>()) {}

PhCamera3dSourceLayerComponent::~PhCamera3dSourceLayerComponent() = default;

void PhCamera3dSourceLayerComponent::setSourceCamera(
    const std::string &cameraId) {
  if (_impl->sourceCamera == cameraId)
    return;
  _impl->sourceCamera = cameraId;
  notifyPropertyChanged("sourceCamera");
}

const std::string &PhCamera3dSourceLayerComponent::getSourceCamera() const {
  return _impl->sourceCamera;
}

std::string PhCamera3dSourceLayerComponent::getSourceCameraOptions() const {
  // The leading blank is the empty id, meaning "nothing selected".
  std::string options;
  // As the 3D scenes last published them -- not asked of the scene server,
  // which this can be called under (see PhCameraFeed::publishCameras).
  for (const auto &camera : PhCameraFeed::availableCameras())
    options += "\n" + camera.cameraId + "\t" + camera.label;
  return options;
}

void PhCamera3dSourceLayerComponent::setFitMode(FitMode mode) {
  if (_impl->fitMode == mode)
    return;
  _impl->fitMode = mode;
  notifyPropertyChanged("fitMode");
}

PhCamera3dSourceLayerComponent::FitMode
PhCamera3dSourceLayerComponent::getFitMode() const {
  return _impl->fitMode;
}

void PhCamera3dSourceLayerComponent::setResolutionMode(ResolutionMode mode) {
  if (_impl->resolutionMode == mode)
    return;
  _impl->resolutionMode = mode;
  notifyPropertyChanged("resolutionMode");
}

PhCamera3dSourceLayerComponent::ResolutionMode
PhCamera3dSourceLayerComponent::getResolutionMode() const {
  return _impl->resolutionMode;
}

int PhCamera3dSourceLayerComponent::pictureWidth() const {
  auto *node = getLayer();
  if (!node)
    return 0;
  return pictureSide(pictureSize(layerPixels(*node),
                                 cameraResolution(_impl->sourceCamera),
                                 _impl->fitMode, _impl->resolutionMode)
                         .x());
}

int PhCamera3dSourceLayerComponent::pictureHeight() const {
  auto *node = getLayer();
  if (!node)
    return 0;
  return pictureSide(pictureSize(layerPixels(*node),
                                 cameraResolution(_impl->sourceCamera),
                                 _impl->fitMode, _impl->resolutionMode)
                         .y());
}

PhTextureResource *PhCamera3dSourceLayerComponent::texture() const {
  const auto &feed = _impl->feed;
  return feed && feed->hasFrame() ? &feed->texture() : nullptr;
}

PhRectf PhCamera3dSourceLayerComponent::contentRect() const {
  const PhRectf whole(0.0f, 0.0f, 1.0f, 1.0f);
  auto *node = getLayer();
  if (!node || _impl->fitMode != FitMode::Fit)
    return whole;
  // The shape of what was drawn, which is the frame's: the camera's
  // resolution may have moved on since, and the picture is what is shown.
  const auto &feed = _impl->feed;
  if (!feed)
    return whole;
  const PhVector2f layer = layerPixels(*node);
  if (!(layer.x() > 0.0f && layer.y() > 0.0f))
    return whole;
  const float layerAspect = layer.x() / layer.y();
  const float pictureAspect =
      static_cast<float>(feed->width()) / static_cast<float>(feed->height());
  if (layerAspect > pictureAspect) {
    const float width = pictureAspect / layerAspect;
    return {(1.0f - width) * 0.5f, 0.0f, width, 1.0f};
  }
  const float height = layerAspect / pictureAspect;
  return {0.0f, (1.0f - height) * 0.5f, 1.0f, height};
}

bool PhCamera3dSourceLayerComponent::hasLiveContent() const {
  return !_impl->sourceCamera.empty();
}

void PhCamera3dSourceLayerComponent::onUpdateContent() {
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

void PhCamera3dSourceLayerComponent::onUnload() {
  _impl->feed.reset();
  _impl->pending.reset();
}

PH_REGISTRATION {
  PhType<PhCamera3dSourceLayerComponent>("Camera3dSourceLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Camera 3D")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .type_meta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .method("getSourceCameraOptions",
              &PhCamera3dSourceLayerComponent::getSourceCameraOptions)
      .property("sourceCamera",
                &PhCamera3dSourceLayerComponent::getSourceCamera,
                &PhCamera3dSourceLayerComponent::setSourceCamera)
      // An object reference, picked from the cameras the options method
      // lists; a camera node dropped from another scene's outliner fits too.
      .meta(PhMeta::Ref, "object")
      .meta("options_method", "getSourceCameraOptions")
      .begin_enum<PhCamera3dSourceLayerComponent::FitMode>(
          "Camera3dSourceFitMode")
      .value("Fill", PhCamera3dSourceLayerComponent::FitMode::Fill)
      .value("Fit", PhCamera3dSourceLayerComponent::FitMode::Fit)
      .value("Stretch", PhCamera3dSourceLayerComponent::FitMode::Stretch)
      .end_enum()
      .property(
          "fitMode",
          [](const PhCamera3dSourceLayerComponent &c) {
            return static_cast<int>(c.getFitMode());
          },
          [](PhCamera3dSourceLayerComponent &c, int v) {
            c.setFitMode(
                static_cast<PhCamera3dSourceLayerComponent::FitMode>(v));
          })
      .meta(PhMeta::Enum, "Camera3dSourceFitMode")
      .begin_enum<PhCamera3dSourceLayerComponent::ResolutionMode>(
          "Camera3dSourceResolutionMode")
      .value("Camera", PhCamera3dSourceLayerComponent::ResolutionMode::Camera)
      .value("Layer", PhCamera3dSourceLayerComponent::ResolutionMode::Layer)
      .end_enum()
      .property(
          "resolutionMode",
          [](const PhCamera3dSourceLayerComponent &c) {
            return static_cast<int>(c.getResolutionMode());
          },
          [](PhCamera3dSourceLayerComponent &c, int v) {
            c.setResolutionMode(
                static_cast<PhCamera3dSourceLayerComponent::ResolutionMode>(v));
          })
      .meta(PhMeta::Enum, "Camera3dSourceResolutionMode");
}

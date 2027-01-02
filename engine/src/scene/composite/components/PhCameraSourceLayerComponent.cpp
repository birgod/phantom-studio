#include "scene/composite/components/PhCameraSourceLayerComponent.hpp"

#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhPictureFit.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Large enough for any canvas worth showing a camera on, small enough that a
// layer scaled up by accident does not ask the GPU for the impossible.
constexpr int kMaxPictureSide = 8192;

int pictureSide(float pixels) {
  return std::clamp(static_cast<int>(std::lround(pixels)), 1, kMaxPictureSide);
}

PhVector2f pictureSize(PhLayer &node, const PhVector2f &camera,
                       PhCameraSourceLayerComponent::FitMode fit,
                       PhCameraSourceLayerComponent::ResolutionMode mode) {
  return phCameraPictureSize(
      phLayerPixels(node), camera, fit,
      mode == PhCameraSourceLayerComponent::ResolutionMode::Layer);
}
PhVector2f cameraResolution(const std::string &id) {
  const auto camera = PhCameraFeed::findCamera(id);
  return camera ? PhVector2f(static_cast<float>(camera->width),
                             static_cast<float>(camera->height))
                : PhVector2f(0.0f, 0.0f);
}

bool feedMatches(const PhCameraFeed *feed, const std::string &sceneId,
                 const std::string &cameraId, int width, int height,
                 const PhCameraFeedPicture &picture) {
  return feed && feed->picture() == picture && feed->sceneId() == sceneId &&
         feed->cameraId() == cameraId && feed->width() == width &&
         feed->height() == height;
}

} // namespace

struct PhCameraSourceLayerComponent::Impl {
  std::string sourceCamera;
  FitMode fitMode = FitMode::Fill;
  ResolutionMode resolutionMode = ResolutionMode::Camera;
  bool showBackground = false;
  // What is shown, and -- while the layer changes size or camera -- the feed
  // that replaces it once it has a picture, so the layer never shows nothing
  // in between.
  std::shared_ptr<PhCameraFeed> feed;
  std::shared_ptr<PhCameraFeed> pending;
  // The last step put another feed in its place, or none.
  bool feedChanged = false;
};

PhCameraSourceLayerComponent::PhCameraSourceLayerComponent()
    : _impl(std::make_unique<Impl>()) {}

PhCameraSourceLayerComponent::~PhCameraSourceLayerComponent() = default;

void PhCameraSourceLayerComponent::setSourceCamera(
    const std::string &cameraId) {
  if (_impl->sourceCamera == cameraId)
    return;
  _impl->sourceCamera = cameraId;
  notifyPropertyChanged("sourceCamera");
}

const std::string &PhCameraSourceLayerComponent::sourceCamera() const {
  return _impl->sourceCamera;
}

std::string PhCameraSourceLayerComponent::sourceCameraOptions() const {
  // The leading blank is the empty id, meaning "nothing selected".
  std::string options;
  // As the scenes last published them -- not asked of the scene server,
  // which this can be called under (see PhCameraFeed::publishCameras).
  for (const auto &camera : PhCameraFeed::availableCameras())
    options += "\n" + camera.cameraId + "\t" + camera.label;
  return options;
}

void PhCameraSourceLayerComponent::setFitMode(FitMode mode) {
  if (_impl->fitMode == mode)
    return;
  _impl->fitMode = mode;
  notifyPropertyChanged("fitMode");
}

PhCameraSourceLayerComponent::FitMode
PhCameraSourceLayerComponent::fitMode() const {
  return _impl->fitMode;
}

void PhCameraSourceLayerComponent::setResolutionMode(ResolutionMode mode) {
  if (_impl->resolutionMode == mode)
    return;
  _impl->resolutionMode = mode;
  notifyPropertyChanged("resolutionMode");
}

PhCameraSourceLayerComponent::ResolutionMode
PhCameraSourceLayerComponent::resolutionMode() const {
  return _impl->resolutionMode;
}

void PhCameraSourceLayerComponent::setShowBackground(bool show) {
  if (_impl->showBackground == show)
    return;
  _impl->showBackground = show;
  notifyPropertyChanged("showBackground");
}

bool PhCameraSourceLayerComponent::showBackground() const {
  return _impl->showBackground;
}

int PhCameraSourceLayerComponent::pictureWidth() const {
  auto *node = layer();
  if (!node)
    return 0;
  return pictureSide(pictureSize(*node, cameraResolution(_impl->sourceCamera),
                                 _impl->fitMode, _impl->resolutionMode)
                         .x());
}

int PhCameraSourceLayerComponent::pictureHeight() const {
  auto *node = layer();
  if (!node)
    return 0;
  return pictureSide(pictureSize(*node, cameraResolution(_impl->sourceCamera),
                                 _impl->fitMode, _impl->resolutionMode)
                         .y());
}

PhTextureResource *PhCameraSourceLayerComponent::providedTexture() const {
  const auto &feed = _impl->feed;
  return feed && feed->hasFrame() ? &feed->texture() : nullptr;
}

PhRectf PhCameraSourceLayerComponent::contentRect() const {
  const PhRectf whole(0.0f, 0.0f, 1.0f, 1.0f);
  auto *node = layer();
  if (!node || _impl->fitMode != FitMode::Fit)
    return whole;
  // The shape of what was drawn, which is the frame's: the camera's
  // resolution may have moved on since, and the picture is what is shown.
  const auto &feed = _impl->feed;
  if (!feed)
    return whole;
  return phFitRect(phLayerPixels(*node), {static_cast<float>(feed->width()),
                                          static_cast<float>(feed->height())});
}

bool PhCameraSourceLayerComponent::hasLiveContent() const {
  return _impl->feedChanged ||
         (_impl->feed && _impl->feed->texture().isDrawnAnew());
}

void PhCameraSourceLayerComponent::onUpdateContent() {
  _impl->feedChanged = false;
  // Asked every step: the scene may close, or open only now. The id is the
  // camera's or the node it is on -- a node dragged from an outliner.
  const auto camera = PhCameraFeed::findCamera(_impl->sourceCamera);
  const std::string sceneId = camera ? camera->sceneId : std::string{};
  const std::string cameraId = camera ? camera->cameraId : std::string{};
  if (sceneId.empty() || cameraId.empty()) {
    _impl->feedChanged = _impl->feed != nullptr;
    _impl->feed.reset();
    _impl->pending.reset();
    return;
  }

  const int width = pictureWidth();
  const int height = pictureHeight();
  const PhCameraFeedPicture picture{.background = _impl->showBackground};
  if (feedMatches(_impl->feed.get(), sceneId, cameraId, width, height,
                  picture)) {
    _impl->pending.reset();
    return;
  }
  // Ask for the new picture and keep showing the old one until it arrives:
  // a resize drag would otherwise blink with every step.
  if (!feedMatches(_impl->pending.get(), sceneId, cameraId, width, height,
                   picture))
    _impl->pending =
        PhCameraFeed::acquire(sceneId, cameraId, width, height, picture);
  if (_impl->pending && (_impl->pending->hasFrame() || !_impl->feed)) {
    _impl->feed = std::move(_impl->pending);
    _impl->pending.reset();
    _impl->feedChanged = true;
  }
}

void PhCameraSourceLayerComponent::onUnload() {
  _impl->feed.reset();
  _impl->pending.reset();
}

PH_REGISTRATION {
  PhType<PhCameraSourceLayerComponent>("CameraSourceLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Camera")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::ExclusiveRoles,
                phExclusiveRoles(PhTextureProvider2d::Role))
      .method("sourceCameraOptions",
              &PhCameraSourceLayerComponent::sourceCameraOptions)
      .property("sourceCamera", &PhCameraSourceLayerComponent::sourceCamera,
                &PhCameraSourceLayerComponent::setSourceCamera)
      // An object reference, picked from the cameras the options method
      // lists; a camera node dropped from another scene's outliner fits too.
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::OptionsMethod, "sourceCameraOptions")
      .beginEnum<PhCameraSourceLayerComponent::FitMode>("CameraSourceFitMode")
      .value("Fill", PhCameraSourceLayerComponent::FitMode::Fill)
      .value("Fit", PhCameraSourceLayerComponent::FitMode::Fit)
      .value("Stretch", PhCameraSourceLayerComponent::FitMode::Stretch)
      .endEnum()
      .property("fitMode", &PhCameraSourceLayerComponent::fitMode,
                &PhCameraSourceLayerComponent::setFitMode)
      .beginEnum<PhCameraSourceLayerComponent::ResolutionMode>(
          "CameraSourceResolutionMode")
      .value("Camera", PhCameraSourceLayerComponent::ResolutionMode::Camera)
      .value("Layer", PhCameraSourceLayerComponent::ResolutionMode::Layer)
      .endEnum()
      .property("resolutionMode", &PhCameraSourceLayerComponent::resolutionMode,
                &PhCameraSourceLayerComponent::setResolutionMode)
      .property("showBackground", &PhCameraSourceLayerComponent::showBackground,
                &PhCameraSourceLayerComponent::setShowBackground)
      .meta(PhMeta::Description,
            "Fills in the background colour of the camera's scene, where the "
            "layers beneath show through otherwise. Light that is only added, "
            "such as glowing particles, is as bright as in the scene only over "
            "a background.");
}

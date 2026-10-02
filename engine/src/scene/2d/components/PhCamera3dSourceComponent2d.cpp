#include "PhCamera3dSourceComponent2d.hpp"
#include "PhCameraFeed.hpp"
#include "PhComponentRules.hpp"
#include "PhEngine.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhRenderTextureResource.hpp"
#include "PhScene2d.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include <algorithm>
#include <cmath>

namespace {

// Large enough for any canvas worth showing a camera on, small enough that a
// layer scaled up by accident does not ask the GPU for the impossible.
constexpr int kMaxPictureSide = 8192;

// "scenes/Studio.scene" -> "Studio": what the author called the scene.
std::string sceneLabel(const std::string &name) {
  std::string label = name;
  if (const size_t slash = label.find_last_of("/\\");
      slash != std::string::npos)
    label.erase(0, slash + 1);
  if (const size_t dot = label.find_last_of('.');
      dot != std::string::npos && dot > 0)
    label.erase(dot);
  return label;
}

int pictureSide(float pixels) {
  return std::clamp(static_cast<int>(std::lround(pixels)), 1, kMaxPictureSide);
}

bool feedMatches(const PhCameraFeed *feed, const std::string &sceneId,
                 const std::string &cameraId, int width, int height) {
  return feed && feed->sceneId() == sceneId && feed->cameraId() == cameraId &&
         feed->width() == width && feed->height() == height;
}

// The scene a camera is in, from the camera alone. Empty when no open scene
// has it -- its scene is not loaded, or it was deleted.
std::string sceneOfCamera(const std::string &cameraId) {
  auto *server = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  const auto runtime = server ? server->findRuntimeForObject(cameraId) : nullptr;
  return runtime ? runtime->lifecycleSnapshot().sceneId : std::string{};
}

} // namespace

struct PhCamera3dSourceComponent2d::Impl {
  std::string sourceCamera;
  // Found from the camera, and kept while that scene is open: looking it up
  // walks every open scene.
  std::string sceneId;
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
  _impl->sceneId.clear();
  notifyPropertyChanged("sourceCamera");
}

const std::string &PhCamera3dSourceComponent2d::getSourceCamera() const {
  return _impl->sourceCamera;
}

std::string PhCamera3dSourceComponent2d::getSourceCameraOptions() const {
  // The leading blank is the empty id, meaning "nothing selected".
  std::string options;
  auto *server = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!server)
    return options;
  for (const auto &info : server->getSceneInfos()) {
    if (info.type != PhScene::SceneType::Scene3D)
      continue;
    // The snapshot each scene publishes, not the live scene: that belongs to
    // its own runtime, on another thread. A scene that has not published yet
    // simply has no cameras to offer this time round.
    const auto runtime = server->getRuntimeForSceneId(info.id);
    const auto directory = runtime ? runtime->latestObjectDirectory() : nullptr;
    if (!directory)
      continue;
    const std::string scene = sceneLabel(info.name);
    for (const auto &entry : directory->objects) {
      if (entry.typeName != "CameraComponent3d")
        continue;
      // A component is known by the node it is on.
      const auto *node = directory->findObject(entry.parentId);
      const std::string &name =
          node && !node->name.empty() ? node->name : entry.name;
      options += "\n" + entry.id + "\t" + scene + " / " + name;
    }
  }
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
  const std::string &cameraId = _impl->sourceCamera;
  auto *server = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  // Look the scene up again once it is no longer open: it may have been
  // closed, or the camera may only now be loaded.
  if (!cameraId.empty() &&
      (_impl->sceneId.empty() || !server ||
       !server->getRuntimeForSceneId(_impl->sceneId)))
    _impl->sceneId = sceneOfCamera(cameraId);
  const std::string &sceneId = _impl->sceneId;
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
      .meta("options_method", "getSourceCameraOptions");
}

#include "scene/PhScene.hpp"

#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhSceneSettings.hpp"
#include "settings/PhSettingsServer.hpp"

struct PhScene::Impl {
  SceneType sceneType;
  SceneState sceneState = SceneState::Stopped;
  bool loaded = false;
  bool autoStart = true;
  bool waitForSources = true;
  bool followDisplay = true;
  PhFrameRate frameRate = PhFrameRate::Fps_60;
  float customFrameRate = 60.0f;
  PhSceneColorMode colorMode = PhSceneColorMode::Sdr;
  uint32_t renderWidth = 1920;
  uint32_t renderHeight = 1080;
};

PhScene::PhScene(SceneType type) : _impl(std::make_unique<Impl>()) {
  _impl->sceneType = type;
  // A scene is its own: a call on it ("create a node") runs on its thread.
  setAffinity(static_cast<const PhScene *>(this));
  // New scenes start at the project's rate and colour; loading one overwrites
  // these from its own serialized values.
  if (const auto *settings = PhSettingsServer::section<PhSceneSettings>()) {
    _impl->frameRate = settings->defaultFrameRate;
    _impl->colorMode = settings->defaultColorMode;
  }
}

PhScene::~PhScene() {
  if (_impl->sceneState != SceneState::Stopped) {
    stop();
  }
}

void PhScene::load() {
  if (_impl->loaded)
    return;
  _impl->loaded = true;
  onSceneLoad();
}

void PhScene::unload() {
  if (!_impl->loaded)
    return;
  if (_impl->sceneState != SceneState::Stopped)
    stop();
  onSceneUnload();
  _impl->loaded = false;
}

bool PhScene::isLoaded() const { return _impl->loaded; }

void PhScene::start() {
  if (_impl->sceneState != SceneState::Stopped || !plays()) {
    return;
  }
  // start() requires a loaded scene: onLoad resolves serialized references
  // (e.g. sprite textures from their asset path).
  if (!_impl->loaded) {
    load();
  }
  _impl->sceneState = SceneState::Running;
  onSceneStart();
}

void PhScene::stop() {
  if (_impl->sceneState == SceneState::Stopped) {
    return;
  }
  onSceneStop();
  _impl->sceneState = SceneState::Stopped;
}

void PhScene::update(double deltaTime) {
  if (_impl->sceneState != SceneState::Running) {
    return;
  }
  onSceneUpdate(deltaTime);
}

void PhScene::step(double deltaTime) { onSceneUpdate(deltaTime); }

void PhScene::pause() {
  if (_impl->sceneState != SceneState::Running) {
    return;
  }
  _impl->sceneState = SceneState::Paused;
  onScenePause();
}

void PhScene::resume() {
  if (_impl->sceneState != SceneState::Paused) {
    return;
  }
  _impl->sceneState = SceneState::Running;
  onSceneResume();
}

PhScene::SceneType PhScene::getSceneType() const { return _impl->sceneType; }

PhScene::SceneState PhScene::getSceneState() const { return _impl->sceneState; }

void PhScene::setRenderTargetSize(uint32_t width, uint32_t height) {
  _impl->renderWidth = width;
  _impl->renderHeight = height;
}

uint32_t PhScene::getRenderTargetWidth() const { return _impl->renderWidth; }
uint32_t PhScene::getRenderTargetHeight() const { return _impl->renderHeight; }

void PhScene::onSceneRender(PhGpuCommandBuffer &) {}
void PhScene::onSceneEvent(const PhEvent &) {}
void PhScene::onSceneEvent(const PhEventEnvelope &event) {
  onSceneEvent(event.event);
}

bool PhScene::isRunning() const {
  return _impl->sceneState == SceneState::Running;
}

void PhScene::setRunning(bool running) {
  if (running)
    start();
  else
    stop();
}

bool PhScene::autoStart() const { return _impl->autoStart; }

void PhScene::setAutoStart(bool autoStart) { _impl->autoStart = autoStart; }

bool PhScene::waitForSources() const { return _impl->waitForSources; }

void PhScene::setWaitForSources(bool wait) {
  if (_impl->waitForSources == wait)
    return;
  _impl->waitForSources = wait;
  notifyPropertyChanged("waitForSources");
}

bool PhScene::followDisplay() const { return _impl->followDisplay; }

void PhScene::setFollowDisplay(bool follow) {
  if (_impl->followDisplay == follow)
    return;
  _impl->followDisplay = follow;
  notifyPropertyChanged("followDisplay");
}

PhFrameRate PhScene::frameRate() const { return _impl->frameRate; }

void PhScene::setFrameRate(PhFrameRate frameRate) {
  _impl->frameRate = frameRate;
}

float PhScene::customFrameRate() const { return _impl->customFrameRate; }

void PhScene::setCustomFrameRate(float fps) { _impl->customFrameRate = fps; }

float PhScene::resolvedFps() const {
  return phFrameRateToFps(_impl->frameRate, _impl->customFrameRate);
}

PhFrameRatio PhScene::resolvedFrameRatio() const {
  return phFrameRateToRatio(_impl->frameRate, _impl->customFrameRate);
}

PhSceneColorMode PhScene::colorMode() const { return _impl->colorMode; }

void PhScene::setColorMode(PhSceneColorMode mode) {
  if (_impl->colorMode == mode)
    return;
  _impl->colorMode = mode;
  notifyPropertyChanged("colorMode");
}

void PhScene::onSceneLoad() {}
void PhScene::onSceneUnload() {}
void PhScene::onSceneStart() {}
void PhScene::onSceneStop() {}
void PhScene::onScenePause() {}
void PhScene::onSceneResume() {}
void PhScene::onSceneUpdate(double) {}

bool PhScene::dispatchEvent(const PhEvent &event) {
  onSceneEvent(event);
  return false;
}

bool PhScene::dispatchEvent(const PhEventEnvelope &event) {
  return dispatchEvent(event.event);
}

void PhScene::flushPendingDeletions() {}

std::vector<PhObject *> PhScene::collectObjects() const { return {}; }

std::vector<PhCameraFeedSource>
PhScene::feedCameras(const PhSceneObjectDirectory &) const {
  return {};
}

PhObject *PhScene::findObjectById(std::string_view id) const {
  if (id.empty())
    return nullptr;
  for (auto *object : collectObjects())
    if (object && object->getId() == id)
      return object;
  return nullptr;
}

PhObject *PhScene::findObjectByIdString(const std::string &id) const {
  return findObjectById(id);
}

void PhScene::setSceneState(SceneState state) { _impl->sceneState = state; }

bool PhScene::saveToFile(const std::string &) const { return false; }

PhArchive PhScene::saveArchive() const { return {}; }

bool PhScene::loadFromFile(const std::string &) { return false; }

PH_REGISTRATION {
  PhEnum<PhSceneColorMode>("SceneColorMode")
      .module("Scene")
      .value("SDR", PhSceneColorMode::Sdr)
      .value("HDR", PhSceneColorMode::Hdr);

  // "running" is transient live state, intentionally not reflected: it must not
  // be serialized nor applied mid-load. Persistence of the running state is
  // carried by "autoStart" (set to isRunning() on save, honored on open).
  PhType<PhScene>("Scene")
      .module("Scene")
      .base_class<PhObject>()
      .type_meta(PhMeta::AssetKind, "scene")
      .type_meta(PhMeta::AssetColor, "#dcdcaa")
      // Every kind of scene -- a plugin's included -- under one "New Asset"
      // group, inherited down the type chain like the kind and colour above.
      .type_meta(PhMeta::Category, "Scene")
      .begin_enum<PhScene::SceneType>("SceneType")
      .value("Scene3D", PhScene::SceneType::Scene3D)
      .value("Scene2D", PhScene::SceneType::Scene2D)
      .value("SceneComposite", PhScene::SceneType::SceneComposite)
      .value("SceneGraph", PhScene::SceneType::SceneGraph)
      .value("Custom", PhScene::SceneType::Custom)
      .end_enum()
      .begin_enum<PhScene::SceneState>("SceneState")
      .value("Stopped", PhScene::SceneState::Stopped)
      .value("Running", PhScene::SceneState::Running)
      .value("Paused", PhScene::SceneState::Paused)
      .end_enum()
      .readonly_property("loaded", &PhScene::isLoaded)
      .readonly_property(
          "sceneType",
          [](const PhScene &s) { return static_cast<int>(s.getSceneType()); })
      .meta(PhMeta::Enum, "SceneType")
      .readonly_property(
          "sceneState",
          [](const PhScene &s) { return static_cast<int>(s.getSceneState()); })
      .meta(PhMeta::Enum, "SceneState")
      .readonly_property("renderTargetWidth",
                         [](const PhScene &s) {
                           return static_cast<int64_t>(
                               s.getRenderTargetWidth());
                         })
      .readonly_property("renderTargetHeight",
                         [](const PhScene &s) {
                           return static_cast<int64_t>(
                               s.getRenderTargetHeight());
                         })
      .readonly_property("resolvedFps", &PhScene::resolvedFps)
      .property("autoStart", &PhScene::autoStart, &PhScene::setAutoStart)
      .meta(PhMeta::EditorVisible, false)
      .property("frameRate", &PhScene::frameRate, &PhScene::setFrameRate)
      .property("customFrameRate", &PhScene::customFrameRate,
                &PhScene::setCustomFrameRate)
      .property("colorMode", &PhScene::colorMode, &PhScene::setColorMode)
      .meta(PhMeta::Description,
            "What the scene draws its pictures in. SDR is what it always "
            "was. HDR draws in linear light, so an HDR source keeps its "
            "highlights and layers blend as light does; each output turns "
            "it into what its signal carries.")
      .property("waitForSources", &PhScene::waitForSources,
                &PhScene::setWaitForSources)
      .property("followDisplay", &PhScene::followDisplay,
                &PhScene::setFollowDisplay)
      .method("saveToFile", &PhScene::saveToFile)
      .params({"path"})
      .method("loadFromFile", &PhScene::loadFromFile)
      .params({"path"})
      .method("load", &PhScene::load)
      .method("unload", &PhScene::unload)
      .method("isLoaded", &PhScene::isLoaded)
      .method("start", &PhScene::start)
      .method("stop", &PhScene::stop)
      .method("update", &PhScene::update)
      .params({"deltaTime"})
      .method("step", &PhScene::step)
      .params({"deltaTime"})
      .defaults({1.0 / 60.0})
      .method("pause", &PhScene::pause)
      .method("resume", &PhScene::resume)
      .method("isRunning", &PhScene::isRunning)
      .method("getSceneType", &PhScene::getSceneType)
      .method("getSceneState", &PhScene::getSceneState)
      .method("setRenderTargetSize", &PhScene::setRenderTargetSize)
      .params({"width", "height"})
      .method("getRenderTargetWidth", &PhScene::getRenderTargetWidth)
      .method("getRenderTargetHeight", &PhScene::getRenderTargetHeight)
      .method("collectObjects", &PhScene::collectObjects)
      .method("findObjectById", &PhScene::findObjectByIdString)
      .params({"id"})
      .method("flushPendingDeletions", &PhScene::flushPendingDeletions);
}

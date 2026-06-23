#include "PhScene.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhReflection.hpp"

struct PhScene::Impl {
  SceneType sceneType;
  SceneState sceneState = SceneState::Stopped;
  bool loaded = false;
  bool autoStart = true;
  PhFrameRate frameRate = PhFrameRate::Fps_60;
  float customFrameRate = 60.0f;
  uint32_t renderWidth = 1920;
  uint32_t renderHeight = 1080;
};

PhScene::PhScene(SceneType type) : _impl(std::make_unique<Impl>()) {
  _impl->sceneType = type;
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
  if (_impl->sceneState != SceneState::Stopped) {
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

PhFrameRate PhScene::frameRate() const { return _impl->frameRate; }

void PhScene::setFrameRate(PhFrameRate frameRate) {
  _impl->frameRate = frameRate;
}

float PhScene::customFrameRate() const { return _impl->customFrameRate; }

void PhScene::setCustomFrameRate(float fps) { _impl->customFrameRate = fps; }

float PhScene::resolvedFps() const {
  return phFrameRateToFps(_impl->frameRate, _impl->customFrameRate);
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

PhObject *PhScene::findObjectById(std::string_view id) const {
  if (id.empty())
    return nullptr;
  for (auto *object : collectObjects())
    if (object && object->getId() == id)
      return object;
  return nullptr;
}

void PhScene::setSceneState(SceneState state) { _impl->sceneState = state; }

PH_REGISTRATION {
  // "running" is transient live state, intentionally not reflected: it must not
  // be serialized nor applied mid-load. Persistence of the running state is
  // carried by "autoStart" (set to isRunning() on save, honored on open).
  PhType<PhScene>("PhScene")
      .base_class<PhObject>()
      .property("autoStart", &PhScene::autoStart, &PhScene::setAutoStart)
      .property_meta("editorVisible", false)
      .property("frameRate", &PhScene::frameRate, &PhScene::setFrameRate)
      .property("customFrameRate", &PhScene::customFrameRate,
                &PhScene::setCustomFrameRate);
}

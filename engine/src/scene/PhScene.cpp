#include "PhScene.hpp"
#include "PhGpuCommandBuffer.hpp"
#include <PhReflection.hpp>
#include <iostream>

struct PhScene::Impl {
  SceneType sceneType;
  SceneState sceneState = SceneState::Stopped;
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

// --- Lifecycle ---

void PhScene::start() {
  if (_impl->sceneState != SceneState::Stopped) {
    std::cerr << "PhScene: already running or paused." << std::endl;
    return;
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

// --- State ---

PhScene::SceneType PhScene::getSceneType() const { return _impl->sceneType; }

PhScene::SceneState PhScene::getSceneState() const {
  return _impl->sceneState;
}

// --- Render target size config ---

void PhScene::setRenderTargetSize(uint32_t width, uint32_t height) {
  _impl->renderWidth = width;
  _impl->renderHeight = height;
}

uint32_t PhScene::getRenderTargetWidth() const { return _impl->renderWidth; }
uint32_t PhScene::getRenderTargetHeight() const { return _impl->renderHeight; }

// --- Hooks (default empty) ---

void PhScene::onSceneRender(PhGpuCommandBuffer &) {}
void PhScene::onSceneStart() {}
void PhScene::onSceneStop() {}
void PhScene::onScenePause() {}
void PhScene::onSceneResume() {}
void PhScene::onSceneUpdate(double) {}

void PhScene::setSceneState(SceneState state) { _impl->sceneState = state; }


PH_REGISTRATION {
  PhType<PhScene>("PhScene")
      .base_class<PhObject>();
}

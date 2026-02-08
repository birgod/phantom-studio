#include "PhSceneServer.hpp"
#include "PhScene.hpp"
#include <algorithm>
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

struct PhSceneServer::Impl {
  bool initialized = false;

  // Thread-safe scene storage
  mutable std::shared_mutex scenesMutex;
  std::unordered_map<std::string, std::shared_ptr<PhScene>> scenes;
};

PhSceneServer::PhSceneServer() : _impl(std::make_unique<Impl>()) {}

PhSceneServer::~PhSceneServer() { finalize(); }

bool PhSceneServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "PhSceneServer already initialized." << std::endl;
    return false;
  }

  std::cout << "PhSceneServer initializing..." << std::endl;

  _impl->initialized = true;

  std::cout << "PhSceneServer initialized successfully." << std::endl;
  return true;
}

void PhSceneServer::finalize() {
  if (!_impl->initialized) {
    return;
  }

  std::cout << "PhSceneServer finalizing..." << std::endl;

  // Stop all scenes before cleanup
  stopAllScenes();

  // Clear all scenes
  {
    std::unique_lock<std::shared_mutex> lock(_impl->scenesMutex);
    _impl->scenes.clear();
  }

  _impl->initialized = false;

  std::cout << "PhSceneServer finalized." << std::endl;
}

bool PhSceneServer::registerScene(const std::string &name,
                                   std::shared_ptr<PhScene> scene) {
  if (!scene) {
    std::cerr << "Cannot register null scene." << std::endl;
    return false;
  }

  std::unique_lock<std::shared_mutex> lock(_impl->scenesMutex);

  if (_impl->scenes.find(name) != _impl->scenes.end()) {
    std::cerr << "Scene with name '" << name << "' already registered."
              << std::endl;
    return false;
  }

  _impl->scenes[name] = scene;
  std::cout << "Scene '" << name << "' registered." << std::endl;
  return true;
}

bool PhSceneServer::unregisterScene(const std::string &name) {
  std::unique_lock<std::shared_mutex> lock(_impl->scenesMutex);

  auto it = _impl->scenes.find(name);
  if (it == _impl->scenes.end()) {
    std::cerr << "Scene with name '" << name << "' not found." << std::endl;
    return false;
  }

  // Stop scene before removing
  if (it->second) {
    it->second->stop();
  }

  _impl->scenes.erase(it);
  std::cout << "Scene '" << name << "' unregistered." << std::endl;
  return true;
}

std::shared_ptr<PhScene>
PhSceneServer::getScene(const std::string &name) const {
  std::shared_lock<std::shared_mutex> lock(_impl->scenesMutex);

  auto it = _impl->scenes.find(name);
  if (it != _impl->scenes.end()) {
    return it->second;
  }

  return nullptr;
}

std::vector<std::string> PhSceneServer::getSceneNames() const {
  std::shared_lock<std::shared_mutex> lock(_impl->scenesMutex);

  std::vector<std::string> names;
  names.reserve(_impl->scenes.size());

  for (const auto &[name, scene] : _impl->scenes) {
    names.push_back(name);
  }

  return names;
}

bool PhSceneServer::hasScene(const std::string &name) const {
  std::shared_lock<std::shared_mutex> lock(_impl->scenesMutex);
  return _impl->scenes.find(name) != _impl->scenes.end();
}

size_t PhSceneServer::getSceneCount() const {
  std::shared_lock<std::shared_mutex> lock(_impl->scenesMutex);
  return _impl->scenes.size();
}

void PhSceneServer::startAllScenes() {
  std::shared_lock<std::shared_mutex> lock(_impl->scenesMutex);

  for (auto &[name, scene] : _impl->scenes) {
    if (scene) {
      std::cout << "Starting scene '" << name << "'..." << std::endl;
      scene->start();
    }
  }
}

void PhSceneServer::stopAllScenes() {
  std::shared_lock<std::shared_mutex> lock(_impl->scenesMutex);

  for (auto &[name, scene] : _impl->scenes) {
    if (scene) {
      std::cout << "Stopping scene '" << name << "'..." << std::endl;
      scene->stop();
    }
  }
}

void PhSceneServer::pauseAllScenes() {
  std::shared_lock<std::shared_mutex> lock(_impl->scenesMutex);

  for (auto &[name, scene] : _impl->scenes) {
    if (scene) {
      std::cout << "Pausing scene '" << name << "'..." << std::endl;
      scene->pause();
    }
  }
}

void PhSceneServer::resumeAllScenes() {
  std::shared_lock<std::shared_mutex> lock(_impl->scenesMutex);

  for (auto &[name, scene] : _impl->scenes) {
    if (scene) {
      std::cout << "Resuming scene '" << name << "'..." << std::endl;
      scene->resume();
    }
  }
}

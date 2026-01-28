#include "PhGraphicsServer.hpp"
#include "PhGpuDevice.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <iostream>

struct PhGraphicsServer::Impl {
  std::unique_ptr<PhGpuDevice> device;
  bool initialized = false;
  bool ownsSDL = false;
};

PhGraphicsServer::PhGraphicsServer() : _impl(std::make_unique<Impl>()) {}

PhGraphicsServer::~PhGraphicsServer() { finalize(); }

bool PhGraphicsServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "Error: PhGraphicsServer already initialized." << std::endl;
    return false;
  }

  std::cout << "PhGraphicsServer Initializing..." << std::endl;

  // Initialize SDL (same as working sample code)
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::cerr << "Error: Failed to initialize SDL: " << SDL_GetError()
              << std::endl;
    return false;
  }
  _impl->ownsSDL = true;

  // Create PhGpuDevice
  _impl->device = std::make_unique<PhGpuDevice>();

  if (!_impl->device->initialize(true)) {
    std::cerr << "Error: Failed to initialize PhGpuDevice." << std::endl;
    _impl->device.reset();
    SDL_Quit();
    _impl->ownsSDL = false;
    return false;
  }

  _impl->initialized = true;
  std::cout << "PhGraphicsServer Initialized: " << _impl->device->getDeviceName()
            << std::endl;
  return true;
}

void PhGraphicsServer::finalize() {
  if (!_impl->initialized) {
    return;
  }

  std::cout << "PhGraphicsServer Finalizing..." << std::endl;

  if (_impl->device) {
    _impl->device->finalize();
    _impl->device.reset();
  }

  if (_impl->ownsSDL) {
    SDL_Quit();
    _impl->ownsSDL = false;
  }

  _impl->initialized = false;
  std::cout << "PhGraphicsServer Finalized." << std::endl;
}

bool PhGraphicsServer::isInitialized() const { return _impl->initialized; }

PhGpuDevice *PhGraphicsServer::getDevice() { return _impl->device.get(); }

const PhGpuDevice *PhGraphicsServer::getDevice() const {
  return _impl->device.get();
}

SDL_GPUDevice *PhGraphicsServer::nativeDevice() {
  if (_impl->device) {
    return static_cast<SDL_GPUDevice *>(_impl->device->nativeDevice());
  }
  return nullptr;
}

const SDL_GPUDevice *PhGraphicsServer::nativeDevice() const {
  if (_impl->device) {
    return static_cast<const SDL_GPUDevice *>(_impl->device->nativeDevice());
  }
  return nullptr;
}

PH_REGISTRATION {
  PhType<PhGraphicsServer>("PhGraphicsServer")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhServerInterface>()
      .method("initialize", &PhGraphicsServer::initialize)
      .method("finalize", &PhGraphicsServer::finalize)
      .method("isInitialized", &PhGraphicsServer::isInitialized);
}

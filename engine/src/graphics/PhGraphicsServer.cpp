#include "PhGraphicsServer.hpp"
#include "PhGpuDevice.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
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

  // Initialize SDL Video subsystem if not already initialized
  if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO)) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      std::cerr << "Error: Failed to initialize SDL Video: " << SDL_GetError()
                << std::endl;
      return false;
    }
    _impl->ownsSDL = true;
  }

  _impl->device = std::make_unique<PhGpuDevice>();

  if (!_impl->device->initialize()) {
    std::cerr << "Error: Failed to initialize PhGpuDevice." << std::endl;
    _impl->device.reset();
    if (_impl->ownsSDL) {
      SDL_QuitSubSystem(SDL_INIT_VIDEO);
      _impl->ownsSDL = false;
    }
    return false;
  }

  _impl->initialized = true;
  std::cout << "PhGraphicsServer Initialized Successfully." << std::endl;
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
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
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

PH_REGISTRATION {
  PhType<PhGraphicsServer>("PhGraphicsServer")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhServerInterface>()
      .method("initialize", &PhGraphicsServer::initialize)
      .method("finalize", &PhGraphicsServer::finalize)
      .method("isInitialized", &PhGraphicsServer::isInitialized);
}

#include "PhGraphicsServer.hpp"
#include "PhGpuDevice.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

struct PhGraphicsServer::Impl {
  std::unique_ptr<PhGpuDevice> device;
  bool initialized = false;
  bool ownsSDL = false;
};

PhGraphicsServer::PhGraphicsServer() : _impl(std::make_unique<Impl>()) {}

PhGraphicsServer::~PhGraphicsServer() { finalize(); }

bool PhGraphicsServer::initialize() {
  if (_impl->initialized)
    return false;

  if (!SDL_Init(SDL_INIT_VIDEO))
    return false;
  _impl->ownsSDL = true;

  _impl->device = std::make_unique<PhGpuDevice>();

  if (!_impl->device->initialize(true)) {
    _impl->device.reset();
    SDL_Quit();
    _impl->ownsSDL = false;
    return false;
  }

  _impl->initialized = true;
  return true;
}

void PhGraphicsServer::finalize() {
  if (!_impl->initialized)
    return;

  if (_impl->device) {
    _impl->device->finalize();
    _impl->device.reset();
  }

  if (_impl->ownsSDL) {
    SDL_Quit();
    _impl->ownsSDL = false;
  }

  _impl->initialized = false;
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

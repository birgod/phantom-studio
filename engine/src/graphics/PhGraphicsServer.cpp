#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"
#include <iostream>

struct PhGraphicsServer::Impl {
  std::unique_ptr<PhGpuGraphics> graphics;
  bool initialized = false;
  int width = 800;
  int height = 600;
};

PhGraphicsServer::PhGraphicsServer() : _impl(std::make_unique<Impl>()) {
  _impl->graphics = std::make_unique<PhGpuGraphics>();
}

PhGraphicsServer::~PhGraphicsServer() { finalize(); }

bool PhGraphicsServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "Error: PhGraphicsServer already initialized." << std::endl;
    return false;
  }

  std::cout << "PhGraphicsServer Initializing..." << std::endl;

  auto future = _impl->graphics->initialize(_impl->width, _impl->height);
  bool success = future.get();

  if (!success) {
    std::cerr << "Error: Failed to initialize PhGpuGraphics." << std::endl;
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

  _impl->graphics->shutdown().wait();

  _impl->initialized = false;
  std::cout << "PhGraphicsServer Finalized." << std::endl;
}

PhGpuGraphics *PhGraphicsServer::getGraphics() { return _impl->graphics.get(); }

const PhGpuGraphics *PhGraphicsServer::getGraphics() const {
  return _impl->graphics.get();
}

bool PhGraphicsServer::isInitialized() const { return _impl->initialized; }

PH_REGISTRATION {
  PhType<PhGraphicsServer>("PhGraphicsServer")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhServerInterface>()
      .method("initialize", &PhGraphicsServer::initialize)
      .method("finalize", &PhGraphicsServer::finalize)
      .method("getGraphics",
              static_cast<PhGpuGraphics *(PhGraphicsServer::*)()>(
                  &PhGraphicsServer::getGraphics))
      .method("isInitialized", &PhGraphicsServer::isInitialized);
}

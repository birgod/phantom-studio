#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"
#include <iostream>

struct PhGraphicsServer::Impl {
  std::unique_ptr<PhGraphics> graphics;
  bool initialized = false;
  int width = 800;
  int height = 600;
};

PhGraphicsServer::PhGraphicsServer() : _impl(std::make_unique<Impl>()) {
  _impl->graphics = std::make_unique<PhGraphics>();
}

PhGraphicsServer::~PhGraphicsServer() { finalize(); }

bool PhGraphicsServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "Error: PhGraphicsServer already initialized." << std::endl;
    return false;
  }

  std::cout << "PhGraphicsServer Initializing..." << std::endl;

  // Initialize graphics system
  auto future = _impl->graphics->initialize(_impl->width, _impl->height);
  bool success = future.get();

  if (!success) {
    std::cerr << "Error: Failed to initialize PhGraphics." << std::endl;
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

  // Shutdown graphics system
  _impl->graphics->shutdown().wait();

  _impl->initialized = false;
  std::cout << "PhGraphicsServer Finalized." << std::endl;
}

PhGraphics *PhGraphicsServer::getGraphics() { return _impl->graphics.get(); }

const PhGraphics *PhGraphicsServer::getGraphics() const {
  return _impl->graphics.get();
}

bool PhGraphicsServer::isInitialized() const { return _impl->initialized; }

// Registration
PH_REGISTRATION {
  PhType<PhGraphicsServer>("PhGraphicsServer")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhServerInterface>()
      .method("initialize", &PhGraphicsServer::initialize)
      .method("finalize", &PhGraphicsServer::finalize)
      .method("getGraphics",
              PhOverload<PhGraphics *()>::of(&PhGraphicsServer::getGraphics))
      .method("isInitialized", &PhGraphicsServer::isInitialized);
}

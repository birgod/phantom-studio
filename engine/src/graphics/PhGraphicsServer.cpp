#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"
#include <iostream>

struct PhGraphicsServer::Impl {
  bool initialized = false;
};

PhGraphicsServer::PhGraphicsServer() : _impl(std::make_unique<Impl>()) {}

PhGraphicsServer::~PhGraphicsServer() { finalize(); }

bool PhGraphicsServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "Error: PhGraphicsServer already initialized." << std::endl;
    return false;
  }

  std::cout << "PhGraphicsServer Initializing..." << std::endl;

  // TODO: Initialize PhGpuDevice here

  _impl->initialized = true;
  std::cout << "PhGraphicsServer Initialized Successfully." << std::endl;
  return true;
}

void PhGraphicsServer::finalize() {
  if (!_impl->initialized) {
    return;
  }

  std::cout << "PhGraphicsServer Finalizing..." << std::endl;

  // TODO: Finalize PhGpuDevice here

  _impl->initialized = false;
  std::cout << "PhGraphicsServer Finalized." << std::endl;
}

bool PhGraphicsServer::isInitialized() const { return _impl->initialized; }

PH_REGISTRATION {
  PhType<PhGraphicsServer>("PhGraphicsServer")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhServerInterface>()
      .method("initialize", &PhGraphicsServer::initialize)
      .method("finalize", &PhGraphicsServer::finalize)
      .method("isInitialized", &PhGraphicsServer::isInitialized);
}

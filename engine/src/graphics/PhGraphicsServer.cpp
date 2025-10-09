#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"
#include <future>
#include <iostream>

struct PhGraphicsServer::Impl {
  std::unique_ptr<PhGpuGraphics> graphics;
  bool initialized = false;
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

  auto future = _impl->graphics->initialize();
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

  if (_impl->graphics) {
    _impl->graphics->shutdown().wait();
  }

  _impl->initialized = false;
  std::cout << "PhGraphicsServer Finalized." << std::endl;
}

PhGpuGraphics *PhGraphicsServer::getGraphics() { return _impl->graphics.get(); }

const PhGpuGraphics *PhGraphicsServer::getGraphics() const {
  return _impl->graphics.get();
}

PhGpuHandle PhGraphicsServer::createTexture2d(int width, int height,
                                              PhGpuTexture::Format format,
                                              const void *data, size_t dataSize,
                                              PhGpuTexture::Usage usage) {
  if (!_impl->graphics) {
    return PhGpuHandle::Invalid();
  }
  return _impl->graphics->createTexture2d(width, height, format, data, dataSize,
                                          usage);
}

PhGpuHandle PhGraphicsServer::createFrameBuffer(PhGpuHandle colorTexture,
                                                PhGpuHandle depthTexture) {
  if (!_impl->graphics) {
    return PhGpuHandle::Invalid();
  }
  return _impl->graphics->createFrameBuffer(colorTexture, depthTexture);
}

void PhGraphicsServer::destroyFrameBuffer(PhGpuHandle handle) {
  if (_impl->graphics) {
    _impl->graphics->destroyFrameBuffer(handle);
  }
}

void PhGraphicsServer::destroyTexture(PhGpuHandle handle) {
  if (_impl->graphics) {
    _impl->graphics->destroyTexture(handle);
  }
}

PhGpuResourceState
PhGraphicsServer::getResourceState(PhGpuHandle handle) const {
  if (!_impl->graphics) {
    return PhGpuResourceState::Invalid;
  }
  return _impl->graphics->getResourceState(handle);
}

bool PhGraphicsServer::isResourceReady(PhGpuHandle handle) const {
  if (!_impl->graphics) {
    return false;
  }
  return _impl->graphics->isResourceReady(handle);
}

std::shared_future<void> PhGraphicsServer::waitForResource(PhGpuHandle handle) {
  if (!_impl->graphics) {
    std::promise<void> promise;
    promise.set_value();
    return promise.get_future().share();
  }
  return _impl->graphics->waitForResource(handle);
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
      .method("isInitialized", &PhGraphicsServer::isInitialized)
      .method("createTexture2d",
              static_cast<PhGpuHandle (PhGraphicsServer::*)(
                  int, int, PhGpuTexture::Format, const void *, size_t,
                  PhGpuTexture::Usage)>(&PhGraphicsServer::createTexture2d))
      .method("createFrameBuffer", &PhGraphicsServer::createFrameBuffer)
      .method("destroyFrameBuffer", &PhGraphicsServer::destroyFrameBuffer)
      .method("destroyTexture", &PhGraphicsServer::destroyTexture)
      .method("getResourceState", &PhGraphicsServer::getResourceState)
      .method("isResourceReady", &PhGraphicsServer::isResourceReady);
}

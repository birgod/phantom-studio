#include "PhGpuCommandBuffer.hpp"
#include "PhGpuTexture.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <iostream>

struct PhGpuCommandBuffer::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUCommandBuffer *commandBuffer = nullptr;
  SDL_GPURenderPass *renderPass = nullptr;
};

PhGpuCommandBuffer::PhGpuCommandBuffer() : _impl(std::make_unique<Impl>()) {}

PhGpuCommandBuffer::~PhGpuCommandBuffer() = default;

PhGpuCommandBuffer::PhGpuCommandBuffer(PhGpuCommandBuffer &&) noexcept = default;
PhGpuCommandBuffer &
PhGpuCommandBuffer::operator=(PhGpuCommandBuffer &&) noexcept = default;

bool PhGpuCommandBuffer::isValid() const {
  return _impl->commandBuffer != nullptr;
}

bool PhGpuCommandBuffer::beginRenderPass(
    const PhGpuColorTargetInfo *colorTargets, uint32_t colorTargetCount,
    const PhGpuDepthStencilTargetInfo *depthStencilTarget) {
  if (!_impl->commandBuffer) {
    std::cerr << "Error: Command buffer is not valid." << std::endl;
    return false;
  }

  if (_impl->renderPass) {
    std::cerr << "Error: Render pass already in progress." << std::endl;
    return false;
  }

  // Convert color targets
  std::vector<SDL_GPUColorTargetInfo> sdlColorTargets(colorTargetCount);
  for (uint32_t i = 0; i < colorTargetCount; ++i) {
    auto &src = colorTargets[i];
    auto &dst = sdlColorTargets[i];
    dst = {};
    dst.texture = src.texture
                      ? static_cast<SDL_GPUTexture *>(src.texture->nativeTexture())
                      : nullptr;
    dst.clear_color = {src.clearColor.r, src.clearColor.g, src.clearColor.b,
                       src.clearColor.a};
    dst.load_op =
        src.clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    dst.store_op =
        src.store ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
  }

  // Convert depth stencil target
  SDL_GPUDepthStencilTargetInfo sdlDepthStencil{};
  SDL_GPUDepthStencilTargetInfo *sdlDepthStencilPtr = nullptr;

  if (depthStencilTarget && depthStencilTarget->texture) {
    sdlDepthStencil.texture = static_cast<SDL_GPUTexture *>(
        depthStencilTarget->texture->nativeTexture());
    sdlDepthStencil.clear_depth = depthStencilTarget->clearDepth;
    sdlDepthStencil.clear_stencil = depthStencilTarget->clearStencil;
    sdlDepthStencil.load_op = depthStencilTarget->clearDepthEnabled
                                  ? SDL_GPU_LOADOP_CLEAR
                                  : SDL_GPU_LOADOP_LOAD;
    sdlDepthStencil.store_op = depthStencilTarget->storeDepth
                                   ? SDL_GPU_STOREOP_STORE
                                   : SDL_GPU_STOREOP_DONT_CARE;
    sdlDepthStencil.stencil_load_op = depthStencilTarget->clearStencilEnabled
                                          ? SDL_GPU_LOADOP_CLEAR
                                          : SDL_GPU_LOADOP_LOAD;
    sdlDepthStencil.stencil_store_op = depthStencilTarget->storeStencil
                                           ? SDL_GPU_STOREOP_STORE
                                           : SDL_GPU_STOREOP_DONT_CARE;
    sdlDepthStencilPtr = &sdlDepthStencil;
  }

  _impl->renderPass = SDL_BeginGPURenderPass(
      _impl->commandBuffer, sdlColorTargets.data(), colorTargetCount,
      sdlDepthStencilPtr);

  if (!_impl->renderPass) {
    std::cerr << "Error: Failed to begin render pass: " << SDL_GetError()
              << std::endl;
    return false;
  }

  return true;
}

void PhGpuCommandBuffer::endRenderPass() {
  if (_impl->renderPass) {
    SDL_EndGPURenderPass(_impl->renderPass);
    _impl->renderPass = nullptr;
  }
}

void PhGpuCommandBuffer::initInternal(void *device, void *commandBuffer) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->commandBuffer = static_cast<SDL_GPUCommandBuffer *>(commandBuffer);
}

void PhGpuCommandBuffer::invalidate() {
  _impl->commandBuffer = nullptr;
  _impl->renderPass = nullptr;
}

void *PhGpuCommandBuffer::nativeCommandBuffer() const {
  return _impl->commandBuffer;
}

PH_REGISTRATION {
  PhType<PhGpuCommandBuffer>("PhGpuCommandBuffer")
      .constructor<>()
      .method("isValid", &PhGpuCommandBuffer::isValid)
      .method("endRenderPass", &PhGpuCommandBuffer::endRenderPass);
}

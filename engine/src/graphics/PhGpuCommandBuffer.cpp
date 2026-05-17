#include "PhGpuCommandBuffer.hpp"
#include "PhGpuTexture.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuSampler.hpp"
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

void PhGpuCommandBuffer::bindGraphicsPipeline(PhGpuPipeline &pipeline) {
  if (!_impl->renderPass) {
    std::cerr << "Error: Cannot bind pipeline outside of render pass."
              << std::endl;
    return;
  }

  if (!pipeline.isValid()) {
    std::cerr << "Error: Pipeline is not valid." << std::endl;
    return;
  }

  SDL_BindGPUGraphicsPipeline(
      _impl->renderPass,
      static_cast<SDL_GPUGraphicsPipeline *>(pipeline.nativePipeline()));
}

void PhGpuCommandBuffer::bindVertexBuffer(uint32_t binding, PhGpuBuffer &buffer,
                                           uint32_t offset) {
  if (!_impl->renderPass) {
    std::cerr << "Error: Cannot bind vertex buffer outside of render pass."
              << std::endl;
    return;
  }

  if (!buffer.isValid()) {
    std::cerr << "Error: Buffer is not valid." << std::endl;
    return;
  }

  SDL_GPUBufferBinding bufferBinding{};
  bufferBinding.buffer = static_cast<SDL_GPUBuffer *>(buffer.nativeBuffer());
  bufferBinding.offset = offset;

  SDL_BindGPUVertexBuffers(_impl->renderPass, binding, &bufferBinding, 1);
}

void PhGpuCommandBuffer::bindIndexBuffer(PhGpuBuffer &buffer, uint32_t offset,
                                          bool use16BitIndices) {
  if (!_impl->renderPass) {
    std::cerr << "Error: Cannot bind index buffer outside of render pass."
              << std::endl;
    return;
  }

  if (!buffer.isValid()) {
    std::cerr << "Error: Buffer is not valid." << std::endl;
    return;
  }

  SDL_GPUBufferBinding bufferBinding{};
  bufferBinding.buffer = static_cast<SDL_GPUBuffer *>(buffer.nativeBuffer());
  bufferBinding.offset = offset;

  SDL_GPUIndexElementSize indexSize = use16BitIndices
                                          ? SDL_GPU_INDEXELEMENTSIZE_16BIT
                                          : SDL_GPU_INDEXELEMENTSIZE_32BIT;

  SDL_BindGPUIndexBuffer(_impl->renderPass, &bufferBinding, indexSize);
}

void PhGpuCommandBuffer::bindFragmentSampler(uint32_t slot,
                                              PhGpuTexture &texture,
                                              PhGpuSampler &sampler) {
  if (!_impl->renderPass) {
    std::cerr << "Error: Cannot bind sampler outside of render pass."
              << std::endl;
    return;
  }

  if (!texture.isValid()) {
    std::cerr << "Error: Texture is not valid." << std::endl;
    return;
  }

  if (!sampler.isValid()) {
    std::cerr << "Error: Sampler is not valid." << std::endl;
    return;
  }

  SDL_GPUTextureSamplerBinding binding{};
  binding.texture = static_cast<SDL_GPUTexture *>(texture.nativeTexture());
  binding.sampler = static_cast<SDL_GPUSampler *>(sampler.nativeSampler());

  SDL_BindGPUFragmentSamplers(_impl->renderPass, slot, &binding, 1);
}

void PhGpuCommandBuffer::pushVertexUniformData(uint32_t slot,
                                               const PhByteArray &data) {
  if (!_impl->commandBuffer) {
    std::cerr << "Error: Command buffer is not valid." << std::endl;
    return;
  }

  SDL_PushGPUVertexUniformData(_impl->commandBuffer, slot, data.data(),
                               static_cast<uint32_t>(data.size()));
}

void PhGpuCommandBuffer::pushFragmentUniformData(uint32_t slot,
                                                 const PhByteArray &data) {
  if (!_impl->commandBuffer) {
    std::cerr << "Error: Command buffer is not valid." << std::endl;
    return;
  }
  SDL_PushGPUFragmentUniformData(_impl->commandBuffer, slot, data.data(),
                                 static_cast<uint32_t>(data.size()));
}

void PhGpuCommandBuffer::setViewport(float x, float y, float width,
                                      float height, float minDepth,
                                      float maxDepth) {
  if (!_impl->renderPass) {
    std::cerr << "Error: Cannot set viewport outside of render pass."
              << std::endl;
    return;
  }

  SDL_GPUViewport viewport{};
  viewport.x = x;
  viewport.y = y;
  viewport.w = width;
  viewport.h = height;
  viewport.min_depth = minDepth;
  viewport.max_depth = maxDepth;

  SDL_SetGPUViewport(_impl->renderPass, &viewport);
}

void PhGpuCommandBuffer::setScissor(int32_t x, int32_t y, int32_t width,
                                     int32_t height) {
  if (!_impl->renderPass) {
    std::cerr << "Error: Cannot set scissor outside of render pass."
              << std::endl;
    return;
  }

  SDL_Rect scissor{};
  scissor.x = x;
  scissor.y = y;
  scissor.w = width;
  scissor.h = height;

  SDL_SetGPUScissor(_impl->renderPass, &scissor);
}

void PhGpuCommandBuffer::draw(uint32_t vertexCount, uint32_t instanceCount,
                               uint32_t firstVertex, uint32_t firstInstance) {
  if (!_impl->renderPass) {
    std::cerr << "Error: Cannot draw outside of render pass." << std::endl;
    return;
  }

  SDL_DrawGPUPrimitives(_impl->renderPass, vertexCount, instanceCount,
                        firstVertex, firstInstance);
}

void PhGpuCommandBuffer::drawIndexed(uint32_t indexCount,
                                      uint32_t instanceCount,
                                      uint32_t firstIndex, int32_t vertexOffset,
                                      uint32_t firstInstance) {
  if (!_impl->renderPass) {
    std::cerr << "Error: Cannot draw indexed outside of render pass."
              << std::endl;
    return;
  }

  SDL_DrawGPUIndexedPrimitives(_impl->renderPass, indexCount, instanceCount,
                                firstIndex, vertexOffset, firstInstance);
}

bool PhGpuCommandBuffer::submit() {
  if (!_impl->commandBuffer) {
    std::cerr << "Error: Command buffer is not valid." << std::endl;
    return false;
  }

  bool result = SDL_SubmitGPUCommandBuffer(_impl->commandBuffer);
  if (!result) {
    std::cerr << "Error: Failed to submit command buffer: " << SDL_GetError()
              << std::endl;
  }

  // Wait for GPU to finish
  SDL_WaitForGPUIdle(_impl->device);

  // Invalidate after submission
  invalidate();

  return result;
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

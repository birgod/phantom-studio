#include "gpu/PhGpuCommandBuffer.hpp"

#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuFence.hpp"
#include "gpu/PhGpuMeter.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <vector>

#include <SDL3/SDL_gpu.h>

struct PhGpuCommandBuffer::Impl {
  std::weak_ptr<SDL_GPUDevice> device;
  SDL_GPUCommandBuffer *commandBuffer = nullptr;
  SDL_GPURenderPass *renderPass = nullptr;
  SDL_GPUComputePass *computePass = nullptr;
  // The open pass's attachments, as SDL measures them for its scissor check.
  uint32_t targetWidth = UINT32_MAX;
  uint32_t targetHeight = UINT32_MAX;
  PhGpuTextureFormat depthStencilFormat = PhGpuTextureFormat::Unknown;
  PhGpuViewport viewport;
  // SDL forbids cancelling a command buffer once it holds a swapchain texture;
  // such a buffer can only be submitted.
  bool swapchainAcquired = false;
};

PhGpuCommandBuffer::PhGpuCommandBuffer() : _impl(std::make_unique<Impl>()) {}

// A command buffer SDL handed out must go back to it -- submitted or cancelled
// -- or it is never recycled, together with its allocator and whatever it
// holds on to. A caller that bails out early (no swapchain image this frame, a
// failed pass) and drops it leaks one per skip of an output window skipping
// frames -- ~24MB/s, until the process runs out of commit and the device is
// lost.
PhGpuCommandBuffer::~PhGpuCommandBuffer() {
  const std::shared_ptr<SDL_GPUDevice> gpu =
      _impl ? _impl->device.lock() : nullptr;
  // Nothing to end or to cancel once the device is gone: its command buffers
  // went with it.
  if (!_impl || !_impl->commandBuffer || !gpu)
    return;
  if (_impl->renderPass)
    SDL_EndGPURenderPass(_impl->renderPass);
  if (_impl->computePass)
    SDL_EndGPUComputePass(_impl->computePass);
  if (_impl->swapchainAcquired)
    SDL_SubmitGPUCommandBuffer(_impl->commandBuffer);
  else
    SDL_CancelGPUCommandBuffer(_impl->commandBuffer);
}

PhGpuCommandBuffer::PhGpuCommandBuffer(PhGpuCommandBuffer &&) noexcept =
    default;
PhGpuCommandBuffer &
PhGpuCommandBuffer::operator=(PhGpuCommandBuffer &&) noexcept = default;

bool PhGpuCommandBuffer::isValid() const {
  return _impl->commandBuffer != nullptr;
}

bool PhGpuCommandBuffer::acquireSwapchainTexture(void *nativeWindow,
                                                 PhGpuTexture &outTexture,
                                                 uint32_t &width,
                                                 uint32_t &height, bool wait) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  width = 0;
  height = 0;
  if (!_impl->commandBuffer || !nativeWindow)
    return false;

  auto *window = static_cast<SDL_Window *>(nativeWindow);
  SDL_GPUTexture *texture = nullptr;
  Uint32 w = 0, h = 0;
  const bool ok = wait ? SDL_WaitAndAcquireGPUSwapchainTexture(
                             _impl->commandBuffer, window, &texture, &w, &h)
                       : SDL_AcquireGPUSwapchainTexture(
                             _impl->commandBuffer, window, &texture, &w, &h);
  if (!ok || !texture)
    return false;
  _impl->swapchainAcquired = true;

  PhGpuTextureDesc desc;
  desc.type = PhGpuTextureType::Texture2D;
  desc.usage = PhGpuTextureUsage::ColorTarget;
  desc.width = w;
  desc.height = h;
  desc.mipLevels = 1;
  switch (SDL_GetGPUSwapchainTextureFormat(gpu.get(), window)) {
  case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
    desc.format = PhGpuTextureFormat::RGBA8;
    break;
  case SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM: // an HDR10 swapchain
    desc.format = PhGpuTextureFormat::RGB10A2;
    break;
  default:
    desc.format = PhGpuTextureFormat::BGRA8;
    break;
  }

  outTexture.initBorrowed(_impl->device, texture, desc);
  width = w;
  height = h;
  return true;
}

void PhGpuCommandBuffer::blitTexture(PhGpuTexture &src, PhGpuTexture &dst,
                                     int dstX, int dstY, int dstW, int dstH,
                                     const PhColor &clearColor, int srcX,
                                     int srcY, int srcW, int srcH,
                                     bool clearDst) {
  if (!_impl->commandBuffer || _impl->renderPass)
    return;
  if (!src.isValid() || !dst.isValid())
    return;

  // A non-positive source size means "whole source".
  const bool fullSrc = srcW <= 0 || srcH <= 0;

  SDL_GPUBlitInfo info{};
  info.source.texture = static_cast<SDL_GPUTexture *>(src.nativeTexture());
  info.source.x = fullSrc ? 0 : static_cast<Uint32>(srcX);
  info.source.y = fullSrc ? 0 : static_cast<Uint32>(srcY);
  info.source.w = fullSrc ? src.width() : static_cast<Uint32>(srcW);
  info.source.h = fullSrc ? src.height() : static_cast<Uint32>(srcH);
  info.destination.texture = static_cast<SDL_GPUTexture *>(dst.nativeTexture());
  info.destination.x = static_cast<Uint32>(dstX);
  info.destination.y = static_cast<Uint32>(dstY);
  info.destination.w = static_cast<Uint32>(dstW);
  info.destination.h = static_cast<Uint32>(dstH);
  info.load_op = clearDst ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
  info.clear_color = {clearColor.r, clearColor.g, clearColor.b, clearColor.a};
  info.filter = SDL_GPU_FILTER_LINEAR;
  SDL_BlitGPUTexture(_impl->commandBuffer, &info);
}

void PhGpuCommandBuffer::blitToLayer(PhGpuTexture &src, uint32_t srcLevel,
                                     PhGpuTexture &dst, uint32_t layer) {
  if (!_impl->commandBuffer || _impl->renderPass)
    return;
  if (!src.isValid() || !dst.isValid() || srcLevel >= src.mipLevels() ||
      layer >= dst.depthOrLayers())
    return;

  SDL_GPUBlitInfo info{};
  info.source.texture = static_cast<SDL_GPUTexture *>(src.nativeTexture());
  info.source.mip_level = srcLevel;
  info.source.w = std::max(src.width() >> srcLevel, 1u);
  info.source.h = std::max(src.height() >> srcLevel, 1u);
  info.destination.texture = static_cast<SDL_GPUTexture *>(dst.nativeTexture());
  info.destination.layer_or_depth_plane = layer;
  info.destination.w = dst.width();
  info.destination.h = dst.height();
  info.load_op = SDL_GPU_LOADOP_DONT_CARE;
  // Of the same size each texel is its own, and stays exactly that.
  const bool same =
      info.source.w == dst.width() && info.source.h == dst.height();
  info.filter = same ? SDL_GPU_FILTER_NEAREST : SDL_GPU_FILTER_LINEAR;
  SDL_BlitGPUTexture(_impl->commandBuffer, &info);
}

bool PhGpuCommandBuffer::beginRenderPass(
    const PhGpuColorTargetInfo *colorTargets, uint32_t colorTargetCount,
    const PhGpuDepthStencilTargetInfo *depthStencilTarget) {
  if (!_impl->commandBuffer)
    return false;

  if (_impl->renderPass)
    return false;

  std::vector<SDL_GPUColorTargetInfo> sdlColorTargets(colorTargetCount);
  for (uint32_t i = 0; i < colorTargetCount; ++i) {
    auto &src = colorTargets[i];
    auto &dst = sdlColorTargets[i];
    dst = {};
    dst.texture =
        src.texture
            ? static_cast<SDL_GPUTexture *>(src.texture->nativeTexture())
            : nullptr;
    dst.clear_color = {src.clearColor.r, src.clearColor.g, src.clearColor.b,
                       src.clearColor.a};
    dst.load_op = src.clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    dst.mip_level = src.mipLevel;
    dst.cycle = src.cycle;
    dst.cycle_resolve_texture = src.cycleResolveTexture;
    if (src.resolveTexture) {
      dst.resolve_texture =
          static_cast<SDL_GPUTexture *>(src.resolveTexture->nativeTexture());
      dst.store_op = src.keepSamples ? SDL_GPU_STOREOP_RESOLVE_AND_STORE
                                     : SDL_GPU_STOREOP_RESOLVE;
    } else {
      dst.store_op =
          src.store ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
    }
  }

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

  _impl->renderPass =
      SDL_BeginGPURenderPass(_impl->commandBuffer, sdlColorTargets.data(),
                             colorTargetCount, sdlDepthStencilPtr);

  if (!_impl->renderPass)
    return false;

  _impl->viewport = {};
  _impl->depthStencilFormat = sdlDepthStencilPtr
                                  ? depthStencilTarget->texture->format()
                                  : PhGpuTextureFormat::Unknown;
  _impl->targetWidth = UINT32_MAX;
  _impl->targetHeight = UINT32_MAX;
  for (uint32_t i = 0; i < colorTargetCount; ++i) {
    if (const PhGpuTexture *texture = colorTargets[i].texture) {
      _impl->targetWidth = std::min(_impl->targetWidth, texture->width());
      _impl->targetHeight = std::min(_impl->targetHeight, texture->height());
    }
  }
  return true;
}

bool PhGpuCommandBuffer::copyBuffer(const PhGpuBuffer &src, PhGpuBuffer &dst,
                                    uint32_t bytes) {
  if (!_impl->commandBuffer || _impl->renderPass || _impl->computePass ||
      !src.isValid() || !dst.isValid() || bytes == 0 || bytes > src.size() ||
      bytes > dst.size())
    return false;
  SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(_impl->commandBuffer);
  if (!pass)
    return false;
  SDL_GPUBufferLocation from{};
  from.buffer = static_cast<SDL_GPUBuffer *>(src.nativeBuffer());
  SDL_GPUBufferLocation to{};
  to.buffer = static_cast<SDL_GPUBuffer *>(dst.nativeBuffer());
  // What was in it may still be read by what was drawn before.
  SDL_CopyGPUBufferToBuffer(pass, &from, &to, bytes, true);
  SDL_EndGPUCopyPass(pass);
  return true;
}

void PhGpuCommandBuffer::generateMipmaps(PhGpuTexture &texture) {
  if (!_impl->commandBuffer || _impl->renderPass)
    return;
  if (!texture.isValid() || texture.mipLevels() <= 1)
    return;
  SDL_GenerateMipmapsForGPUTexture(
      _impl->commandBuffer,
      static_cast<SDL_GPUTexture *>(texture.nativeTexture()));
}

void PhGpuCommandBuffer::endRenderPass() {
  if (_impl->renderPass) {
    SDL_EndGPURenderPass(_impl->renderPass);
    _impl->renderPass = nullptr;
    _impl->depthStencilFormat = PhGpuTextureFormat::Unknown;
  }
}
PhGpuTextureFormat PhGpuCommandBuffer::depthStencilFormat() const {
  return _impl->depthStencilFormat;
}

bool PhGpuCommandBuffer::beginComputePass(std::span<PhGpuBuffer *const> written,
                                          bool inPlace) {
  return beginComputePass({}, written, inPlace);
}

bool PhGpuCommandBuffer::beginComputePass(
    std::span<const PhGpuStorageTextureTarget> textures,
    std::span<PhGpuBuffer *const> buffers, bool inPlace) {
  if (!_impl->commandBuffer || _impl->renderPass || _impl->computePass)
    return false;
  // SDL asserts some of this in a debug device only, and never that a 3D
  // texture has no layers.
  std::vector<SDL_GPUStorageTextureReadWriteBinding> targets;
  for (const PhGpuStorageTextureTarget &target : textures) {
    const PhGpuTexture *texture = target.texture;
    if (!texture || !texture->isValid() ||
        !hasFlag(texture->usage(), PhGpuTextureUsage::ComputeStorageWrite) ||
        (texture->type() != PhGpuTextureType::Texture2D &&
         texture->type() != PhGpuTextureType::Texture3D) ||
        target.mipLevel >= texture->mipLevels())
      return false;
    SDL_GPUStorageTextureReadWriteBinding binding{};
    binding.texture = static_cast<SDL_GPUTexture *>(texture->nativeTexture());
    binding.mip_level = target.mipLevel;
    binding.cycle = !inPlace;
    targets.push_back(binding);
  }
  std::vector<SDL_GPUStorageBufferReadWriteBinding> bindings;
  for (PhGpuBuffer *buffer : buffers) {
    if (!buffer || !buffer->nativeBuffer())
      return false;
    SDL_GPUStorageBufferReadWriteBinding binding{};
    binding.buffer = static_cast<SDL_GPUBuffer *>(buffer->nativeBuffer());
    binding.cycle = !inPlace;
    bindings.push_back(binding);
  }
  _impl->computePass = SDL_BeginGPUComputePass(
      _impl->commandBuffer, targets.data(),
      static_cast<uint32_t>(targets.size()), bindings.data(),
      static_cast<uint32_t>(bindings.size()));
  return _impl->computePass != nullptr;
}

void PhGpuCommandBuffer::bindComputePipeline(PhGpuComputePipeline &pipeline) {
  if (_impl->computePass && pipeline.isValid())
    SDL_BindGPUComputePipeline(
        _impl->computePass,
        static_cast<SDL_GPUComputePipeline *>(pipeline.nativePipeline()));
}

void PhGpuCommandBuffer::bindVertexStorageBuffers(
    uint32_t firstSlot, std::span<PhGpuBuffer *const> buffers) {
  if (!_impl->renderPass)
    return;
  std::vector<SDL_GPUBuffer *> native;
  for (PhGpuBuffer *buffer : buffers)
    native.push_back(buffer
                         ? static_cast<SDL_GPUBuffer *>(buffer->nativeBuffer())
                         : nullptr);
  SDL_BindGPUVertexStorageBuffers(_impl->renderPass, firstSlot, native.data(),
                                  static_cast<uint32_t>(native.size()));
}

void PhGpuCommandBuffer::bindFragmentStorageBuffers(
    uint32_t firstSlot, std::span<PhGpuBuffer *const> buffers) {
  if (!_impl->renderPass)
    return;
  std::vector<SDL_GPUBuffer *> native;
  for (PhGpuBuffer *buffer : buffers)
    native.push_back(buffer
                         ? static_cast<SDL_GPUBuffer *>(buffer->nativeBuffer())
                         : nullptr);
  SDL_BindGPUFragmentStorageBuffers(_impl->renderPass, firstSlot, native.data(),
                                    static_cast<uint32_t>(native.size()));
}

void PhGpuCommandBuffer::bindComputeStorageBuffers(
    uint32_t firstSlot, std::span<PhGpuBuffer *const> buffers) {
  if (!_impl->computePass)
    return;
  std::vector<SDL_GPUBuffer *> native;
  for (PhGpuBuffer *buffer : buffers)
    native.push_back(buffer
                         ? static_cast<SDL_GPUBuffer *>(buffer->nativeBuffer())
                         : nullptr);
  SDL_BindGPUComputeStorageBuffers(_impl->computePass, firstSlot, native.data(),
                                   static_cast<uint32_t>(native.size()));
}

void PhGpuCommandBuffer::bindComputeSampler(uint32_t slot,
                                            PhGpuTexture &texture,
                                            PhGpuSampler &sampler) {
  if (!_impl->computePass || !texture.isValid() || !sampler.isValid())
    return;
  SDL_GPUTextureSamplerBinding binding{};
  binding.texture = static_cast<SDL_GPUTexture *>(texture.nativeTexture());
  binding.sampler = static_cast<SDL_GPUSampler *>(sampler.nativeSampler());
  SDL_BindGPUComputeSamplers(_impl->computePass, slot, &binding, 1);
}

void PhGpuCommandBuffer::pushComputeUniformData(uint32_t slot,
                                                const PhByteArray &data) {
  if (_impl->commandBuffer)
    SDL_PushGPUComputeUniformData(_impl->commandBuffer, slot, data.data(),
                                  static_cast<uint32_t>(data.size()));
}

void PhGpuCommandBuffer::dispatch(uint32_t groupsX, uint32_t groupsY,
                                  uint32_t groupsZ) {
  if (_impl->computePass)
    SDL_DispatchGPUCompute(_impl->computePass, groupsX, groupsY, groupsZ);
}

void PhGpuCommandBuffer::dispatchIndirect(PhGpuBuffer &arguments,
                                          uint32_t offset) {
  if (_impl->computePass && arguments.nativeBuffer())
    SDL_DispatchGPUComputeIndirect(
        _impl->computePass,
        static_cast<SDL_GPUBuffer *>(arguments.nativeBuffer()), offset);
}

void PhGpuCommandBuffer::endComputePass() {
  if (_impl->computePass) {
    SDL_EndGPUComputePass(_impl->computePass);
    _impl->computePass = nullptr;
  }
}

void PhGpuCommandBuffer::bindGraphicsPipeline(PhGpuPipeline &pipeline) {
  if (!_impl->renderPass)
    return;

  if (!pipeline.isValid())
    return;

  SDL_BindGPUGraphicsPipeline(
      _impl->renderPass,
      static_cast<SDL_GPUGraphicsPipeline *>(pipeline.nativePipeline()));
}

void PhGpuCommandBuffer::bindVertexBuffer(uint32_t binding, PhGpuBuffer &buffer,
                                          uint32_t offset) {
  if (!_impl->renderPass)
    return;

  if (!buffer.isValid())
    return;

  SDL_GPUBufferBinding bufferBinding{};
  bufferBinding.buffer = static_cast<SDL_GPUBuffer *>(buffer.nativeBuffer());
  bufferBinding.offset = offset;

  SDL_BindGPUVertexBuffers(_impl->renderPass, binding, &bufferBinding, 1);
}

void PhGpuCommandBuffer::bindIndexBuffer(PhGpuBuffer &buffer, uint32_t offset,
                                         bool use16BitIndices) {
  if (!_impl->renderPass)
    return;

  if (!buffer.isValid())
    return;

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
  if (!_impl->renderPass)
    return;

  if (!texture.isValid())
    return;

  if (!sampler.isValid())
    return;

  SDL_GPUTextureSamplerBinding binding{};
  binding.texture = static_cast<SDL_GPUTexture *>(texture.nativeTexture());
  binding.sampler = static_cast<SDL_GPUSampler *>(sampler.nativeSampler());

  SDL_BindGPUFragmentSamplers(_impl->renderPass, slot, &binding, 1);
}

void PhGpuCommandBuffer::bindVertexSampler(uint32_t slot, PhGpuTexture &texture,
                                           PhGpuSampler &sampler) {
  if (!_impl->renderPass || !texture.isValid() || !sampler.isValid())
    return;
  SDL_GPUTextureSamplerBinding binding{};
  binding.texture = static_cast<SDL_GPUTexture *>(texture.nativeTexture());
  binding.sampler = static_cast<SDL_GPUSampler *>(sampler.nativeSampler());
  SDL_BindGPUVertexSamplers(_impl->renderPass, slot, &binding, 1);
}

void PhGpuCommandBuffer::pushVertexUniformData(uint32_t slot,
                                               const PhByteArray &data) {
  pushVertexUniformData(slot, std::span(data.data(), data.size()));
}
void PhGpuCommandBuffer::pushFragmentUniformData(uint32_t slot,
                                                 const PhByteArray &data) {
  pushFragmentUniformData(slot, std::span(data.data(), data.size()));
}

void PhGpuCommandBuffer::pushVertexUniformData(uint32_t slot,
                                               std::span<const uint8_t> data) {
  if (!_impl->commandBuffer)
    return;

  SDL_PushGPUVertexUniformData(_impl->commandBuffer, slot, data.data(),
                               static_cast<uint32_t>(data.size()));
}

void PhGpuCommandBuffer::pushFragmentUniformData(
    uint32_t slot, std::span<const uint8_t> data) {
  if (!_impl->commandBuffer)
    return;

  SDL_PushGPUFragmentUniformData(_impl->commandBuffer, slot, data.data(),
                                 static_cast<uint32_t>(data.size()));
}

void PhGpuCommandBuffer::setViewport(const PhGpuViewport &viewport) {
  if (!_impl->renderPass)
    return;

  SDL_GPUViewport vp{};
  vp.x = viewport.x;
  vp.y = viewport.y;
  vp.w = viewport.w;
  vp.h = viewport.h;
  vp.min_depth = viewport.minDepth;
  vp.max_depth = viewport.maxDepth;

  SDL_SetGPUViewport(_impl->renderPass, &vp);
  _impl->viewport = viewport;
}

const PhGpuViewport &PhGpuCommandBuffer::viewport() const {
  return _impl->viewport;
}

void PhGpuCommandBuffer::setScissor(const PhGpuScissor &scissor) {
  if (!_impl->renderPass)
    return;

  // Cut to the attachments, which is where the GPU clips anyway. A scissor
  // reaching past them trips SDL's validation, whose assertion halts the
  // rendering thread -- and one can: a 2D view resized mid-step renders into
  // a target of the new size while its scene, whose overlays size their
  // scissors by it, has yet to hear of the resize.
  const int64_t maxW = _impl->targetWidth;
  const int64_t maxH = _impl->targetHeight;
  const int64_t x0 = std::clamp<int64_t>(scissor.x, 0, maxW);
  const int64_t y0 = std::clamp<int64_t>(scissor.y, 0, maxH);
  const int64_t x1 =
      std::clamp<int64_t>(int64_t{scissor.x} + scissor.w, x0, maxW);
  const int64_t y1 =
      std::clamp<int64_t>(int64_t{scissor.y} + scissor.h, y0, maxH);

  SDL_Rect sc{};
  sc.x = static_cast<int>(x0);
  sc.y = static_cast<int>(y0);
  sc.w = static_cast<int>(x1 - x0);
  sc.h = static_cast<int>(y1 - y0);

  SDL_SetGPUScissor(_impl->renderPass, &sc);
}

void PhGpuCommandBuffer::setStencilReference(uint8_t reference) {
  if (_impl->renderPass)
    SDL_SetGPUStencilReference(_impl->renderPass, reference);
}

void PhGpuCommandBuffer::setBlendConstant(const PhColor &constant) {
  if (_impl->renderPass)
    SDL_SetGPUBlendConstants(_impl->renderPass,
                             {constant.r, constant.g, constant.b, constant.a});
}

void PhGpuCommandBuffer::draw(uint32_t vertexCount, uint32_t instanceCount,
                              uint32_t firstVertex, uint32_t firstInstance) {
  if (!_impl->renderPass)
    return;

  SDL_DrawGPUPrimitives(_impl->renderPass, vertexCount, instanceCount,
                        firstVertex, firstInstance);
}

void PhGpuCommandBuffer::drawIndexed(uint32_t indexCount,
                                     uint32_t instanceCount,
                                     uint32_t firstIndex, int32_t vertexOffset,
                                     uint32_t firstInstance) {
  // Metal takes none of nothing.
  if (!_impl->renderPass || indexCount == 0 || instanceCount == 0)
    return;

  SDL_DrawGPUIndexedPrimitives(_impl->renderPass, indexCount, instanceCount,
                               firstIndex, vertexOffset, firstInstance);
}

void PhGpuCommandBuffer::drawIndexedIndirect(PhGpuBuffer &arguments,
                                             uint32_t offset) {
  if (_impl->renderPass && arguments.nativeBuffer())
    SDL_DrawGPUIndexedPrimitivesIndirect(
        _impl->renderPass,
        static_cast<SDL_GPUBuffer *>(arguments.nativeBuffer()), offset, 1);
}

bool PhGpuCommandBuffer::submit(bool waitForIdle) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!_impl->commandBuffer)
    return false;

  // What goes to a window waits for the display, which is not work.
  const bool result = _impl->swapchainAcquired
                          ? SDL_SubmitGPUCommandBuffer(_impl->commandBuffer)
                          : PhGpuMeter::submit(gpu, _impl->commandBuffer);

  if (waitForIdle)
    SDL_WaitForGPUIdle(gpu.get());

  invalidate();

  return result;
}

std::unique_ptr<PhGpuFence> PhGpuCommandBuffer::submitAndAcquireFence() {
  if (!_impl->commandBuffer)
    return nullptr;

  SDL_GPUFence *fence =
      SDL_SubmitGPUCommandBufferAndAcquireFence(_impl->commandBuffer);
  // Submitted either way: it is SDL's again.
  invalidate();
  if (!fence)
    return nullptr;

  auto result = std::make_unique<PhGpuFence>();
  result->initInternal(_impl->device, fence);
  return result;
}

void PhGpuCommandBuffer::initInternal(
    const std::weak_ptr<SDL_GPUDevice> &device, void *commandBuffer) {
  _impl->device = device;
  _impl->commandBuffer = static_cast<SDL_GPUCommandBuffer *>(commandBuffer);
}

void PhGpuCommandBuffer::invalidate() {
  _impl->commandBuffer = nullptr;
  _impl->renderPass = nullptr;
  _impl->swapchainAcquired = false;
}

void *PhGpuCommandBuffer::nativeCommandBuffer() const {
  return _impl->commandBuffer;
}

PH_REGISTRATION {
  PhType<PhGpuCommandBuffer>("GpuCommandBuffer")
      .module("Gpu")
      .constructor<>()
      .method("isValid", &PhGpuCommandBuffer::isValid)
      .method("endRenderPass", &PhGpuCommandBuffer::endRenderPass);
}

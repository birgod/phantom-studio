#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>

class PhGpuDevice;
struct SDL_GPUDevice;
class PhGpuFence;
class PhGpuTexture;
class PhGpuPipeline;
class PhGpuComputePipeline;
class PhGpuBuffer;
class PhGpuSampler;
enum class PhGpuTextureFormat : uint8_t;

struct PhGpuViewport {
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
  float minDepth = 0.0f;
  float maxDepth = 1.0f;
};

struct PhGpuScissor {
  int32_t x = 0;
  int32_t y = 0;
  int32_t w = 0;
  int32_t h = 0;
};

// Color target info for render pass
struct PhGpuColorTargetInfo {
  PhGpuTexture *texture = nullptr;
  PhColor clearColor;
  bool clear = true;
  bool store = true;
  // Which mip level of `texture` to render into. Used to convolve a prefiltered
  // environment map, where each level holds a different roughness.
  uint32_t mipLevel = 0;
  // When set, `texture` is an MSAA target that is resolved into this
  // single-sample texture at the end of the pass (store_op = RESOLVE).
  PhGpuTexture *resolveTexture = nullptr;
  // With resolveTexture: a later pass draws on over the samples (clear off), so
  // they stay. Otherwise they are gone once resolved.
  bool keepSamples = false;
  // Request a fresh backing for `texture` (and `resolveTexture`) so this write
  // does not wait for an in-flight read of the previous contents. Used for a
  // sampled render target consumed across threads/frames (e.g. a canvas master
  // texture presented to a window) to avoid write-after-read GPU stalls.
  bool cycle = false;
  bool cycleResolveTexture = false;
};

// Depth stencil target info for render pass
struct PhGpuDepthStencilTargetInfo {
  PhGpuTexture *texture = nullptr;
  float clearDepth = 1.0f;
  uint8_t clearStencil = 0;
  bool clearDepthEnabled = true;
  bool clearStencilEnabled = false;
  bool storeDepth = true;
  bool storeStencil = false;
};

// One level of a texture a compute pass writes: all of it, however deep. It is
// 2D or 3D, with the usage ComputeStorageWrite.
struct PhGpuStorageTextureTarget {
  PhGpuTexture *texture = nullptr;
  uint32_t mipLevel = 0;
};

class PH_API PhGpuCommandBuffer {
  friend class PhGpuDevice;

public:
  PhGpuCommandBuffer();
  ~PhGpuCommandBuffer();

  PhGpuCommandBuffer(const PhGpuCommandBuffer &) = delete;
  PhGpuCommandBuffer &operator=(const PhGpuCommandBuffer &) = delete;
  PhGpuCommandBuffer(PhGpuCommandBuffer &&) noexcept;
  PhGpuCommandBuffer &operator=(PhGpuCommandBuffer &&) noexcept;

  bool isValid() const;

  // Acquire the swapchain texture of a claimed window (native SDL_Window*) as a
  // borrowed color target for this command buffer. Presents on submit().
  // With `wait` true, blocks until a texture is available; otherwise returns
  // false when none is ready this frame (e.g. the window is minimized).
  bool acquireSwapchainTexture(void *nativeWindow, PhGpuTexture &outTexture,
                               uint32_t &width, uint32_t &height,
                               bool wait = true);

  // Blit (scaled, filtered) a source sub-rect of `src` into a sub-rectangle of
  // `dst`. With `clearDst` true, the rest of `dst` is cleared to `clearColor`
  // (letterbox); with false, `dst` is preserved (LOAD) so several blits can
  // composite into one target. A source rect with srcW/srcH <= 0 (the default)
  // means the whole source. `src` needs Sampler usage, `dst` ColorTarget. Must
  // be called outside a render pass.
  void blitTexture(PhGpuTexture &src, PhGpuTexture &dst, int dstX, int dstY,
                   int dstW, int dstH, const PhColor &clearColor, int srcX = 0,
                   int srcY = 0, int srcW = 0, int srcH = 0,
                   bool clearDst = true);

  // Copies the whole of one level of `src` over the whole of one layer of the
  // array `dst`, scaled and in another format where they differ. The other
  // layers stay as they are. Usage and place as for blitTexture.
  void blitToLayer(PhGpuTexture &src, uint32_t srcLevel, PhGpuTexture &dst,
                   uint32_t layer);

  // Render pass
  bool beginRenderPass(
      const PhGpuColorTargetInfo *colorTargets, uint32_t colorTargetCount,
      const PhGpuDepthStencilTargetInfo *depthStencilTarget = nullptr);
  void endRenderPass();
  // Of what the open render pass has for depth and stencil, which each pipeline
  // drawn with in it has to be made for. Unknown: it has none.
  PhGpuTextureFormat depthStencilFormat() const;

  // Pipeline binding
  void bindGraphicsPipeline(PhGpuPipeline &pipeline);

  // Buffer binding
  void bindVertexBuffer(uint32_t binding, PhGpuBuffer &buffer,
                        uint32_t offset = 0);
  void bindIndexBuffer(PhGpuBuffer &buffer, uint32_t offset = 0,
                       bool use16BitIndices = false);

  // Read-only storage buffers the vertex stage reads, from `firstSlot` (t..
  // in space0). Inside a render pass.
  void bindVertexStorageBuffers(uint32_t firstSlot,
                                std::span<PhGpuBuffer *const> buffers);
  // The same for the fragment stage, counted apart from the textures they come
  // after (t.. in space2).
  void bindFragmentStorageBuffers(uint32_t firstSlot,
                                  std::span<PhGpuBuffer *const> buffers);

  // Texture binding
  void bindFragmentSampler(uint32_t slot, PhGpuTexture &texture,
                           PhGpuSampler &sampler);
  void bindVertexSampler(uint32_t slot, PhGpuTexture &texture,
                         PhGpuSampler &sampler);

  // Uniform data (push constants)
  void pushVertexUniformData(uint32_t slot, const PhByteArray &data);
  void pushFragmentUniformData(uint32_t slot, const PhByteArray &data);
  void pushVertexUniformData(uint32_t slot, std::span<const uint8_t> data);
  void pushFragmentUniformData(uint32_t slot, std::span<const uint8_t> data);

  // Compute pass: outside a render pass. `written` are the buffers its
  // dispatches write (bound read-write in order, u0.. in space1), each cycled
  // -- a draw still reading the last contents keeps them. `inPlace` does not:
  // the dispatches read what is there and change it. ⚠️ Two dispatches of one
  // pass may run at once; what goes on from another's result is in a pass of
  // its own.
  bool beginComputePass(std::span<PhGpuBuffer *const> written,
                        bool inPlace = false);
  // The same with textures, which come before the buffers: u0.. are
  // `textures`, and `buffers` go on from there. A shader writes them and does
  // not read them. What it goes on from is another texture, sampled, so what is
  // worked on in steps is two that take turns. ⚠️ Those are written `inPlace`:
  // cycled, each step of one command buffer would take memory of its own. What
  // a cycled one held is gone, also where nothing is written.
  bool beginComputePass(std::span<const PhGpuStorageTextureTarget> textures,
                        std::span<PhGpuBuffer *const> buffers,
                        bool inPlace = false);
  void bindComputePipeline(PhGpuComputePipeline &pipeline);
  // A texture its dispatches sample (t[slot], s[slot] in space0).
  void bindComputeSampler(uint32_t slot, PhGpuTexture &texture,
                          PhGpuSampler &sampler);
  // Read-only storage buffers from `firstSlot`, counted apart from the
  // sampled textures they come after (t.. in space0).
  void bindComputeStorageBuffers(uint32_t firstSlot,
                                 std::span<PhGpuBuffer *const> buffers);
  void pushComputeUniformData(uint32_t slot, const PhByteArray &data);
  void dispatch(uint32_t groupsX, uint32_t groupsY = 1, uint32_t groupsZ = 1);
  // As many groups as the GPU finds in `arguments`: three uint32_t, x, y and z.
  void dispatchIndirect(PhGpuBuffer &arguments, uint32_t offset = 0);
  void endComputePass();

  // Regenerate the mip chain from level 0. Must be called outside a render
  // pass; the texture needs Sampler|ColorTarget usage and mipLevels > 1.
  void generateMipmaps(PhGpuTexture &texture);

  // The first `bytes` of one buffer into another. Outside of any pass.
  bool copyBuffer(const PhGpuBuffer &src, PhGpuBuffer &dst, uint32_t bytes);

  // Viewport and scissor
  void setViewport(const PhGpuViewport &viewport);
  // The one last set in this render pass; of no size before.
  const PhGpuViewport &viewport() const;
  void setScissor(const PhGpuScissor &scissor);
  // What a pipeline's stencil test compares with and replaces by. 0 when a
  // render pass begins.
  void setStencilReference(uint8_t reference);
  // PhGpuBlendFactor::Constant, for each channel. Ones when a render pass
  // begins.
  void setBlendConstant(const PhColor &constant);

  // Draw commands
  void draw(uint32_t vertexCount, uint32_t instanceCount = 1,
            uint32_t firstVertex = 0, uint32_t firstInstance = 0);
  void drawIndexed(uint32_t indexCount, uint32_t instanceCount = 1,
                   uint32_t firstIndex = 0, int32_t vertexOffset = 0,
                   uint32_t firstInstance = 0);
  // With the five arguments of drawIndexed as the GPU finds them in
  // `arguments`, of 32 bits each.
  void drawIndexedIndirect(PhGpuBuffer &arguments, uint32_t offset = 0);

  // Submit the command buffer. By default waits for the GPU to go idle (simple
  // and safe for CPU-readback paths). Pass false for present-only paths (e.g.
  // swapchain output) to avoid a per-submit full-device stall.
  bool submit(bool waitForIdle = true);

  // Submit without waiting, and hand back what tells when it has run. Null
  // when the submission failed. For an empty one, which marks where the work
  // before it ends: PhGpuMeter does not count it.
  std::unique_ptr<PhGpuFence> submitAndAcquireFence();

  // Invalidate the command buffer (for internal use after submission)
  void invalidate();

  // Native command buffer access (for debugging/interop)
  void *nativeCommandBuffer() const;

private:
  void initInternal(const std::weak_ptr<SDL_GPUDevice> &device,
                    void *commandBuffer);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};

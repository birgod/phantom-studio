#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhGpuCommandBuffer;
class PhGpuBuffer;
class PhGpuShader;
class PhGpuPipeline;
class PhGpuComputePipeline;
class PhGpuTexture;
class PhGpuSampler;
class PhGpuUploads;

class PH_API PhGpuDevice {
public:
  PhGpuDevice();
  ~PhGpuDevice();

  // Lifecycle
  bool initialize(bool enableValidation = false);
  void finalize();
  bool isInitialized() const;

  // Device info
  // The GPU itself, as its driver names it ("Intel(R) Iris(R) Xe Graphics").
  std::string deviceName() const;
  // The SDL_GPU driver in use ("vulkan", "direct3d12", "metal").
  std::string driverName() const;
  // Which GPU this is, to compare with the one another device is on. Invalid
  // where no comparison is needed for sharing a texture (Direct3D, Metal).
  PhGpuAdapterId adapterId() const;

  // Resource creation - Textures
  // Create an uninitialized texture object (call create() on it later)
  std::unique_ptr<PhGpuTexture> newTexture();

  // Resource creation - Buffers
  std::unique_ptr<PhGpuBuffer> newBuffer();
  // To fill many of them at once
  std::unique_ptr<PhGpuUploads> newUploads();

  // Resource creation - Shaders
  // Create an uninitialized shader object (call create() on it later)
  std::unique_ptr<PhGpuShader> newShader();

  // Resource creation - Pipelines
  // Create an uninitialized pipeline object (call create() on it later)
  std::unique_ptr<PhGpuPipeline> newPipeline();
  // An uninitialized compute pipeline (call create() on it later).
  std::unique_ptr<PhGpuComputePipeline> newComputePipeline();

  // Resource creation - Samplers
  std::unique_ptr<PhGpuSampler> newSampler();

  // Command buffer
  std::unique_ptr<PhGpuCommandBuffer> acquireCommandBuffer();

  // Window swapchain (native SDL_Window*, e.g. PhWindow::nativeWindow()).
  // Claim before acquiring its swapchain texture; release before the window is
  // destroyed.
  bool claimWindow(void *nativeWindow);
  void releaseWindow(void *nativeWindow);
  PhGpuTextureFormat getSwapchainTextureFormat(void *nativeWindow) const;

  // Swapchain present mode for a claimed window. Vsync (the default) paces
  // present to the display refresh; Mailbox/Immediate decouple it (useful for a
  // secondary output window so its vsync cadence doesn't beat against the scene
  // render rate). Returns false when the mode is unsupported (swapchain
  // unchanged), so the caller can fall back.
  enum class PresentMode { Vsync, Mailbox, Immediate };
  bool setSwapchainPresentMode(void *nativeWindow, PresentMode mode);

  // What a claimed window's swapchain holds. Sdr is 8-bit and shown as the
  // desktop shows anything. Hdr10 is RGB10A2 carrying BT.2020 PQ, passed to a
  // display in HDR mode as it is: whoever draws into it writes that signal.
  // Supported only where the display (and the OS's HDR setting) takes it.
  enum class SwapchainColor { Sdr, Hdr10 };
  bool supportsSwapchainColor(void *nativeWindow, SwapchainColor color) const;
  // Both at once, as the swapchain is rebuilt for either. False, with the
  // swapchain unchanged, when either is unsupported.
  bool setSwapchainParameters(void *nativeWindow, SwapchainColor color,
                              PresentMode mode);

  // Whether this device can sample a texture of `format`. Block-compressed
  // formats are the reason this exists: desktop GPUs carry BC, many embedded
  // ones (Mali, VideoCore) do not, so a caller holding compressed data has to
  // ask before it can decide between uploading and decompressing.
  bool supportsTextureFormat(
      PhGpuTextureFormat format,
      PhGpuTextureType type = PhGpuTextureType::Texture2D,
      PhGpuTextureUsage usage = PhGpuTextureUsage::Sampler) const;
  // Whether a render target of this format can be multisampled this many
  // times. Count1 always can.
  bool supportsSampleCount(PhGpuTextureFormat format,
                           PhGpuSampleCount count) const;

  // Get native device handle (for debugging)
  void *nativeDevice() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

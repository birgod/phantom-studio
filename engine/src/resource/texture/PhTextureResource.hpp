#pragma once

#include "core/PhTextureSampling.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>

class PhImage;
class PhGpuSampler;

/**
 * @brief Base resource for GPU-backed textures
 *
 * PhTextureResource owns common sampler and GPU texture lifecycle. Subclasses
 * provide image, camera, render target, or external GPU data.
 */
class PH_API PhTextureResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // `wrap` is the type's default for both axes: Repeat for pictures that may be
  // tiled, ClampToEdge for a single frame (video, render target), whose edge
  // would otherwise be filtered with the opposite one.
  explicit PhTextureResource(PhTextureWrap wrap = PhTextureWrap::Repeat);
  ~PhTextureResource() override;

  // Delete copy and move
  PhTextureResource(const PhTextureResource &) = delete;
  PhTextureResource &operator=(const PhTextureResource &) = delete;
  PhTextureResource(PhTextureResource &&) = delete;
  PhTextureResource &operator=(PhTextureResource &&) = delete;

  // GPU resources
  virtual void prepareGpuResources() = 0;
  PhGpuTexture *gpuTexture() const;
  PhGpuSampler *gpuSampler() const;
  bool isGpuReady() const;

  // Sampler settings. Safe from any thread: they take effect at the next
  // gpuSampler(), and the texture itself is never rebuilt for them.
  PhTextureFilter minFilter() const;
  void setMinFilter(PhTextureFilter mode);
  PhTextureFilter magFilter() const;
  void setMagFilter(PhTextureFilter mode);
  PhTextureWrap wrapU() const;
  void setWrapU(PhTextureWrap mode);
  PhTextureWrap wrapV() const;
  void setWrapV(PhTextureWrap mode);
  // 16x anisotropic filtering, for a picture seen at a slant on a 3D surface.
  // Needs both filters Linear; with either Nearest it is ignored.
  bool anisotropicFiltering() const;
  void setAnisotropicFiltering(bool enabled);

  // Called once per frame by owners (e.g. a texture source component).
  // Override in streaming textures to upload new data.
  virtual void update();

  // Whether this texture streams new content over time (video / webcam), so a
  // scene owning it must keep redrawing even while stopped. Static textures
  // return false.
  virtual bool isLive() const { return false; }
  // Whether a scene that samples it is to be drawn again for it, asked as the
  // scene looks for what is live (PhPicturesShown). A live texture that can
  // tell its pictures apart says so only of a new one.
  virtual bool isDrawnAnew() const { return isLive(); }

  // Whether the colour is scaled by the alpha already. A picture's is not; a
  // canvas's is, being what its layers were blended into. Whoever draws it has
  // to know, or a half-transparent canvas is scaled twice and comes out dark.
  virtual bool isPremultiplied() const { return false; }

  // Current pixels as a CPU image, for consumers that process on the CPU (e.g.
  // a node graph). Texture types backed by a CPU image override this; GPU-only
  // targets (render textures) return null until async readback exists.
  virtual std::shared_ptr<const PhImage> acquireImage() const {
    return nullptr;
  }

protected:
  void onEnable() override;
  void onDisable() override;

  // Upload CPU pixels as this texture's contents. Block-compressed images take
  // one of three routes, decided here because only this layer knows the device:
  // uploaded verbatim when the GPU samples the format, resolved once through a
  // GPU pass when the blocks hold YCoCg (Hap Q), or decompressed on the CPU
  // when the device has no BC support at all.
  bool uploadImageToGpu(const PhImage &image);

  // Whether an uploaded picture gets smaller and smaller copies of itself, for
  // where it is drawn small. One in blocks, or that a pass resolves, has none.
  // False when it is so already; the picture there stays as it is.
  bool setMipmapped(bool mipmapped);
  bool isMipmapped() const;

  // Create a GPU color target (ColorTarget|Sampler) + sampler owned by the
  // base. Used by render targets (e.g. PhRenderTextureResource). No image
  // upload. With `mipLevels` above 1 whoever writes it fills the levels below
  // (PhGpuCommandBuffer::generateMipmaps).
  bool createColorTarget(int width, int height, PhGpuTextureFormat format,
                         uint32_t mipLevels = 1);

  // Publish a texture drawn and owned elsewhere as this resource's contents
  // (a 2D canvas master frame). The shared_ptr keeps it alive for as long as
  // this resource shows it; the sampler stays ours, so filter and wrap still
  // apply. Passing null goes back to having nothing to show.
  bool adoptGpuTexture(std::shared_ptr<PhGpuTexture> texture);

  // A new GPU texture holding `image`, built and uploaded without touching
  // what this resource shows -- on any thread, outside the render lock. The
  // plain routes only (as is, or a block image decompressed on a device
  // without BC): null for one the GPU resolves (YUV, YCoCg), and without a
  // device.
  std::unique_ptr<PhGpuTexture> buildGpuTexture(const PhImage &image) const;
  // Shows `texture` (from buildGpuTexture, holding `image`) from now on.
  // Swapped in under the render lock, so no draw has the one before in hand;
  // that one is let go once swapped out.
  void publishGpuTexture(std::unique_ptr<PhGpuTexture> texture,
                         const PhImage &image);

  void markGpuDirty();
  void destroyGpuResources();

private:
  // The levels a picture so large gets.
  uint32_t pictureLevels(const PhImage &image) const;
  // The sampler for the current filter/wrap settings, created on first use and
  // kept (see Impl::samplers). Called with gpuMutex held.
  PhGpuSampler *currentSampler();
  bool uploadDirect(const PhImage &image, PhGpuTextureFormat format);
  bool uploadYCoCgResolved(const PhImage &image);
  bool uploadYuvResolved(const PhImage &image);
  bool uploadRgbResolved(const PhImage &image);
};

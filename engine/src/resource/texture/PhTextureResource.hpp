#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp"
#include "PhResource.hpp"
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
  PhTextureResource();
  ~PhTextureResource() override;

  // Delete copy and move
  PhTextureResource(const PhTextureResource &) = delete;
  PhTextureResource &operator=(const PhTextureResource &) = delete;
  PhTextureResource(PhTextureResource &&) = delete;
  PhTextureResource &operator=(PhTextureResource &&) = delete;

  // GPU resources
  virtual void prepareGpuResources() = 0;
  PhGpuTexture *getGpuTexture() const;
  PhGpuSampler *getGpuSampler() const;
  bool isGpuReady() const;

  // Sampler settings (applied when prepareGpuResources is called)
  enum class FilterMode { Nearest, Linear };
  enum class WrapMode { Repeat, ClampToEdge, MirroredRepeat };

  void setMinFilter(FilterMode mode);
  void setMagFilter(FilterMode mode);
  void setWrapU(WrapMode mode);
  void setWrapV(WrapMode mode);
  void setWrapW(WrapMode mode);

  // Called once per frame by owners (e.g. PhSpriteRendererComponent2d).
  // Override in streaming textures (e.g. PhWebCamTextureResource) to upload new
  // data.
  virtual void update();

  // Whether this texture streams new content over time (video / webcam), so a
  // scene owning it must keep redrawing even while stopped. Static textures
  // return false.
  virtual bool isLive() const { return false; }

  // Current pixels as a CPU image, for consumers that process on the CPU (e.g.
  // a node graph). Texture types backed by a CPU image override this; GPU-only
  // targets (render textures) return null until async readback exists.
  virtual std::shared_ptr<PhImage> acquireImage() const { return nullptr; }

protected:
  void onEnable() override;
  void onDisable() override;

  bool uploadImageToGpu(const PhImage &image);

  // Create a GPU color target (ColorTarget|Sampler) + sampler owned by the
  // base. Used by render targets (e.g. PhRenderTextureResource). No image
  // upload.
  bool createColorTarget(int width, int height, PhGpuTextureFormat format);

  void markGpuDirty();
  void destroyGpuResources();

private:
  bool createSampler();
};

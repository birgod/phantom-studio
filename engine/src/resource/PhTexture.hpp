#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>
#include <string>

class PhImage;
class PhGpuTexture;
class PhGpuSampler;

/**
 * @brief Texture resource that wraps PhImage with GPU resources
 *
 * PhTexture manages both CPU-side image data (PhImage) and GPU-side
 * texture resources (PhGpuTexture + PhGpuSampler).
 */
class PH_API PhTexture : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTexture();
  ~PhTexture() override;

  // Delete copy and move
  PhTexture(const PhTexture &) = delete;
  PhTexture &operator=(const PhTexture &) = delete;
  PhTexture(PhTexture &&) = delete;
  PhTexture &operator=(PhTexture &&) = delete;

  // Image data
  /**
   * @brief Set image data from PhImage
   * @param image Image data
   */
  void setImage(std::shared_ptr<PhImage> image);

  /**
   * @brief Get image data
   */
  std::shared_ptr<PhImage> getImage() const;

  // GPU resources
  /**
   * @brief Prepare GPU texture and sampler from image data
   */
  void prepareGpuResources();

  /**
   * @brief Get GPU texture
   */
  PhGpuTexture *getGpuTexture() const;

  /**
   * @brief Get GPU sampler
   */
  PhGpuSampler *getGpuSampler() const;

  /**
   * @brief Check if GPU resources are ready
   */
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
  // Override in streaming textures (e.g. PhWebCamTexture) to upload new data.
  virtual void update();

  void enabled() override;
  void disabled() override;
};

#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>
#include <string>

class PhImage;
class PhGpuTexture;
class PhGpuSampler;

/**
 * @brief Texture resource that uploads PhImage data to GPU resources
 *
 * PhTexture owns resource lifecycle and GPU objects. PhImage stays a CPU-side
 * pixel buffer that can be shared with importers, renderers, and tools.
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

  // Source path — set before enabled() to load image from file automatically
  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;

  // Image data
  void setImage(std::shared_ptr<PhImage> image);
  std::shared_ptr<PhImage> getImage() const;

  // GPU resources
  void prepareGpuResources();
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
  // Override in streaming textures (e.g. PhWebCamTexture) to upload new data.
  virtual void update();

  void enabled() override;
  void disabled() override;
};

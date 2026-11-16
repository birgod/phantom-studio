#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

struct SDL_GPUDevice;

enum class PhGpuSamplerFilter { Nearest, Linear };

enum class PhGpuSamplerAddressMode { Repeat, ClampToEdge, MirrorRepeat };

class PH_API PhGpuSampler {
public:
  PhGpuSampler();
  ~PhGpuSampler();

  // Configuration (must be set before create())
  void setMinFilter(PhGpuSamplerFilter filter);
  void setMagFilter(PhGpuSamplerFilter filter);
  void setAddressModeU(PhGpuSamplerAddressMode mode);
  void setAddressModeV(PhGpuSamplerAddressMode mode);
  void setAddressModeW(PhGpuSamplerAddressMode mode);
  // Taps along the long axis of a footprint drawn at a slant. 1 is off. Only
  // takes effect with both filters Linear: the hardware has no anisotropic
  // point filter.
  void setMaxAnisotropy(float maxAnisotropy);

  // Lifecycle
  bool create();
  void destroy();
  bool isValid() const;

  // Internal use
  void *nativeSampler() const;

private:
  void initInternal(const std::weak_ptr<SDL_GPUDevice> &device, void *sampler);
  friend class PhGpuDevice;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};

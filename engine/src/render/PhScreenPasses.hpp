#pragma once

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuTexture.hpp"

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <vector>

class PhGpuCommandBuffer;

// The steps of an effect that draws whole pictures from one texture into
// another: one fragment shader each, with one uniform block. One of these for
// the whole process, however many views are drawn; it outlives the device and
// makes everything anew on the next one.
class PhScreenPasses {
public:
  struct Pass {
    const char *shader; // shader/<this>.frag.spv
    uint32_t samplers;
    std::vector<PhGpuTextureFormat> targets;
  };

  // `owner` is who the log says could not draw.
  PhScreenPasses(const char *owner, std::vector<Pass> passes);
  ~PhScreenPasses();

  PhScreenPasses(const PhScreenPasses &) = delete;
  PhScreenPasses &operator=(const PhScreenPasses &) = delete;

  // Whether draw() has everything it needs.
  bool prepare();

  // Every pixel of the first `width` by `height` of `into`. Outside any pass.
  // Distances (R32F) are read point by point, all else blends.
  bool draw(PhGpuCommandBuffer &commands, size_t pass,
            std::initializer_list<PhGpuTexture *> from,
            std::initializer_list<PhGpuTexture *> into, int width, int height,
            const PhByteArray &uniforms);

  // `texture` at least this large. Only ever larger: views of several sizes
  // take turns.
  static bool ensure(std::unique_ptr<PhGpuTexture> &texture,
                     PhGpuTextureFormat format, uint32_t width,
                     uint32_t height);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

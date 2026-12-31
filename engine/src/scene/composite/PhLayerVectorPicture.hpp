#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "render/PhVectorRenderer2d.hpp"

#include <functional>
#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhLayer;
class PhTextureResource;

// Paths drawn into a texture that covers a layer, with as many pixels as it is
// seen with.
class PhLayerVectorPicture {
public:
  PhLayerVectorPicture();
  ~PhLayerVectorPicture();

  PhLayerVectorPicture(const PhLayerVectorPicture &) = delete;
  PhLayerVectorPicture &operator=(const PhLayerVectorPicture &) = delete;

  struct Pixels {
    int width = 0, height = 0;
    // As fine as what the layer is drawn into, but a signal in an HDR scene
    // too.
    PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8;
    bool empty() const { return width <= 0 || height <= 0; }
    bool operator==(const Pixels &) const = default;
  };
  // What `layer` needs to be sharp. None where nothing of it can be seen.
  static Pixels pixelsOf(PhLayer &layer);

  // Premultiplied. Without a texture until it was drawn.
  PhTextureResource *resource() const;
  // Null where there is nothing to be seen.
  const PhGpuTexture *texture() const;

  // Has `fill` take down what goes on it, from nothing. Outside of any pass.
  bool draw(PhGpuCommandBuffer &cb, const Pixels &pixels,
            const std::function<void(PhVectorCanvas2d &)> &fill);

  // Shows nothing until it is drawn again.
  void clear();
  // Drops all it has on the GPU.
  void release();

private:
  class Resource;
  std::unique_ptr<Resource> _resource;
  PhVectorRenderer2d _renderer;
  PhVectorCanvas2d _canvas{1, 1};
};

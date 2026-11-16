#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhPointCloudResource;

enum class PhPointCloudColorMode : uint8_t {
  Attribute = 0,
  Constant,
  Intensity,
  Height,
};

// Draws a point cloud resource in a 3D pass: the shader, a pipeline per sample
// count, and the uniforms. Shared by everything that shows points -- the Point
// Cloud renderer for a cloud asset, the Sensor component for a live one -- so
// how points look is decided once.
//
// Owned by a component and used from its render3d; the GPU objects are made on
// first draw and kept until release().
class PH_API PhPointCloudDraw3d {
public:
  struct Style {
    PhPointCloudColorMode colorMode = PhPointCloudColorMode::Attribute;
    PhColor constantColor = PhColor::White;
    float pointSize = 2.0f;
    float minIntensity = 0.0f;
    float maxIntensity = 1.0f;
  };

  PhPointCloudDraw3d();
  ~PhPointCloudDraw3d();

  PhPointCloudDraw3d(const PhPointCloudDraw3d &) = delete;
  PhPointCloudDraw3d &operator=(const PhPointCloudDraw3d &) = delete;

  // Draw `cloud` placed by `model`. Nothing when it has no points or the GPU
  // objects cannot be made.
  void draw(const PhRender3dContext &context, PhPointCloudResource &cloud,
            const PhMatrix4f &model, const Style &style);

  // Let the GPU objects go (a component's onStop); the next draw remakes them.
  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

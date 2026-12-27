#pragma once

#include "core/PhColor.hpp"
#include "math/PhAABB.hpp"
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

// A cube is pointSize metres a side whatever the size unit: points that are
// voxel centres drawn as the voxels.
enum class PhPointShape : uint8_t { Square, Round, Cube };

// What a point's size is in: pixels on the screen (the same at any distance),
// or metres in the scene (a surface of points stays closed as you come near).
enum class PhPointSizeUnit : uint8_t { Pixels, Metres };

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
    PhPointSizeUnit sizeUnit = PhPointSizeUnit::Pixels;
    PhPointShape shape = PhPointShape::Round;
    float minIntensity = 0.0f;
    float maxIntensity = 1.0f;
    // Eye-dome lighting asked of the picture while this is drawn (0 none);
    // PhRender3dRequests.
    float eyeDome = 0.0f;
    float eyeDomeRadius = 1.5f;
  };

  PhPointCloudDraw3d();
  ~PhPointCloudDraw3d();

  PhPointCloudDraw3d(const PhPointCloudDraw3d &) = delete;
  PhPointCloudDraw3d &operator=(const PhPointCloudDraw3d &) = delete;

  // Draw `cloud` placed by `model`. Nothing when it has no points or the GPU
  // objects cannot be made.
  void draw(const PhRender3dContext &context, PhPointCloudResource &cloud,
            const PhMatrix4f &model, const Style &style);

  // Its depth, as big as draw() has it: a size in pixels is in those of the
  // map. What is mostly seen through is not in it.
  void drawDepth(const PhDepthRender3dContext &context,
                 PhPointCloudResource &cloud, const PhMatrix4f &model,
                 const Style &style);
  // Of all that drawDepth() draws (PhComponent3d::depthSignature).
  static uint64_t depthSignature(const PhPointCloudResource &cloud,
                                 const PhMatrix4f &model, const Style &style);
  // Where in the world that is.
  static PhAABB worldBounds(const PhPointCloudResource &cloud,
                            const PhMatrix4f &model, const Style &style);

  // Let the GPU objects go (a component's onStop); the next draw remakes them.
  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

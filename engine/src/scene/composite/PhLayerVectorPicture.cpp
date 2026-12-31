#include "scene/composite/PhLayerVectorPicture.hpp"

#include "gpu/PhGpuTexture.hpp"
#include "render/PhTargetTerms.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kLongestSide = 8192.0;
constexpr double kMostPixels = 7680.0 * 4320.0;

// How large a picture is made that is seen `seen` pixels large on a layer of
// `size`. Exactly so where it is not scaled. A scale is rounded up to one of
// four between a size and the next twice as large: a layer that grows would
// else have a new texture every frame.
double pixelsFor(double size, double seen) {
  const double scale = seen / size;
  if (std::abs(scale - 1.0) < 1e-3)
    return size;
  return size * std::exp2(std::ceil(std::log2(scale) * 4.0 - 1e-6) / 4.0);
}

} // namespace

class PhLayerVectorPicture::Resource : public PhTextureResource {
public:
  Resource() : PhTextureResource(PhTextureWrap::ClampToEdge) {}
  void prepareGpuResources() override {}
  void clear() { destroyGpuResources(); }
  bool isPremultiplied() const override { return true; }
  PhGpuTexture *ensure(const Pixels &pixels) {
    PhGpuTexture *texture = gpuTexture();
    if (texture && texture->isValid() && texture->format() == pixels.format &&
        static_cast<int>(texture->width()) == pixels.width &&
        static_cast<int>(texture->height()) == pixels.height)
      return texture;
    return createColorTarget(pixels.width, pixels.height, pixels.format)
               ? gpuTexture()
               : nullptr;
  }
};

PhLayerVectorPicture::PhLayerVectorPicture()
    : _resource(std::make_unique<Resource>()) {}
PhLayerVectorPicture::~PhLayerVectorPicture() = default;

PhLayerVectorPicture::Pixels PhLayerVectorPicture::pixelsOf(PhLayer &layer) {
  const PhVector2f size = layer.size();
  Eigen::Matrix4f rect = layer.renderMatrix().toEigen();
  // Whatever the canvas is scaled by, it has a pixel for each of its units.
  if (const PhLayer *canvas = PhSceneComposite::enclosingCanvas(&layer)) {
    const Eigen::Matrix4f world = canvas->worldMatrix().toEigen();
    if (std::abs(world.topLeftCorner<2, 2>().determinant()) > 1e-12f)
      rect = world.inverse() * rect;
  }
  const double across = rect.block<2, 1>(0, 0).norm(),
               down = rect.block<2, 1>(0, 1).norm();
  if (!(size.x() > 0.0f && size.y() > 0.0f && across > 0.0 && down > 0.0) ||
      !std::isfinite(across) || !std::isfinite(down))
    return {};
  const double width = pixelsFor(size.x(), across),
               height = pixelsFor(size.y(), down);
  const double fit = std::min({1.0, kLongestSide / width, kLongestSide / height,
                               std::sqrt(kMostPixels / width / height)});
  const PhGpuTextureFormat drawnInto = phLayerTargetFormat(layer.scene());
  return {std::max(1, static_cast<int>(std::ceil(width * fit - 1e-3))),
          std::max(1, static_cast<int>(std::ceil(height * fit - 1e-3))),
          phHoldsLinearLight(drawnInto) ? phSignalTargetFormat() : drawnInto};
}

PhTextureResource *PhLayerVectorPicture::resource() const {
  return _resource.get();
}

const PhGpuTexture *PhLayerVectorPicture::texture() const {
  const PhGpuTexture *texture = _resource->gpuTexture();
  return texture && texture->isValid() ? texture : nullptr;
}

bool PhLayerVectorPicture::draw(
    PhGpuCommandBuffer &cb, const Pixels &pixels,
    const std::function<void(PhVectorCanvas2d &)> &fill) {
  PhGpuTexture *target = pixels.empty() ? nullptr : _resource->ensure(pixels);
  if (!target)
    return false;
  _canvas.reset(pixels.width, pixels.height);
  fill(_canvas);
  return _renderer.draw(cb, _canvas, *target);
}

void PhLayerVectorPicture::clear() { _resource->clear(); }

void PhLayerVectorPicture::release() {
  clear();
  _renderer.release();
}

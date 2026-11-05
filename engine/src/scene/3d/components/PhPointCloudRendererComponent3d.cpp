#include "PhPointCloudRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhPointCloudResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>

struct PhPointCloudRendererComponent3d::Impl {
  PhResourceClaim<PhPointCloudResource> pointCloud;
  PhPointCloudDraw3d draw;
  bool active = false;

  PhPointCloudColorMode colorMode = PhPointCloudColorMode::Attribute;
  PhColor constantColor = PhColor::White;
  float pointSize = 2.0f;
  float minIntensity = 0.0f;
  float maxIntensity = 1.0f;
  float pickRadius = 0.05f;
};

PhPointCloudRendererComponent3d::PhPointCloudRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhPointCloudRendererComponent3d::~PhPointCloudRendererComponent3d() = default;

void PhPointCloudRendererComponent3d::setPointCloud(
    PhSharedRef<PhPointCloudResource> pointCloud) {
  if (_impl->pointCloud.get() == pointCloud.get()) {
    return;
  }
  _impl->pointCloud.set(pointCloud.shared());
  if (_impl->active) {
    _impl->pointCloud.setActive(true);
  }
  notifyPropertyChanged("pointCloud");
}

PhSharedRef<PhPointCloudResource>
PhPointCloudRendererComponent3d::getPointCloud() const {
  return _impl->pointCloud.shared();
}

void PhPointCloudRendererComponent3d::setColorMode(PhPointCloudColorMode mode) {
  if (_impl->colorMode == mode) {
    return;
  }
  _impl->colorMode = mode;
  notifyPropertyChanged("colorMode");
}

PhPointCloudColorMode PhPointCloudRendererComponent3d::getColorMode() const {
  return _impl->colorMode;
}

void PhPointCloudRendererComponent3d::setConstantColor(const PhColor &color) {
  if (_impl->constantColor == color) {
    return;
  }
  _impl->constantColor = color;
  notifyPropertyChanged("constantColor");
}

PhColor PhPointCloudRendererComponent3d::getConstantColor() const {
  return _impl->constantColor;
}

void PhPointCloudRendererComponent3d::setPointSize(float pointSize) {
  pointSize = std::max(1.0f, pointSize);
  if (_impl->pointSize == pointSize) {
    return;
  }
  _impl->pointSize = pointSize;
  notifyPropertyChanged("pointSize");
}

float PhPointCloudRendererComponent3d::getPointSize() const {
  return _impl->pointSize;
}

void PhPointCloudRendererComponent3d::setIntensityRange(float minIntensity,
                                                        float maxIntensity) {
  if (maxIntensity < minIntensity) {
    std::swap(minIntensity, maxIntensity);
  }
  if (_impl->minIntensity == minIntensity &&
      _impl->maxIntensity == maxIntensity) {
    return;
  }
  _impl->minIntensity = minIntensity;
  _impl->maxIntensity = maxIntensity;
  notifyPropertyChanged("minIntensity");
  notifyPropertyChanged("maxIntensity");
}

float PhPointCloudRendererComponent3d::getMinIntensity() const {
  return _impl->minIntensity;
}

float PhPointCloudRendererComponent3d::getMaxIntensity() const {
  return _impl->maxIntensity;
}

void PhPointCloudRendererComponent3d::setPickRadius(float radius) {
  radius = std::max(0.0f, radius);
  if (_impl->pickRadius == radius) {
    return;
  }
  _impl->pickRadius = radius;
  notifyPropertyChanged("pickRadius");
}

float PhPointCloudRendererComponent3d::getPickRadius() const {
  return _impl->pickRadius;
}

void PhPointCloudRendererComponent3d::render3d(
    const PhRender3dContext &context) {
  auto *resource = _impl->pointCloud.get();
  if (!resource)
    return;
  PhPointCloudDraw3d::Style style;
  style.colorMode = _impl->colorMode;
  style.constantColor = _impl->constantColor;
  style.pointSize = _impl->pointSize;
  style.minIntensity = _impl->minIntensity;
  style.maxIntensity = _impl->maxIntensity;
  _impl->draw.draw(context, *resource,
                   getNode() ? getNode()->getWorldMatrix()
                             : PhMatrix4f::Identity(),
                   style);
}

float PhPointCloudRendererComponent3d::pick(
    const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode()) {
    return -1.0f;
  }

  auto *resource = _impl->pointCloud.get();
  if (!resource || resource->getPointCount() == 0) {
    return -1.0f;
  }

  const PhAABB &bounds = resource->getLocalBounds();
  if (!bounds.isValid()) {
    return -1.0f;
  }

  const PhMatrix4f invWorld = getNode()->getWorldMatrix().inverse();
  auto toLocal = [&](const PhVector3f &v, float wc) -> PhVector3f {
    auto r = invWorld * PhVector4f(v.x(), v.y(), v.z(), wc);
    return PhVector3f(r(0), r(1), r(2));
  };
  const PhVector3f lo = toLocal(context.rayOrigin, 1.0f);
  const PhVector3f ld = toLocal(context.rayDirection, 0.0f);

  float tAabb = 0.0f;
  if (!bounds.intersectRay(lo, ld, tAabb)) {
    return -1.0f;
  }

  const float denom = ld.squaredNorm();
  if (denom <= 1e-8f) {
    return -1.0f;
  }

  const auto &cloud = resource->getPointCloud();
  const float radiusSq = _impl->pickRadius * _impl->pickRadius;
  float bestT = std::numeric_limits<float>::max();
  PhVector3f p;
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i) {
    if (!cloud.readPosition(i, p)) {
      continue;
    }
    const float t = (p - lo).dot(ld) / denom;
    if (t < 0.0f || t >= bestT) {
      continue;
    }
    const PhVector3f closest = lo + ld * t;
    if ((p - closest).squaredNorm() <= radiusSq) {
      bestT = t;
    }
  }

  return bestT == std::numeric_limits<float>::max() ? -1.0f : bestT;
}

bool PhPointCloudRendererComponent3d::pickRect(
    const PhRectPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode())
    return false;
  auto *resource = _impl->pointCloud.get();
  if (!resource || resource->getPointCount() == 0)
    return false;
  const PhRectPickContext local =
      context.withModel(getNode()->getWorldMatrix());
  if (!local.mayOverlap(resource->getLocalBounds()))
    return false;
  const auto &cloud = resource->getPointCloud();
  PhVector3f p;
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i)
    if (cloud.readPosition(i, p) && local.containsPoint(p))
      return true;
  return false;
}

void PhPointCloudRendererComponent3d::onLoad() {
  _impl->active = true;
  _impl->pointCloud.setActive(true);
}

void PhPointCloudRendererComponent3d::onUnload() {
  _impl->active = false;
  _impl->pointCloud.setActive(false);
}

void PhPointCloudRendererComponent3d::onStop() { _impl->draw.release(); }

PH_REGISTRATION {
  PhType<PhPointCloudRendererComponent3d>("PointCloudRendererComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Point Cloud")
      .type_meta(PhMeta::PresetCategory, "Geometry")
      .begin_enum<PhPointCloudColorMode>("ColorMode")
      .value("Attribute", PhPointCloudColorMode::Attribute)
      .value("Constant", PhPointCloudColorMode::Constant)
      .value("Intensity", PhPointCloudColorMode::Intensity)
      .value("Height", PhPointCloudColorMode::Height)
      .end_enum()
      .property("pointCloud", &PhPointCloudRendererComponent3d::getPointCloud,
                &PhPointCloudRendererComponent3d::setPointCloud)
      .property("colorMode", &PhPointCloudRendererComponent3d::getColorMode,
                &PhPointCloudRendererComponent3d::setColorMode)
      .property("constantColor",
                &PhPointCloudRendererComponent3d::getConstantColor,
                &PhPointCloudRendererComponent3d::setConstantColor)
      .property("pointSize", &PhPointCloudRendererComponent3d::getPointSize,
                &PhPointCloudRendererComponent3d::setPointSize)
      .property(
          "minIntensity",
          [](const PhPointCloudRendererComponent3d &r) {
            return r.getMinIntensity();
          },
          [](PhPointCloudRendererComponent3d &r, float v) {
            r.setIntensityRange(v, r.getMaxIntensity());
          })
      .property(
          "maxIntensity",
          [](const PhPointCloudRendererComponent3d &r) {
            return r.getMaxIntensity();
          },
          [](PhPointCloudRendererComponent3d &r, float v) {
            r.setIntensityRange(r.getMinIntensity(), v);
          })
      .property("pickRadius", &PhPointCloudRendererComponent3d::getPickRadius,
                &PhPointCloudRendererComponent3d::setPickRadius);
}

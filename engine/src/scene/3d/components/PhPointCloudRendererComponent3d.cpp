#include "scene/3d/components/PhPointCloudRendererComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>

struct PhPointCloudRendererComponent3d::Impl {
  PhRef<PhPointCloudResource> pointCloud;
  PhPointCloudDraw3d draw;

  PhPointCloudColorMode colorMode = PhPointCloudColorMode::Attribute;
  PhColor constantColor = PhColor::White;
  float pointSize = 2.0f;
  PhPointSizeUnit sizeUnit = PhPointSizeUnit::Pixels;
  PhPointShape shape = PhPointShape::Round;
  float eyeDome = 0.0f;
  float eyeDomeRadius = 1.5f;
  float minIntensity = 0.0f;
  float maxIntensity = 1.0f;
  float pickRadius = 0.05f;
  bool castShadows = false;

  PhPointCloudDraw3d::Style style() const {
    PhPointCloudDraw3d::Style style;
    style.colorMode = colorMode;
    style.constantColor = constantColor;
    style.pointSize = pointSize;
    style.sizeUnit = sizeUnit;
    style.shape = shape;
    style.eyeDome = eyeDome;
    style.eyeDomeRadius = eyeDomeRadius;
    style.minIntensity = minIntensity;
    style.maxIntensity = maxIntensity;
    return style;
  }
};

namespace {
PhMatrix4f modelOf(const PhComponent3d &component) {
  return component.node() ? component.node()->worldMatrix()
                          : PhMatrix4f::Identity();
}
} // namespace

PhPointCloudRendererComponent3d::PhPointCloudRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhPointCloudRendererComponent3d::~PhPointCloudRendererComponent3d() = default;

void PhPointCloudRendererComponent3d::setPointCloud(
    PhRef<PhPointCloudResource> pointCloud) {
  if (_impl->pointCloud.get() == pointCloud.get()) {
    return;
  }
  _impl->pointCloud = pointCloud.shared();
  notifyPropertyChanged("pointCloud");
}

PhRef<PhPointCloudResource>
PhPointCloudRendererComponent3d::pointCloud() const {
  return _impl->pointCloud.shared();
}

void PhPointCloudRendererComponent3d::setColorMode(PhPointCloudColorMode mode) {
  if (_impl->colorMode == mode) {
    return;
  }
  _impl->colorMode = mode;
  notifyPropertyChanged("colorMode");
}

PhPointCloudColorMode PhPointCloudRendererComponent3d::colorMode() const {
  return _impl->colorMode;
}

void PhPointCloudRendererComponent3d::setConstantColor(const PhColor &color) {
  if (_impl->constantColor == color) {
    return;
  }
  _impl->constantColor = color;
  notifyPropertyChanged("constantColor");
}

PhColor PhPointCloudRendererComponent3d::constantColor() const {
  return _impl->constantColor;
}

void PhPointCloudRendererComponent3d::setPointSize(float pointSize) {
  pointSize = std::max(0.0001f, pointSize);
  if (_impl->pointSize == pointSize) {
    return;
  }
  _impl->pointSize = pointSize;
  notifyPropertyChanged("pointSize");
}

float PhPointCloudRendererComponent3d::pointSize() const {
  return _impl->pointSize;
}

#define PH_POINT_STYLE_VALUE(Type, Name, member, property, value)              \
  void PhPointCloudRendererComponent3d::set##Name(Type given) {                \
    const Type next = value;                                                   \
    if (_impl->member == next)                                                 \
      return;                                                                  \
    _impl->member = next;                                                      \
    notifyPropertyChanged(#property);                                          \
  }                                                                            \
  Type PhPointCloudRendererComponent3d::property() const {                     \
    return _impl->member;                                                      \
  }
PH_POINT_STYLE_VALUE(PhPointSizeUnit, SizeUnit, sizeUnit, sizeUnit, given)
PH_POINT_STYLE_VALUE(PhPointShape, PointShape, shape, pointShape, given)
PH_POINT_STYLE_VALUE(float, EyeDome, eyeDome, eyeDome, std::max(given, 0.0f))
PH_POINT_STYLE_VALUE(float, EyeDomeRadius, eyeDomeRadius, eyeDomeRadius,
                     std::clamp(given, 0.5f, 8.0f))
#undef PH_POINT_STYLE_VALUE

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

float PhPointCloudRendererComponent3d::minIntensity() const {
  return _impl->minIntensity;
}

float PhPointCloudRendererComponent3d::maxIntensity() const {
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

float PhPointCloudRendererComponent3d::pickRadius() const {
  return _impl->pickRadius;
}

void PhPointCloudRendererComponent3d::render3d(
    const PhRender3dContext &context) {
  auto *resource = _impl->pointCloud.get();
  if (!resource)
    return;
  _impl->draw.draw(context, *resource, modelOf(*this), _impl->style());
}

void PhPointCloudRendererComponent3d::setCastShadows(bool castShadows) {
  if (_impl->castShadows == castShadows)
    return;
  _impl->castShadows = castShadows;
  notifyPropertyChanged("castShadows");
}

bool PhPointCloudRendererComponent3d::castShadows() const {
  return _impl->castShadows;
}

void PhPointCloudRendererComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  if (auto *resource = _impl->pointCloud.get();
      resource && (_impl->castShadows || context.mark))
    _impl->draw.drawDepth(context, *resource, modelOf(*this), _impl->style());
}

uint64_t PhPointCloudRendererComponent3d::depthSignature() const {
  const auto *resource = _impl->pointCloud.get();
  return resource && _impl->castShadows
             ? PhPointCloudDraw3d::depthSignature(*resource, modelOf(*this),
                                                  _impl->style())
             : 0;
}

PhAABB PhPointCloudRendererComponent3d::worldBounds() const {
  return _impl->castShadows ? *extent() : PhAABB();
}

std::optional<PhAABB> PhPointCloudRendererComponent3d::extent() const {
  const auto *resource = _impl->pointCloud.get();
  return resource ? PhPointCloudDraw3d::worldBounds(*resource, modelOf(*this),
                                                    _impl->style())
                  : PhAABB();
}

float PhPointCloudRendererComponent3d::pick(
    const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node()) {
    return -1.0f;
  }

  auto *resource = _impl->pointCloud.get();
  if (!resource || resource->pointCount() == 0) {
    return -1.0f;
  }

  const PhAABB &bounds = resource->localBounds();
  if (!bounds.isValid()) {
    return -1.0f;
  }

  const PhMatrix4f invWorld = node()->worldMatrix().inverse();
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

  const auto cloud = resource->pointCloud();
  const float radiusSq = _impl->pickRadius * _impl->pickRadius;
  float bestT = std::numeric_limits<float>::max();
  PhVector3f p;
  for (uint32_t i = 0; i < cloud->pointCount(); ++i) {
    if (!cloud->readPosition(i, p)) {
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
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return false;
  auto *resource = _impl->pointCloud.get();
  if (!resource || resource->pointCount() == 0)
    return false;
  const PhRectPickContext local = context.withModel(node()->worldMatrix());
  if (!local.mayOverlap(resource->localBounds()))
    return false;
  const auto cloud = resource->pointCloud();
  PhVector3f p;
  for (uint32_t i = 0; i < cloud->pointCount(); ++i)
    if (cloud->readPosition(i, p) && local.containsPoint(p))
      return true;
  return false;
}

void PhPointCloudRendererComponent3d::onStop() { _impl->draw.release(); }

PH_REGISTRATION {
  PhType<PhPointCloudRendererComponent3d>("PointCloudRendererComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Point Cloud")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .beginEnum<PhPointCloudColorMode>("ColorMode")
      .value("Attribute", PhPointCloudColorMode::Attribute)
      .value("Constant", PhPointCloudColorMode::Constant)
      .value("Intensity", PhPointCloudColorMode::Intensity)
      .value("Height", PhPointCloudColorMode::Height)
      .endEnum()
      .property("pointCloud", &PhPointCloudRendererComponent3d::pointCloud,
                &PhPointCloudRendererComponent3d::setPointCloud)
      .property("colorMode", &PhPointCloudRendererComponent3d::colorMode,
                &PhPointCloudRendererComponent3d::setColorMode)
      .property("constantColor",
                &PhPointCloudRendererComponent3d::constantColor,
                &PhPointCloudRendererComponent3d::setConstantColor)
      .property("pointSize", &PhPointCloudRendererComponent3d::pointSize,
                &PhPointCloudRendererComponent3d::setPointSize)
      .meta(PhMeta::Description,
            "How big a point is, in the size unit: pixels, or metres in the "
            "scene.")
      .property("sizeUnit", &PhPointCloudRendererComponent3d::sizeUnit,
                &PhPointCloudRendererComponent3d::setSizeUnit)
      .meta(PhMeta::Description,
            "Pixels stay the same at any distance; metres keep a surface of "
            "points closed as you come near.")
      .property("pointShape", &PhPointCloudRendererComponent3d::pointShape,
                &PhPointCloudRendererComponent3d::setPointShape)
      .meta(PhMeta::Description,
            "Square, round, or a cube point size metres a side whatever the "
            "size unit: voxel centres drawn as the voxels.")
      .property("castShadows", &PhPointCloudRendererComponent3d::castShadows,
                &PhPointCloudRendererComponent3d::setCastShadows)
      .meta(PhMeta::Description,
            "The points stop light. A size in pixels is in those of the shadow "
            "map: give one in metres for a closed shadow.")
      .property("eyeDome", &PhPointCloudRendererComponent3d::eyeDome,
                &PhPointCloudRendererComponent3d::setEyeDome)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Eye-dome lighting: shading from depth that shows the points' "
            "shape. Darkens edges over the whole picture while this is in "
            "view. 0 is off.")
      .property("eyeDomeRadius",
                &PhPointCloudRendererComponent3d::eyeDomeRadius,
                &PhPointCloudRendererComponent3d::setEyeDomeRadius)
      .meta(PhMeta::Min, 0.5)
      .meta(PhMeta::Max, 8.0)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description,
            "How far round each pixel eye-dome lighting looks: wider is "
            "softer, thicker edges.")
      .property(
          "minIntensity",
          [](const PhPointCloudRendererComponent3d &r) {
            return r.minIntensity();
          },
          [](PhPointCloudRendererComponent3d &r, float v) {
            r.setIntensityRange(v, r.maxIntensity());
          })
      .property(
          "maxIntensity",
          [](const PhPointCloudRendererComponent3d &r) {
            return r.maxIntensity();
          },
          [](PhPointCloudRendererComponent3d &r, float v) {
            r.setIntensityRange(r.minIntensity(), v);
          })
      .property("pickRadius", &PhPointCloudRendererComponent3d::pickRadius,
                &PhPointCloudRendererComponent3d::setPickRadius);
}

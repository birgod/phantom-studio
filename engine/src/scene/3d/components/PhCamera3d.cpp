#include "PhCamera3d.hpp"
#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include <cmath>

namespace {

PhMatrix4f cameraToGpuViewSpace() {
  PhMatrix4f m = PhMatrix4f::Identity();
  m(2, 2) = -1.0f;
  return m;
}

} // namespace

struct PhCamera3d::Impl {
  ProjectionType projectionType = ProjectionType::Perspective;

  // Perspective parameters
  float fov = 60.0f;
  float aspectRatio = 16.0f / 9.0f;
  float nearPlane = 0.1f;
  float farPlane = 1000.0f;

  // Orthographic parameters
  float orthoLeft = -10.0f;
  float orthoRight = 10.0f;
  float orthoBottom = -10.0f;
  float orthoTop = 10.0f;

  // Viewport (normalized 0-1)
  PhVector4f viewport = PhVector4f(0.0f, 0.0f, 1.0f, 1.0f);

  // Culling
  bool cullingEnabled = true;

  // Matrices
  PhMatrix4f projectionMatrix;
  bool projectionDirty = true;
};

PhCamera3d::PhCamera3d() : _impl(std::make_unique<Impl>()) {
  updateProjectionMatrix();
}

PhCamera3d::~PhCamera3d() = default;

void PhCamera3d::setPerspective(float fov, float aspectRatio, float nearPlane,
                                float farPlane) {
  if (_impl->projectionType == ProjectionType::Perspective &&
      _impl->fov == fov && _impl->aspectRatio == aspectRatio &&
      _impl->nearPlane == nearPlane && _impl->farPlane == farPlane) {
    return;
  }
  _impl->projectionType = ProjectionType::Perspective;
  _impl->fov = fov;
  _impl->aspectRatio = aspectRatio;
  _impl->nearPlane = nearPlane;
  _impl->farPlane = farPlane;
  _impl->projectionDirty = true;
  notifyChanged("projection");
}

void PhCamera3d::setOrthographic(float left, float right, float bottom,
                                 float top, float nearPlane, float farPlane) {
  if (_impl->projectionType == ProjectionType::Orthographic &&
      _impl->orthoLeft == left && _impl->orthoRight == right &&
      _impl->orthoBottom == bottom && _impl->orthoTop == top &&
      _impl->nearPlane == nearPlane && _impl->farPlane == farPlane) {
    return;
  }
  _impl->projectionType = ProjectionType::Orthographic;
  _impl->orthoLeft = left;
  _impl->orthoRight = right;
  _impl->orthoBottom = bottom;
  _impl->orthoTop = top;
  _impl->nearPlane = nearPlane;
  _impl->farPlane = farPlane;
  _impl->projectionDirty = true;
  notifyChanged("projection");
}

PhCamera3d::ProjectionType PhCamera3d::getProjectionType() const {
  return _impl->projectionType;
}

void PhCamera3d::setProjectionType(ProjectionType type) {
  if (_impl->projectionType == type) {
    return;
  }
  _impl->projectionType = type;
  _impl->projectionDirty = true;
  notifyChanged("projectionType");
}

PhMatrix4f PhCamera3d::getProjectionMatrix() const {
  if (_impl->projectionDirty) {
    const_cast<PhCamera3d *>(this)->updateProjectionMatrix();
  }
  return _impl->projectionMatrix;
}

PhMatrix4f PhCamera3d::getViewMatrix() const {
  if (!getNode()) {
    return PhMatrix4f::Identity();
  }

  // Engine/world transforms use +Z as forward. The projection matrices below
  // use GPU view space with the camera looking down -Z and depth in [0, 1].
  PhMatrix4f worldMatrix = getNode()->getWorldMatrix();
  return cameraToGpuViewSpace() * worldMatrix.inverse();
}

PhMatrix4f PhCamera3d::getViewProjectionMatrix() const {
  return getProjectionMatrix() * getViewMatrix();
}

void PhCamera3d::setFieldOfView(float fov) {
  if (_impl->fov == fov) {
    return;
  }
  _impl->fov = fov;
  if (_impl->projectionType == ProjectionType::Perspective) {
    _impl->projectionDirty = true;
  }
  notifyChanged("fieldOfView");
}

float PhCamera3d::getFieldOfView() const { return _impl->fov; }

void PhCamera3d::setAspectRatio(float aspectRatio) {
  if (_impl->aspectRatio == aspectRatio) {
    return;
  }
  _impl->aspectRatio = aspectRatio;
  if (_impl->projectionType == ProjectionType::Perspective) {
    _impl->projectionDirty = true;
  }
  notifyChanged("aspectRatio");
}

float PhCamera3d::getAspectRatio() const { return _impl->aspectRatio; }

void PhCamera3d::setNearPlane(float nearPlane) {
  if (_impl->nearPlane == nearPlane) {
    return;
  }
  _impl->nearPlane = nearPlane;
  _impl->projectionDirty = true;
  notifyChanged("nearPlane");
}

float PhCamera3d::getNearPlane() const { return _impl->nearPlane; }

void PhCamera3d::setFarPlane(float farPlane) {
  if (_impl->farPlane == farPlane) {
    return;
  }
  _impl->farPlane = farPlane;
  _impl->projectionDirty = true;
  notifyChanged("farPlane");
}

float PhCamera3d::getFarPlane() const { return _impl->farPlane; }

void PhCamera3d::setViewport(float x, float y, float width, float height) {
  PhVector4f viewport(x, y, width, height);
  if (_impl->viewport == viewport) {
    return;
  }
  _impl->viewport = viewport;
  notifyChanged("viewport");
}

PhVector4f PhCamera3d::getViewport() const { return _impl->viewport; }

void PhCamera3d::setCullingEnabled(bool enabled) {
  if (_impl->cullingEnabled == enabled) {
    return;
  }
  _impl->cullingEnabled = enabled;
  notifyChanged("cullingEnabled");
}

bool PhCamera3d::isCullingEnabled() const { return _impl->cullingEnabled; }

void PhCamera3d::onUpdate(double deltaTime) {
  // Update projection if needed
  if (_impl->projectionDirty) {
    updateProjectionMatrix();
  }
}

PH_REGISTRATION {
  PhType<PhCamera3d>("PhCamera3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .begin_enum<PhCamera3d::ProjectionType>("ProjectionType")
      .value("Perspective", PhCamera3d::ProjectionType::Perspective)
      .value("Orthographic", PhCamera3d::ProjectionType::Orthographic)
      .end_enum()
      .property("projectionType", &PhCamera3d::getProjectionType,
                &PhCamera3d::setProjectionType)
      .property(
          "fieldOfView", [](const PhCamera3d &c) { return c.getFieldOfView(); },
          [](PhCamera3d &c, float v) { c.setFieldOfView(v); })
      .meta("step", PhVariant(1.0f))
      .meta("min", PhVariant(1.0f))
      .meta("max", PhVariant(179.0f))
      .meta("widget", PhVariant("slider"))
      .property(
          "nearPlane", [](const PhCamera3d &c) { return c.getNearPlane(); },
          [](PhCamera3d &c, float v) { c.setNearPlane(v); })
      .meta("step", PhVariant(0.1f))
      .meta("min", PhVariant(0.001f))
      .property(
          "farPlane", [](const PhCamera3d &c) { return c.getFarPlane(); },
          [](PhCamera3d &c, float v) { c.setFarPlane(v); })
      .meta("step", PhVariant(0.1f))
      .meta("min", PhVariant(0.1f))
      .readonly_property("aspectRatio",
                         [](const PhCamera3d &c) { return c.getAspectRatio(); })
      .property(
          "cullingEnabled",
          [](const PhCamera3d &c) { return c.isCullingEnabled(); },
          [](PhCamera3d &c, bool v) { c.setCullingEnabled(v); });
}

void PhCamera3d::updateProjectionMatrix() {
  if (_impl->projectionType == ProjectionType::Perspective) {
    // Perspective projection matrix
    float fovRad = _impl->fov * (M_PI / 180.0f);
    float tanHalfFov = std::tan(fovRad / 2.0f);

    _impl->projectionMatrix = PhMatrix4f::Zero();
    _impl->projectionMatrix(0, 0) = 1.0f / (_impl->aspectRatio * tanHalfFov);
    _impl->projectionMatrix(1, 1) = 1.0f / tanHalfFov;
    // GPU view space: -Z forward, depth [0,1].
    _impl->projectionMatrix(2, 2) =
        -_impl->farPlane / (_impl->farPlane - _impl->nearPlane);
    _impl->projectionMatrix(2, 3) = -(_impl->farPlane * _impl->nearPlane) /
                                    (_impl->farPlane - _impl->nearPlane);
    _impl->projectionMatrix(3, 2) = -1.0f;
  } else {
    // Orthographic projection matrix
    float width = _impl->orthoRight - _impl->orthoLeft;
    float height = _impl->orthoTop - _impl->orthoBottom;
    float depth = _impl->farPlane - _impl->nearPlane;

    _impl->projectionMatrix = PhMatrix4f::Identity();
    _impl->projectionMatrix(0, 0) = 2.0f / width;
    _impl->projectionMatrix(1, 1) = 2.0f / height;
    _impl->projectionMatrix(2, 2) = -1.0f / depth;
    _impl->projectionMatrix(0, 3) =
        -(_impl->orthoRight + _impl->orthoLeft) / width;
    _impl->projectionMatrix(1, 3) =
        -(_impl->orthoTop + _impl->orthoBottom) / height;
    _impl->projectionMatrix(2, 3) = -_impl->nearPlane / depth;
  }

  _impl->projectionDirty = false;
}

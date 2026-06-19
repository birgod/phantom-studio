#include "PhCameraComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhRenderTexture.hpp"
#include <cmath>
#include <numbers>

namespace {

PhMatrix4f cameraToGpuViewSpace() {
  PhMatrix4f m = PhMatrix4f::Identity();
  m(2, 2) = -1.0f;
  return m;
}

} // namespace

struct PhCameraComponent3d::Impl {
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

  // Lens shift (off-axis projection), in fractions of the frame half-extent.
  PhVector2f lensShift = PhVector2f(0.0f, 0.0f);

  // Viewport (normalized 0-1)
  PhVector4f viewport = PhVector4f(0.0f, 0.0f, 1.0f, 1.0f);

  // Culling
  bool cullingEnabled = true;

  // Render target (null = main viewport)
  PhSharedRef<PhRenderTexture> targetTexture;

  // Matrices
  PhMatrix4f projectionMatrix;
  bool projectionDirty = true;
};

PhCameraComponent3d::PhCameraComponent3d() : _impl(std::make_unique<Impl>()) {
  updateProjectionMatrix();
}

PhCameraComponent3d::~PhCameraComponent3d() = default;

void PhCameraComponent3d::setPerspective(float fov, float aspectRatio,
                                         float nearPlane, float farPlane) {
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
  notifyPropertyChanged("projection");
}

void PhCameraComponent3d::setOrthographic(float left, float right, float bottom,
                                          float top, float nearPlane,
                                          float farPlane) {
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
  notifyPropertyChanged("projection");
}

PhCameraComponent3d::ProjectionType
PhCameraComponent3d::getProjectionType() const {
  return _impl->projectionType;
}

void PhCameraComponent3d::setProjectionType(ProjectionType type) {
  if (_impl->projectionType == type) {
    return;
  }
  _impl->projectionType = type;
  _impl->projectionDirty = true;
  notifyPropertyChanged("projectionType");
}

PhMatrix4f PhCameraComponent3d::getProjectionMatrix() const {
  if (_impl->projectionDirty) {
    const_cast<PhCameraComponent3d *>(this)->updateProjectionMatrix();
  }
  return _impl->projectionMatrix;
}

PhMatrix4f PhCameraComponent3d::getViewMatrix() const {
  if (!getNode()) {
    return PhMatrix4f::Identity();
  }

  // Engine/world transforms use +Z as forward. The projection matrices below
  // use GPU view space with the camera looking down -Z and depth in [0, 1].
  PhMatrix4f worldMatrix = getNode()->getWorldMatrix();
  return cameraToGpuViewSpace() * worldMatrix.inverse();
}

PhMatrix4f PhCameraComponent3d::getViewProjectionMatrix() const {
  return getProjectionMatrix() * getViewMatrix();
}

void PhCameraComponent3d::setFieldOfView(float fov) {
  if (_impl->fov == fov) {
    return;
  }
  _impl->fov = fov;
  if (_impl->projectionType == ProjectionType::Perspective) {
    _impl->projectionDirty = true;
  }
  notifyPropertyChanged("fieldOfView");
}

float PhCameraComponent3d::getFieldOfView() const { return _impl->fov; }

void PhCameraComponent3d::setAspectRatio(float aspectRatio) {
  if (_impl->aspectRatio == aspectRatio) {
    return;
  }
  _impl->aspectRatio = aspectRatio;
  if (_impl->projectionType == ProjectionType::Perspective) {
    _impl->projectionDirty = true;
  }
  notifyPropertyChanged("aspectRatio");
}

float PhCameraComponent3d::getAspectRatio() const { return _impl->aspectRatio; }

void PhCameraComponent3d::setNearPlane(float nearPlane) {
  if (_impl->nearPlane == nearPlane) {
    return;
  }
  _impl->nearPlane = nearPlane;
  _impl->projectionDirty = true;
  notifyPropertyChanged("nearPlane");
}

float PhCameraComponent3d::getNearPlane() const { return _impl->nearPlane; }

void PhCameraComponent3d::setFarPlane(float farPlane) {
  if (_impl->farPlane == farPlane) {
    return;
  }
  _impl->farPlane = farPlane;
  _impl->projectionDirty = true;
  notifyPropertyChanged("farPlane");
}

float PhCameraComponent3d::getFarPlane() const { return _impl->farPlane; }

void PhCameraComponent3d::setLensShift(const PhVector2f &shift) {
  if (_impl->lensShift == shift) {
    return;
  }
  _impl->lensShift = shift;
  _impl->projectionDirty = true;
  notifyPropertyChanged("lensShift");
}

PhVector2f PhCameraComponent3d::getLensShift() const { return _impl->lensShift; }

void PhCameraComponent3d::setViewport(float x, float y, float width,
                                      float height) {
  PhVector4f viewport(x, y, width, height);
  if (_impl->viewport == viewport) {
    return;
  }
  _impl->viewport = viewport;
  notifyPropertyChanged("viewport");
}

PhVector4f PhCameraComponent3d::getViewport() const { return _impl->viewport; }

void PhCameraComponent3d::setCullingEnabled(bool enabled) {
  if (_impl->cullingEnabled == enabled) {
    return;
  }
  _impl->cullingEnabled = enabled;
  notifyPropertyChanged("cullingEnabled");
}

bool PhCameraComponent3d::isCullingEnabled() const {
  return _impl->cullingEnabled;
}

void PhCameraComponent3d::setTargetTexture(
    PhSharedRef<PhRenderTexture> texture) {
  _impl->targetTexture = std::move(texture);
  notifyPropertyChanged("targetTexture");
}

PhSharedRef<PhRenderTexture> PhCameraComponent3d::getTargetTexture() const {
  return _impl->targetTexture;
}

void PhCameraComponent3d::onUpdate(double deltaTime) {
  // Update projection if needed
  if (_impl->projectionDirty) {
    updateProjectionMatrix();
  }
}

PH_REGISTRATION {
  PhType<PhCameraComponent3d>("PhCameraComponent3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta("nodePreset", "Camera")
      .type_meta("presetCategory", "Rendering")
      .begin_enum<PhCameraComponent3d::ProjectionType>("ProjectionType")
      .value("Perspective", PhCameraComponent3d::ProjectionType::Perspective)
      .value("Orthographic", PhCameraComponent3d::ProjectionType::Orthographic)
      .end_enum()
      .property("projectionType", &PhCameraComponent3d::getProjectionType,
                &PhCameraComponent3d::setProjectionType)
      .property(
          "fieldOfView",
          [](const PhCameraComponent3d &c) { return c.getFieldOfView(); },
          [](PhCameraComponent3d &c, float v) { c.setFieldOfView(v); })
      .property_meta("step", 1.0f)
      .property_meta("min", 1.0f)
      .property_meta("max", 179.0f)
      .property_meta("widget", "slider")
      .property(
          "nearPlane",
          [](const PhCameraComponent3d &c) { return c.getNearPlane(); },
          [](PhCameraComponent3d &c, float v) { c.setNearPlane(v); })
      .property_meta("step", 0.1f)
      .property_meta("min", 0.001f)
      .property(
          "farPlane",
          [](const PhCameraComponent3d &c) { return c.getFarPlane(); },
          [](PhCameraComponent3d &c, float v) { c.setFarPlane(v); })
      .property_meta("step", 0.1f)
      .property_meta("min", 0.1f)
      .property(
          "lensShift",
          [](const PhCameraComponent3d &c) { return c.getLensShift(); },
          [](PhCameraComponent3d &c, const PhVector2f &v) { c.setLensShift(v); })
      .property_meta("step", 0.01f)
      .readonly_property(
          "aspectRatio",
          [](const PhCameraComponent3d &c) { return c.getAspectRatio(); })
      .property(
          "cullingEnabled",
          [](const PhCameraComponent3d &c) { return c.isCullingEnabled(); },
          [](PhCameraComponent3d &c, bool v) { c.setCullingEnabled(v); })
      .property("targetTexture", &PhCameraComponent3d::getTargetTexture,
                &PhCameraComponent3d::setTargetTexture);
}

void PhCameraComponent3d::updateProjectionMatrix() {
  if (_impl->projectionType == ProjectionType::Perspective) {
    float fovRad = _impl->fov * (std::numbers::pi_v<float> / 180.0f);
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
    // Lens shift: off-axis term added to clip x/y. With -Z forward this moves
    // the frustum centre by lensShift * frame-half-extent toward +x/+y.
    _impl->projectionMatrix(0, 2) = _impl->lensShift.x();
    _impl->projectionMatrix(1, 2) = _impl->lensShift.y();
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
        -(_impl->orthoRight + _impl->orthoLeft) / width - _impl->lensShift.x();
    _impl->projectionMatrix(1, 3) =
        -(_impl->orthoTop + _impl->orthoBottom) / height - _impl->lensShift.y();
    _impl->projectionMatrix(2, 3) = -_impl->nearPlane / depth;
  }

  _impl->projectionDirty = false;
}

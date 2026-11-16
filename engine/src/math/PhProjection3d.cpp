#include "math/PhProjection3d.hpp"

#include <cmath>
#include <numbers>

void PhProjection3d::setPerspective(float fieldOfView, float aspectRatio,
                                    float nearPlane, float farPlane) {
  _type = Type::Perspective;
  _fieldOfView = fieldOfView;
  _aspectRatio = aspectRatio;
  _nearPlane = nearPlane;
  _farPlane = farPlane;
}

void PhProjection3d::setOrthographic(float left, float right, float bottom,
                                     float top, float nearPlane,
                                     float farPlane) {
  _type = Type::Orthographic;
  _orthoLeft = left;
  _orthoRight = right;
  _orthoBottom = bottom;
  _orthoTop = top;
  _nearPlane = nearPlane;
  _farPlane = farPlane;
}

void PhProjection3d::setType(Type type) { _type = type; }

PhProjection3d::Type PhProjection3d::getType() const { return _type; }

void PhProjection3d::setFieldOfView(float fieldOfView) {
  _fieldOfView = fieldOfView;
}

float PhProjection3d::getFieldOfView() const { return _fieldOfView; }

void PhProjection3d::setAspectRatio(float aspectRatio) {
  _aspectRatio = aspectRatio;
}

float PhProjection3d::getAspectRatio() const { return _aspectRatio; }

void PhProjection3d::setNearPlane(float nearPlane) { _nearPlane = nearPlane; }

float PhProjection3d::getNearPlane() const { return _nearPlane; }

void PhProjection3d::setFarPlane(float farPlane) { _farPlane = farPlane; }

float PhProjection3d::getFarPlane() const { return _farPlane; }

void PhProjection3d::setLensShift(const PhVector2f &shift) {
  _lensShift = shift;
}

PhVector2f PhProjection3d::getLensShift() const { return _lensShift; }

void PhProjection3d::setPixelAspect(float pixelAspect) {
  _pixelAspect = pixelAspect;
}

float PhProjection3d::getPixelAspect() const { return _pixelAspect; }

void PhProjection3d::setIntrinsics(const PhCameraIntrinsics &k, float nearPlane,
                                   float farPlane) {
  if (!k.isValid())
    return;
  const float w = static_cast<float>(k.width);
  const float h = static_cast<float>(k.height);
  _type = Type::Perspective;
  _nearPlane = nearPlane;
  _farPlane = farPlane;
  _fieldOfView =
      2.0f * std::atan(0.5f * h / k.fy) * (180.0f / std::numbers::pi_v<float>);
  _aspectRatio = w / h;
  _pixelAspect = k.fx / k.fy;
  // The picture's edges are half a pixel outside the outer pixel centres.
  _lensShift = PhVector2f(1.0f - 2.0f * (k.cx + 0.5f) / w,
                          2.0f * (k.cy + 0.5f) / h - 1.0f);
}

PhCameraIntrinsics PhProjection3d::getIntrinsics(int width, int height) const {
  PhCameraIntrinsics k;
  if (_type != Type::Perspective || width <= 0 || height <= 0)
    return k;
  const PhMatrix4f m = getMatrix();
  const float w = static_cast<float>(width);
  const float h = static_cast<float>(height);
  k.width = width;
  k.height = height;
  k.fx = 0.5f * m(0, 0) * w;
  k.fy = 0.5f * m(1, 1) * h;
  k.cx = 0.5f * (1.0f - _lensShift.x()) * w - 0.5f;
  k.cy = 0.5f * (1.0f + _lensShift.y()) * h - 0.5f;
  return k;
}

float PhProjection3d::getOrthographicLeft() const { return _orthoLeft; }

float PhProjection3d::getOrthographicRight() const { return _orthoRight; }

float PhProjection3d::getOrthographicBottom() const { return _orthoBottom; }

float PhProjection3d::getOrthographicTop() const { return _orthoTop; }

PhMatrix4f PhProjection3d::getMatrix() const {
  if (_type == Type::Perspective) {
    const float fovRad = _fieldOfView * (std::numbers::pi_v<float> / 180.0f);
    const float tanHalfFov = std::tan(fovRad * 0.5f);

    PhMatrix4f matrix = PhMatrix4f::Zero();
    matrix(0, 0) = _pixelAspect / (_aspectRatio * tanHalfFov);
    matrix(1, 1) = 1.0f / tanHalfFov;
    matrix(2, 2) = -_farPlane / (_farPlane - _nearPlane);
    matrix(2, 3) = -(_farPlane * _nearPlane) / (_farPlane - _nearPlane);
    matrix(3, 2) = -1.0f;
    matrix(0, 2) = _lensShift.x();
    matrix(1, 2) = _lensShift.y();
    return matrix;
  }

  const float width = _orthoRight - _orthoLeft;
  const float height = _orthoTop - _orthoBottom;
  const float depth = _farPlane - _nearPlane;

  PhMatrix4f matrix = PhMatrix4f::Identity();
  matrix(0, 0) = 2.0f / width;
  matrix(1, 1) = 2.0f / height;
  matrix(2, 2) = -1.0f / depth;
  matrix(0, 3) = -(_orthoRight + _orthoLeft) / width - _lensShift.x();
  matrix(1, 3) = -(_orthoTop + _orthoBottom) / height - _lensShift.y();
  matrix(2, 3) = -_nearPlane / depth;
  return matrix;
}

PhMatrix4f PhProjection3d::getGpuViewMatrix(const PhMatrix4f &worldMatrix) {
  PhMatrix4f cameraToGpuViewSpace = PhMatrix4f::Identity();
  cameraToGpuViewSpace(2, 2) = -1.0f;
  return cameraToGpuViewSpace * worldMatrix.inverse();
}

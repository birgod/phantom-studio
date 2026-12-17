#pragma once

#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

class PH_API PhProjection3d {
public:
  enum class Type { Perspective, Orthographic };

private:
  Type _type = Type::Perspective;
  float _fieldOfView = 60.0f;
  float _aspectRatio = 16.0f / 9.0f;
  float _nearPlane = 0.1f;
  float _farPlane = 1000.0f;
  float _orthoLeft = -10.0f;
  float _orthoRight = 10.0f;
  float _orthoBottom = -10.0f;
  float _orthoTop = 10.0f;
  PhVector2f _lensShift = PhVector2f(0.0f, 0.0f);
  float _pixelAspect = 1.0f;

public:
  void setPerspective(float fieldOfView, float aspectRatio, float nearPlane,
                      float farPlane);
  void setOrthographic(float left, float right, float bottom, float top,
                       float nearPlane, float farPlane);

  void setType(Type type);
  Type type() const;

  void setFieldOfView(float fieldOfView);
  float fieldOfView() const;

  void setAspectRatio(float aspectRatio);
  float aspectRatio() const;

  void setNearPlane(float nearPlane);
  float nearPlane() const;

  void setFarPlane(float farPlane);
  float farPlane() const;

  void setLensShift(const PhVector2f &shift);
  PhVector2f lensShift() const;

  // fx / fy: how much wider a pixel is than it is tall. One but for anamorphic
  // lenses and what a calibration measures.
  void setPixelAspect(float pixelAspect);
  float pixelAspect() const;

  // A perspective projection framing exactly what these optics frame: a point
  // lands where project() says, the lens's bending apart. The distortion is not
  // carried: a projection matrix takes straight lines to straight lines.
  void setIntrinsics(const PhCameraIntrinsics &intrinsics, float nearPlane,
                     float farPlane);
  // The same read back for an image of this size. Invalid when orthographic.
  PhCameraIntrinsics getIntrinsics(int width, int height) const;

  float orthographicLeft() const;
  float orthographicRight() const;
  float orthographicBottom() const;
  float orthographicTop() const;

  PhMatrix4f matrix() const;

  static PhMatrix4f getGpuViewMatrix(const PhMatrix4f &worldMatrix);
};

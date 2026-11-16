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
  Type getType() const;

  void setFieldOfView(float fieldOfView);
  float getFieldOfView() const;

  void setAspectRatio(float aspectRatio);
  float getAspectRatio() const;

  void setNearPlane(float nearPlane);
  float getNearPlane() const;

  void setFarPlane(float farPlane);
  float getFarPlane() const;

  void setLensShift(const PhVector2f &shift);
  PhVector2f getLensShift() const;

  // fx / fy: how much wider a pixel is than it is tall. One but for anamorphic
  // lenses and what a calibration measures.
  void setPixelAspect(float pixelAspect);
  float getPixelAspect() const;

  // A perspective projection framing exactly what these optics frame: a point
  // lands where project() says, the lens's bending apart. The distortion is not
  // carried: a projection matrix takes straight lines to straight lines.
  void setIntrinsics(const PhCameraIntrinsics &intrinsics, float nearPlane,
                     float farPlane);
  // The same read back for an image of this size. Invalid when orthographic.
  PhCameraIntrinsics getIntrinsics(int width, int height) const;

  float getOrthographicLeft() const;
  float getOrthographicRight() const;
  float getOrthographicBottom() const;
  float getOrthographicTop() const;

  PhMatrix4f getMatrix() const;

  static PhMatrix4f getGpuViewMatrix(const PhMatrix4f &worldMatrix);
};

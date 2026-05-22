#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>

class PH_API PhCameraComponent3d : public PhComponent3d {
public:
  enum class ProjectionType { Perspective, Orthographic };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCameraComponent3d();
  ~PhCameraComponent3d() override;

  PhCameraComponent3d(const PhCameraComponent3d &) = delete;
  PhCameraComponent3d &operator=(const PhCameraComponent3d &) = delete;
  PhCameraComponent3d(PhCameraComponent3d &&) = delete;
  PhCameraComponent3d &operator=(PhCameraComponent3d &&) = delete;

  void setPerspective(float fov, float aspectRatio, float nearPlane,
                      float farPlane);
  void setOrthographic(float left, float right, float bottom, float top,
                       float nearPlane, float farPlane);

  ProjectionType getProjectionType() const;
  void setProjectionType(ProjectionType type);

  PhMatrix4f getProjectionMatrix() const;
  PhMatrix4f getViewMatrix() const;
  PhMatrix4f getViewProjectionMatrix() const;

  void setFieldOfView(float fov);
  float getFieldOfView() const;

  void setAspectRatio(float aspectRatio);
  float getAspectRatio() const;

  void setNearPlane(float nearPlane);
  float getNearPlane() const;

  void setFarPlane(float farPlane);
  float getFarPlane() const;

  void setViewport(float x, float y, float width, float height);
  PhVector4f getViewport() const;

  void setCullingEnabled(bool enabled);
  bool isCullingEnabled() const;

protected:
  void onUpdate(double deltaTime) override;

private:
  void updateProjectionMatrix();
};

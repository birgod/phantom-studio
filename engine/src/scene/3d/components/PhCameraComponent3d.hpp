#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"
#include <memory>

class PhRenderTextureResource;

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
  // The same for a picture of another aspect, leaving the camera's own alone:
  // a camera shown in several places at once has one aspect per place, and
  // setting it for each would be a property change every frame.
  PhMatrix4f getViewProjectionMatrix(float aspectRatio) const;

  void setFieldOfView(float fov);
  float getFieldOfView() const;

  void setAspectRatio(float aspectRatio);
  float getAspectRatio() const;

  void setNearPlane(float nearPlane);
  float getNearPlane() const;

  void setFarPlane(float farPlane);
  float getFarPlane() const;

  // Lens shift offsets the projection off-axis without rotating the camera
  // (like a tilt-shift lens). Units are fractions of the frame half-extent:
  // x=1 shifts the image by a half-frame horizontally, y=1 vertically.
  void setLensShift(const PhVector2f &shift);
  PhVector2f getLensShift() const;

  void setViewport(float x, float y, float width, float height);
  PhVector4f getViewport() const;

  void setCullingEnabled(bool enabled);
  bool isCullingEnabled() const;

  // Render target. When set, this camera renders into the texture each frame
  // (like Unity's Camera.targetTexture). Null = renders to the main viewport.
  void setTargetTexture(PhSharedRef<PhRenderTextureResource> texture);
  PhSharedRef<PhRenderTextureResource> getTargetTexture() const;

  // Editor frustum + direction marker visualization and its screen-space pick.
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onUpdate(double deltaTime) override;
};

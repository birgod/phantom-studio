#pragma once

#include "PhApi.hpp"
#include "PhCameraIntrinsics.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"
#include <memory>

class PhLensCalibratorResource;
class PhRenderTextureResource;

class PH_API PhCameraComponent3d : public PhComponent3d {
public:
  enum class ProjectionType { Perspective, Orthographic };
  // How what this camera renders into a texture or a 2D layer is
  // anti-aliased. FXAA smooths the finished picture, which is cheap but cannot
  // tell an edge of the geometry from one painted in a texture, so it smears
  // text and thin lines too. MSAA samples only the coverage of the geometry
  // several times and leaves textures alone -- what projection mapping
  // content wants -- for more memory.
  enum class AntiAliasing { None, FXAA, MSAA2x, MSAA4x, MSAA8x };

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

  // The aspect is the resolution's (setResolution), as a projector's is.
  void setPerspective(float fov, float nearPlane, float farPlane);
  void setOrthographic(float left, float right, float bottom, float top,
                       float nearPlane, float farPlane);

  ProjectionType getProjectionType() const;
  void setProjectionType(ProjectionType type);

  PhMatrix4f getProjectionMatrix() const;
  PhMatrix4f getViewMatrix() const;
  PhMatrix4f getViewProjectionMatrix() const;
  // The same frame in a picture of another shape: the middle of it, cropped
  // to that shape -- never more than the camera sees, and never stretched.
  // The camera itself is left alone: one camera shown in several places has
  // one shape per place, and taking each on would be a property change every
  // frame.
  PhMatrix4f getViewProjectionMatrix(float aspectRatio) const;

  void setFieldOfView(float fov);
  float getFieldOfView() const;

  // The camera's native resolution, in pixels: what it is, not where it is
  // shown. The aspect ratio is derived from it, and a picture asked of the
  // camera at another size is the same frame (see the overload above).
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const;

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

  // fx / fy (PhProjection3d::setPixelAspect).
  void setPixelAspect(float pixelAspect);
  float getPixelAspect() const;

  // Frames the same thing as measured optics: sets the resolution, the field
  // of view, the lens shift and the pixel aspect from them, keeping the clip
  // planes. The lens's bending is not carried.
  void setIntrinsics(const PhCameraIntrinsics &intrinsics);
  PhCameraIntrinsics getIntrinsics() const;

  // Where the card's Apply Calibration and Place From Board take their answers.
  // Only that: nothing follows it by itself, and it can be thrown away after.
  PhSharedRef<PhLensCalibratorResource> getCalibrator() const;
  void setCalibrator(PhSharedRef<PhLensCalibratorResource> calibrator);

  void setViewport(float x, float y, float width, float height);
  PhVector4f getViewport() const;

  void setCullingEnabled(bool enabled);
  bool isCullingEnabled() const;

  // FXAA by default.
  void setAntiAliasing(AntiAliasing mode);
  AntiAliasing getAntiAliasing() const;
  // The two halves of it a renderer asks for: whether the post chain runs FXAA,
  // and how many samples the scene pass takes (Count1 unless MSAA).
  bool usesFxaa() const;
  PhGpuSampleCount getSampleCount() const;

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

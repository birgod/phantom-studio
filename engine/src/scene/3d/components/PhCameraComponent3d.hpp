#pragma once

#include "PhApi.hpp"
#include "PhCameraIntrinsics.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"
#include <memory>
#include <optional>
#include <vector>

class PhCameraPairCalibratorResource;
class PhMultiCameraCalibratorResource;
class PhHandEyeCalibratorResource;
class PhLensCalibratorResource;
class PhLensResource;
class PhPointAlignResource;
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
  // of view, the lens shift, the pixel aspect and the distortion from them,
  // keeping the clip planes.
  void setIntrinsics(const PhCameraIntrinsics &intrinsics);
  // What it looks through now: the lens at its zoom and focus if it has one.
  PhCameraIntrinsics getIntrinsics() const;

  // A measured lens to look through. The field of view, the lens shift, the
  // pixel aspect and the distortion come from it for as long as it is set; the
  // ones typed here stay as they were, and the getters above answer with what
  // is in effect.
  PhRef<PhLensResource> getLens() const;
  void setLens(PhRef<PhLensResource> lens);
  // Where its rings are, 0 to 1.
  float getZoom() const;
  void setZoom(float zoom);
  float getFocus() const;
  void setFocus(float focus);
  float getIris() const;
  void setIris(float iris);
  // Rings an encoder is moving (PhTrackedLensComponent3d): looked through in
  // place of the three above, and not saved.
  void setLiveRings(float zoom, float focus, const std::optional<float> &iris);
  void clearLiveRings();
  // The rings looked through now: the live ones while an encoder moves them,
  // else the three above.
  float getZoomInEffect() const;
  float getFocusInEffect() const;
  float getIrisInEffect() const;
  // What the lens says at those: metres, and an f-number. 0 when not measured.
  float getFocusDistance() const;
  float getAperture() const;

  // The bending of a lens with no asset, as a calibration gave it.
  PhLensDistortion getDistortion() const;
  void setDistortion(PhLensDistortion model);
  std::vector<float> getDistortionCoefficients() const;
  void setDistortionCoefficients(const std::vector<float> &coefficients);

  // Whether pictures of this camera bend as the lens does. A scene is drawn
  // straight and resampled after (PhLensWarp), so this costs a pass and some
  // resolution at the edges, and matters when the picture has to lie over what
  // the real lens saw.
  bool getDrawDistortion() const;
  void setDrawDistortion(bool draw);
  bool bendsPicture() const;

  // What was typed, read or not: what is saved.
  float getTypedFieldOfView() const;
  PhVector2f getTypedLensShift() const;
  float getTypedPixelAspect() const;
  bool isWithoutLens() const;

  // Where it really sees from: the node, moved along its axis by the lens's
  // nodal offset. The view matrix is this one's.
  PhMatrix4f getEyeMatrix() const;

  // Where Place From Points takes its answer. Nothing follows it by itself.
  PhRef<PhPointAlignResource> getPointAlign() const;
  void setPointAlign(PhRef<PhPointAlignResource> align);

  // Where the card's commands take their answer. Nothing follows it by itself.
  PhRef<PhHandEyeCalibratorResource> getHandEye() const;
  void setHandEye(PhRef<PhHandEyeCalibratorResource> calibrator);
  // Where the card's Place From Pair takes its answer.
  PhRef<PhCameraPairCalibratorResource> getCameraPair() const;
  void setCameraPair(PhRef<PhCameraPairCalibratorResource> pair);
  // Where the card's Place From Multi-Camera takes its answer.
  PhRef<PhMultiCameraCalibratorResource> getMultiCamera() const;
  void setMultiCamera(PhRef<PhMultiCameraCalibratorResource> group);

  // Where the card's Apply Calibration and Place From Board take their answers.
  // Only that: nothing follows it by itself, and it can be thrown away after.
  PhRef<PhLensCalibratorResource> getCalibrator() const;
  void setCalibrator(PhRef<PhLensCalibratorResource> calibrator);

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
  void setTargetTexture(PhRef<PhRenderTextureResource> texture);
  PhRef<PhRenderTextureResource> getTargetTexture() const;

  // Editor frustum + direction marker visualization and its screen-space pick.
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onUpdate(double deltaTime) override;
};

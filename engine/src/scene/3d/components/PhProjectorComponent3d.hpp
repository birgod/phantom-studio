#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhLightSource3d.hpp"

#include <memory>
#include <vector>

class PhCameraComponent3d;
class PhNode3d;
class PhLensResource;
class PhTextureResource;
class PhGpuTexture;

class PH_API PhProjectorComponent3d : public PhLightSource3d {
public:
  enum class ProjectionType { Perspective, Orthographic };

  // How the projector's image reaches the surfaces it covers.
  //
  // `Light` is what the device does: it emits, so its image is added to
  // whatever else lights the surface, falls off with distance, and two
  // projectors overlapping are brighter than one. That is the arrangement edge
  // blending exists for.
  //
  // `Decal` pastes the image on instead, at full strength, ignoring the
  // lighting entirely. Nothing physical works this way, but it is what you want
  // when the question is "which pixel lands where" rather than "how will this
  // look in the room".
  //
  // The optics are the same either way -- one device, aligned once.
  enum class ShadingMode { Light, Decal };

  // How a Decal's image combines with what is already on the surface. Only
  // Decal reads this: a projector set to Light emits, and light adds -- there
  // is no choice to make about that.
  //
  // `Normal` lays the image over the surface, `Additive` brightens by it,
  // `Multiply` darkens by it (a gel, a stain, a shadow drawn by hand).
  enum class BlendMode { Normal, Additive, Multiply };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhProjectorComponent3d();
  ~PhProjectorComponent3d() override;

  PhProjectorComponent3d(const PhProjectorComponent3d &) = delete;
  PhProjectorComponent3d &operator=(const PhProjectorComponent3d &) = delete;
  PhProjectorComponent3d(PhProjectorComponent3d &&) = delete;
  PhProjectorComponent3d &operator=(PhProjectorComponent3d &&) = delete;

  void setPerspective(float fieldOfView, float nearPlane, float farPlane);
  void setOrthographic(float left, float right, float bottom, float top,
                       float nearPlane, float farPlane);

  void setProjectionType(ProjectionType type);
  ProjectionType getProjectionType() const;

  PhMatrix4f getProjectionMatrix() const;
  PhMatrix4f getViewMatrix() const;
  PhMatrix4f getViewProjectionMatrix() const;

  void setFieldOfView(float fieldOfView);
  float getFieldOfView() const;

  // Native output resolution. The aspect ratio of the projection is derived
  // from it.
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const;

  float getAspectRatio() const;

  void setNearPlane(float nearPlane);
  float getNearPlane() const;

  void setFarPlane(float farPlane);
  float getFarPlane() const;

  void setLensShift(const PhVector2f &shift);
  PhVector2f getLensShift() const;

  // fx / fy (PhProjection3d::setPixelAspect).
  void setPixelAspect(float pixelAspect);
  float getPixelAspect() const;

  // Frames the same thing as measured optics: sets the resolution, the field
  // of view, the lens shift, the pixel aspect and the distortion from them,
  // keeping the clip planes.
  void setIntrinsics(const PhCameraIntrinsics &intrinsics);
  PhCameraIntrinsics getIntrinsics() const;

  // How the lens bends what it throws, as a camera's does: a projector is a
  // camera run backwards, measured the same way. Ignored while there is a
  // Lens, whose own is used.
  PhLensDistortion getDistortion() const;
  void setDistortion(PhLensDistortion model);
  std::vector<float> getDistortionCoefficients() const;
  void setDistortionCoefficients(const std::vector<float> &coefficients);
  // Whether the bending is drawn: where its light lands in the scene, and the
  // picture rendered for it from the scene (what to send it so that what lands
  // is straight). Brown-Conrady only for the light.
  bool getDrawDistortion() const;
  void setDrawDistortion(bool draw);
  // The view-projection its light, depth map and decal are drawn with: wider
  // than getViewProjectionMatrix() while the lens bends, by `bend`.
  PhMatrix4f getLightMatrix(PhProjectorLensBend *bend = nullptr) const;

  // A measured lens to throw through, as PhCameraComponent3d has. Its frustum,
  // nodal offset and bending take effect.
  PhRef<PhLensResource> getLens() const;
  void setLens(PhRef<PhLensResource> lens);
  float getZoom() const;
  void setZoom(float zoom);
  float getFocus() const;
  void setFocus(float focus);
  float getTypedFieldOfView() const;
  PhVector2f getTypedLensShift() const;
  float getTypedPixelAspect() const;
  bool isWithoutLens() const;
  PhMatrix4f getEyeMatrix() const;

  // Makes `eye` see what this does, from `rig`: both outside any scene.
  void aimEye(PhNode3d &rig, PhCameraComponent3d &eye) const;

  void setTexture(PhRef<PhTextureResource> texture);
  PhRef<PhTextureResource> getTexture() const;

  void setColor(const PhColor &color);
  PhColor getColor() const;

  void setIntensity(float intensity);
  float getIntensity() const;

  void setOpacity(float opacity);
  float getOpacity() const;

  // Where a surface turned away from the beam starts to lose the light, and
  // where it has none: the angle between the surface and the beam's
  // direction, in degrees (90 is grazing).
  void setFadeStartAngle(float degrees);
  float getFadeStartAngle() const;

  void setFadeEndAngle(float degrees);
  float getFadeEndAngle() const;

  void setOcclusionBias(float bias);
  float getOcclusionBias() const;

  void setShadingMode(ShadingMode mode);
  ShadingMode getShadingMode() const;

  void setBlendMode(BlendMode mode);
  BlendMode getBlendMode() const;

  // The occlusion map lives in the scene's shared shadow atlas, alongside the
  // lights' shadow maps: a projector asking what it can see and a light asking
  // what it reaches are the same question of the same geometry. The scene
  // renders it and fills in which tile it went to.
  //
  // Both modes need it: light must not pass through a wall, and neither must a
  // pasted image.
  bool wantsDepthMap() const override { return true; }

  // Its own frustum: for a projector, what it covers and what it can see are
  // one matrix, so nothing has to be derived from the scene.
  bool getDepthMapMatrix(const PhAABB &sceneBounds, uint32_t index,
                         PhMatrix4f &out) const override;

  PhGpuTexture *getCookieTexture() const override;

  // Lights only in Light mode; in Decal mode the projector draws itself in a
  // pass of its own and contributes nothing to the lighting.
  bool getLightData(PhLightRenderData &out) const override;

  // The decal pass's view of this projector. False in Light mode.
  bool getRenderData(PhProjectorRenderData &out);

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onUpdate(double deltaTime) override;
};

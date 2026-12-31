#pragma once

#include "core/PhRef.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhStereoPicture.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <optional>
#include <vector>

class PhLensResource;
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

  ProjectionType projectionType() const;
  void setProjectionType(ProjectionType type);

  PhMatrix4f projectionMatrix() const;
  PhMatrix4f viewMatrix() const;
  PhMatrix4f viewProjectionMatrix() const;
  // The same frame in a picture of another shape: the middle of it, cropped
  // to that shape -- never more than the camera sees, and never stretched.
  // The camera itself is left alone: one camera shown in several places has
  // one shape per place, and taking each on would be a property change every
  // frame.
  PhMatrix4f getViewProjectionMatrix(float aspectRatio) const;

  // The line a point of a picture of this camera is seen along: 0 to 1 across
  // the picture from its top-left, the picture being this wide over high, cut
  // as above and bent as the lens bends it. None past what the lens can see.
  std::optional<PhPictureRay3d> pictureToRay(const PhVector2f &uv,
                                             float aspectRatio) const;
  // The same in the editor's own view through it, which is the whole frame and
  // straight.
  std::optional<PhPictureRay3d> viewToRay(const PhVector2f &uv) const;

  // Whether a pointer on a layer that shows this camera is one on the scene.
  // Without, it is one on what the layer lies over.
  bool takesPointer() const;
  // Bits: it shows the nodes in one of these layers (PhNode3d::layer), and the
  // sky and the fog of an Environment and a Fog there. What it does not show
  // casts its shadow all the same.
  uint32_t cullingMask() const;
  void setCullingMask(uint32_t layers);
  void setTakesPointer(bool takes);

  void setFieldOfView(float fov);
  float fieldOfView() const;

  // The camera's native resolution, in pixels: what it is, not where it is
  // shown. The aspect ratio is derived from it, and a picture asked of the
  // camera at another size is the same frame (see the overload above).
  void setResolution(const PhVector2i &resolution);
  PhVector2i resolution() const;

  float aspectRatio() const;

  void setNearPlane(float nearPlane);
  float nearPlane() const;

  void setFarPlane(float farPlane);
  float farPlane() const;

  // Lens shift offsets the projection off-axis without rotating the camera
  // (like a tilt-shift lens). Units are fractions of the frame half-extent:
  // x=1 shifts the image by a half-frame horizontally, y=1 vertically.
  void setLensShift(const PhVector2f &shift);
  PhVector2f lensShift() const;

  // fx / fy (PhProjection3d::setPixelAspect).
  void setPixelAspect(float pixelAspect);
  float pixelAspect() const;

  // Frames the same thing as measured optics: sets the resolution, the field
  // of view, the lens shift, the pixel aspect and the distortion from them,
  // keeping the clip planes.
  void setIntrinsics(const PhCameraIntrinsics &intrinsics);
  // What it looks through now: the lens at its zoom and focus if it has one.
  PhCameraIntrinsics intrinsics() const;

  // A measured lens to look through. The field of view, the lens shift, the
  // pixel aspect and the distortion come from it for as long as it is set; the
  // ones typed here stay as they were, and the getters above answer with what
  // is in effect.
  PhRef<PhLensResource> lens() const;
  void setLens(PhRef<PhLensResource> lens);
  // Where its rings are, 0 to 1.
  float zoom() const;
  void setZoom(float zoom);
  float focus() const;
  void setFocus(float focus);
  float iris() const;
  void setIris(float iris);
  // Rings an encoder is moving (PhTrackedLensComponent3d): looked through in
  // place of the three above, and not saved.
  void setLiveRings(float zoom, float focus, const std::optional<float> &iris);
  void clearLiveRings();
  // The rings looked through now: the live ones while an encoder moves them,
  // else the three above.
  float zoomInEffect() const;
  float focusInEffect() const;
  float irisInEffect() const;
  // What the lens says at those: metres, and an f-number. 0 when not measured.
  float focusDistance() const;
  float aperture() const;

  // How much of the light it takes in, for lights and surroundings that say how
  // strong they are in a unit (PhLightComponent3d::unit); all else is as bright
  // as it is. Without, a candela per square metre is white.
  void setManualExposure(bool manual);
  bool manualExposure() const;
  // An f-number. A lens that was measured has its own (aperture()).
  void setFNumber(float number);
  float fNumber() const;
  void setShutterTime(float seconds);
  float shutterTime() const;
  void setSensitivity(float iso);
  float sensitivity() const;
  // How bright a scene the three are for, at ISO 100: the sun at noon 15, a
  // living room 7.
  float exposureValue() const;
  // What to multiply candela per square metre by for 1 to be white.
  float exposureScale() const;

  // The bending of a lens with no asset, as a calibration gave it.
  PhLensDistortion distortion() const;
  void setDistortion(PhLensDistortion model);
  std::vector<float> distortionCoefficients() const;
  void setDistortionCoefficients(const std::vector<float> &coefficients);

  // Whether pictures of this camera bend as the lens does. A scene is drawn
  // straight and resampled after (PhLensWarp), so this costs a pass and some
  // resolution at the edges, and matters when the picture has to lie over what
  // the real lens saw.
  bool drawDistortion() const;
  void setDrawDistortion(bool draw);
  bool bendsPicture() const;

  // Two eyes beside each other in place of one, and how their pictures are laid
  // into the camera's. The editor's own view through it has one.
  PhStereoLayout stereoLayout() const;
  void setStereoLayout(PhStereoLayout layout);
  // Each eye sees all the camera frames, pressed into its half of the picture,
  // rather than the middle of it that has the half's shape.
  bool isSqueezed() const;
  void setSqueezed(bool squeezed);
  // Between the two, in metres.
  float eyeDistance() const;
  void setEyeDistance(float metres);
  // How far ahead things are in the same place for both, as on the screen; what
  // is nearer stands out of it. 0: nowhere, both look straight ahead.
  float convergenceDistance() const;
  void setConvergenceDistance(float metres);
  // One of them: where it is, and what to multiply onto the right of a
  // view-projection of the camera for what it sees.
  struct Eye {
    PhMatrix4f aside = PhMatrix4f::Identity();
    PhVector3f position{0.0f, 0.0f, 0.0f};
  };
  Eye eye(bool right) const;

  // What was typed, read or not: what is saved.
  float typedFieldOfView() const;
  PhVector2f typedLensShift() const;
  float typedPixelAspect() const;
  bool isWithoutLens() const;

  // Where it really sees from: the node, moved along its axis by the lens's
  // nodal offset. The view matrix is this one's.
  PhMatrix4f eyeMatrix() const;

  void setViewport(float x, float y, float width, float height);
  PhVector4f viewport() const;

  void setCullingEnabled(bool enabled);
  bool isCullingEnabled() const;

  // FXAA by default.
  void setAntiAliasing(AntiAliasing mode);
  AntiAliasing antiAliasing() const;
  // The two halves of it a renderer asks for: whether the post chain runs FXAA,
  // and how many samples the scene pass takes (Count1 unless MSAA).
  bool usesFxaa() const;
  PhGpuSampleCount sampleCount() const;

  // Render target. When set, this camera renders into the texture each frame
  // (like Unity's Camera.targetTexture). Null = renders to the main viewport.
  void setTargetTexture(PhRef<PhRenderTextureResource> texture);
  PhRef<PhRenderTextureResource> targetTexture() const;

  // Editor frustum + direction marker visualization and its screen-space pick.
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onUpdate(double deltaTime) override;
};

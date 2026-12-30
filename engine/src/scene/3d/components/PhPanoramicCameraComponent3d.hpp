#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "render/PhStereoPicture.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhRenderTextureResource;

// A camera that photographs every direction at once, into one of the layouts an
// environment is read from.
//
// Not a PhCameraComponent3d. A panorama has no projection matrix -- no single
// frustum covers a sphere -- and everything that takes a camera asks one for
// its view-projection. It is a different instrument that happens to also stand
// in the scene and produce an image.
//
// It renders the six cube views from where its node sits and composites them
// into the layout, so what comes out can be handed straight back to
// PhEnvironmentComponent3d: the mapping used to write it is the one used to
// read it.
class PH_API PhPanoramicCameraComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPanoramicCameraComponent3d();
  ~PhPanoramicCameraComponent3d() override;

  PhPanoramicCameraComponent3d(const PhPanoramicCameraComponent3d &) = delete;
  PhPanoramicCameraComponent3d &
  operator=(const PhPanoramicCameraComponent3d &) = delete;

  void setLayout(PhEnvironmentLayout layout);
  PhEnvironmentLayout layout() const;

  // Pixels along one edge of each of the six views. The output's size is the
  // target texture's; this is how much detail goes into it.
  void setFaceSize(int size);
  int faceSize() const;

  void setNearPlane(float nearPlane);
  float nearPlane() const;
  void setFarPlane(float farPlane);
  float farPlane() const;

  // What the layout's uncovered parts are filled with -- a domemaster's
  // corners, the blank cells of a cross.
  void setBackgroundColor(const PhColor &color);
  PhColor backgroundColor() const;

  // Two eyes in place of one, wherever the head is turned (PhStereoPanorama),
  // and how their pictures are laid into the camera's.
  PhStereoLayout stereoLayout() const;
  void setStereoLayout(PhStereoLayout layout);
  // Each eye's is pressed into its half of a picture that has the layout's
  // shape, rather than the picture being as large as the two together.
  bool isSqueezed() const;
  void setSqueezed(bool squeezed);
  // Between the two, in metres.
  float eyeDistance() const;
  void setEyeDistance(float metres);
  // How far away things are in the same place for both, all round: where a
  // dome's screen is. 0: endlessly far, as a headset takes it.
  float convergenceDistance() const;
  void setConvergenceDistance(float metres);
  // How many places round the horizon each eye is drawn from: in fours, up to
  // 32.
  int stereoViews() const;
  void setStereoViews(int views);

  // Of the whole picture, both eyes and all.
  float aspectRatio() const;

  void setTargetTexture(PhRef<PhRenderTextureResource> texture);
  PhRef<PhRenderTextureResource> targetTexture() const;
  // Bits: as a camera's (PhCameraComponent3d::cullingMask).
  uint32_t cullingMask() const;
  void setCullingMask(uint32_t layers);

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
};

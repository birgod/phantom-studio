#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent3d.hpp"
#include "PhEnvironmentMap.hpp"
#include "PhRef.hpp"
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
  PhEnvironmentLayout getLayout() const;

  // Pixels along one edge of each of the six views. The output's size is the
  // target texture's; this is how much detail goes into it.
  void setFaceSize(int size);
  int getFaceSize() const;

  void setNearPlane(float nearPlane);
  float getNearPlane() const;
  void setFarPlane(float farPlane);
  float getFarPlane() const;

  // What the layout's uncovered parts are filled with -- a domemaster's
  // corners, the blank cells of a cross.
  void setBackgroundColor(const PhColor &color);
  PhColor getBackgroundColor() const;

  void setTargetTexture(PhSharedRef<PhRenderTextureResource> texture);
  PhSharedRef<PhRenderTextureResource> getTargetTexture() const;

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onLoad() override;
  void onUnload() override;
};

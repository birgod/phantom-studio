#pragma once

#include <resource/device/PhStillCameraResource.hpp>

// A camera libgphoto2 can drive, as a project asset (New Asset > Device >
// gPhoto2 Camera). Everything but finding and opening it is the engine's.
class PhGPhoto2CameraResource : public PhStillCameraResource {
public:
  PhGPhoto2CameraResource();
  ~PhGPhoto2CameraResource() override;

protected:
  std::vector<PhStillCameraInfo> listCameras() const override;
  std::unique_ptr<PhStillCamera> openCamera(const PhStillCameraInfo &camera,
                                            std::string &error) override;
};

#pragma once

#include <resource/device/PhStillCameraResource.hpp>

// A Canon EOS body as a project asset (New Asset > Device > Canon Camera).
// Everything but finding and opening it is the engine's.
class PhEdsdkCameraResource : public PhStillCameraResource {
public:
  PhEdsdkCameraResource();
  ~PhEdsdkCameraResource() override;

protected:
  std::vector<PhStillCameraInfo> listCameras() const override;
  std::unique_ptr<PhStillCamera> openCamera(const PhStillCameraInfo &camera,
                                            std::string &error) override;
};

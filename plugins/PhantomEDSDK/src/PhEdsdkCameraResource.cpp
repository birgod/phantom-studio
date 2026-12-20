#include "PhEdsdkCameraResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhEdsdkCamera.hpp"

PhEdsdkCameraResource::PhEdsdkCameraResource() = default;

PhEdsdkCameraResource::~PhEdsdkCameraResource() { stopDriver(); }

std::vector<PhStillCameraInfo> PhEdsdkCameraResource::listCameras() const {
  return PhEdsdkCamera::list();
}

std::unique_ptr<PhStillCamera>
PhEdsdkCameraResource::openCamera(const PhStillCameraInfo &camera,
                                  std::string &error) {
  return PhEdsdkCamera::open(camera.id, error);
}

PH_REGISTRATION {
  PhType<PhEdsdkCameraResource>("EdsdkCameraResource")
      .module("EDSDK")
      .constructor<>()
      .base<PhStillCameraResource>()
      .typeMeta(PhMeta::Label, "Canon Camera")
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "camera")
      .typeMeta(PhMeta::AssetColor, "#3ec7a6")
      .typeMeta(PhMeta::AssetPreview, "media");
}

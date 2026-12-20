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
      .base_class<PhStillCameraResource>()
      .type_meta(PhMeta::Label, "Canon Camera")
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .type_meta(PhMeta::AssetPreview, "media");
}

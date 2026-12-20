#include "PhGPhoto2CameraResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhGPhoto2Camera.hpp"
#include "PhGPhoto2Library.hpp"

PhGPhoto2CameraResource::PhGPhoto2CameraResource() = default;

PhGPhoto2CameraResource::~PhGPhoto2CameraResource() { stopDriver(); }

std::vector<PhStillCameraInfo> PhGPhoto2CameraResource::listCameras() const {
  std::vector<PhStillCameraInfo> cameras;
  for (const auto &found : phGPhoto2ListCameras())
    cameras.push_back({found.id, found.model});
  return cameras;
}

std::unique_ptr<PhStillCamera>
PhGPhoto2CameraResource::openCamera(const PhStillCameraInfo &camera,
                                    std::string &error) {
  // The port changes with every replug, so it is looked up here rather than
  // carried in the id.
  for (const auto &found : phGPhoto2ListCameras())
    if (found.id == camera.id)
      return PhGPhoto2Camera::open(found.model, found.port, error);
  error = camera.name + " is not connected";
  return nullptr;
}

PH_REGISTRATION {
  PhType<PhGPhoto2CameraResource>("GPhoto2CameraResource")
      .module("GPhoto2")
      .constructor<>()
      .base<PhStillCameraResource>()
      .typeMeta(PhMeta::Label, "gPhoto2 Camera")
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "camera")
      .typeMeta(PhMeta::AssetColor, "#3ec7a6")
      .typeMeta(PhMeta::AssetPreview, "media");
}

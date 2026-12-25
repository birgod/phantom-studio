#pragma once

#include "core/PhSnapshot.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVolumeDraw.hpp"
#include "resource/PhResource.hpp"

#include <memory>

// What the smoke of a Volume Field looks like: a mist, a cloud, a fire. Any
// number of fields share one, each with an opacity and a tint on top.
class PH_API PhVolumeMaterialResource : public PhResource {
public:
  PhVolumeMaterialResource();
  ~PhVolumeMaterialResource() override;

  // What is there now, whole: an edit replaces it.
  std::shared_ptr<const PhVolumeLook> look() const { return _look.get(); }
  void setLook(PhVolumeLook look);

private:
  PhSnapshot<PhVolumeLook> _look;
};

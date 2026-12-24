#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhMeshCopySettings.hpp"
#include "resource/PhResource.hpp"

#include <memory>

// Where the copies of a mesh stand that a model's file scatters (a USD point
// instancer), for PhMeshCopiesComponent3d. An imported model makes these and
// makes them again from its file each time it opens, so they are never saved.
class PH_API PhCopyPlaces3dResource : public PhResource {
public:
  // Never null.
  const std::shared_ptr<const PhMeshCopyData> &data() const { return _data; }
  void setData(PhMeshCopyData data);

  int count() const { return static_cast<int>(_data->count()); }

private:
  std::shared_ptr<const PhMeshCopyData> _data =
      std::make_shared<PhMeshCopyData>();
};

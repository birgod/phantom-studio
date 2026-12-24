#include "resource/3d/PhCopyPlaces3dResource.hpp"

#include "reflection/PhReflection.hpp"

#include <utility>

void PhCopyPlaces3dResource::setData(PhMeshCopyData data) {
  _data = std::make_shared<const PhMeshCopyData>(std::move(data));
  markDirty();
  incrementVersion();
  notifyPropertyChanged("count");
}

PH_REGISTRATION {
  // No constructor: they come from a model, never from New.
  PhType<PhCopyPlaces3dResource>("CopyPlaces3dResource")
      .module("Resource")
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Geometry")
      .readOnlyProperty("count", &PhCopyPlaces3dResource::count)
      .meta(PhMeta::Description, "How many copies have a place.");
}

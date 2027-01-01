#include "resource/3d/PhMeshMotion3dResource.hpp"

#include "reflection/PhReflection.hpp"

#include <utility>

void PhMeshMotion3dResource::setSource(std::shared_ptr<const Source> source) {
  _source = std::move(source);
  markDirty();
  incrementVersion();
  notifyPropertyChanged("count");
}

int PhMeshMotion3dResource::count() const {
  return _source ? static_cast<int>(_source->times.size()) : 0;
}

double PhMeshMotion3dResource::duration() const {
  return count() > 0 ? _source->times.back() : 0.0;
}

PH_REGISTRATION {
  // No constructor: they come from a model, never from New.
  PhType<PhMeshMotion3dResource>("MeshMotion3dResource")
      .module("Resource")
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Geometry")
      .readOnlyProperty("count", &PhMeshMotion3dResource::count)
      .meta(PhMeta::Description, "How many moments of it the file has.")
      .readOnlyProperty("duration", &PhMeshMotion3dResource::duration)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "From the first of them to the last.");
}

#include "resource/3d/PhPrimitiveMesh3dResource.hpp"

#include "core/PhMesh3d.hpp"
#include "reflection/PhReflection.hpp"

void PhPrimitiveMesh3dResource::regenerate() { setMesh(buildGeometry()); }

void PhPrimitiveMesh3dResource::onLoad() { regenerate(); }

PH_REGISTRATION {
  PhType<PhPrimitiveMesh3dResource>("PrimitiveMesh3dResource")
      .module("Resource")
      .base_class<PhMesh3dResource>();
}

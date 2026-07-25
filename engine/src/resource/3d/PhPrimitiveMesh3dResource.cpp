#include "PhPrimitiveMesh3dResource.hpp"
#include "PhMesh3d.hpp"
#include "PhReflection.hpp"

void PhPrimitiveMesh3dResource::regenerate() { setMesh(buildGeometry()); }

void PhPrimitiveMesh3dResource::onLoad() { regenerate(); }

PH_REGISTRATION {
  PhType<PhPrimitiveMesh3dResource>("PhPrimitiveMesh3dResource")
      .module("Phantom.Resource")
      .base_class<PhMesh3dResource>();
}
